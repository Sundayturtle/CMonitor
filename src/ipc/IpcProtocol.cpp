#include "ipc/IpcProtocol.hpp"

#include "common/Logger.hpp"
#include "common/StringUtils.hpp"
#include "common/WinHandle.hpp"

#include <sddl.h>

#include <cstring>
#include <vector>

namespace cmonitor {
namespace {

std::string escapeValue(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (char ch : in) {
        switch (ch) {
            case '\\': out += "\\\\"; break;
            case '\n': out += "\\n"; break;
            case '\r': out += "\\r"; break;
            default:   out.push_back(ch); break;
        }
    }
    return out;
}

std::string unescapeValue(std::string_view in) {
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); ++i) {
        if (in[i] == '\\' && i + 1 < in.size()) {
            const char next = in[i + 1];
            if (next == '\\') { out.push_back('\\'); ++i; continue; }
            if (next == 'n')  { out.push_back('\n'); ++i; continue; }
            if (next == 'r')  { out.push_back('\r'); ++i; continue; }
        }
        out.push_back(in[i]);
    }
    return out;
}

bool waitForOverlapped(HANDLE pipe,
                       OVERLAPPED& ov,
                       DWORD timeoutMs,
                       HANDLE cancelEvent,
                       DWORD& outBytes) {
    outBytes = 0;
    HANDLE events[2]{ov.hEvent, cancelEvent};
    const DWORD count = cancelEvent ? 2 : 1;
    const DWORD w = WaitForMultipleObjects(count, events, FALSE, timeoutMs);
    if (w == WAIT_OBJECT_0) {
        return GetOverlappedResult(pipe, &ov, &outBytes, FALSE) != FALSE;
    }
    CancelIoEx(pipe, &ov);
    DWORD ignored = 0;
    GetOverlappedResult(pipe, &ov, &ignored, TRUE);
    return false;
}

bool readExactOverlapped(HANDLE pipe,
                         void* buffer,
                         DWORD totalBytes,
                         DWORD timeoutMs,
                         HANDLE cancelEvent) {
    auto* dst = static_cast<unsigned char*>(buffer);
    DWORD remaining = totalBytes;
    UniqueHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) {
        return false;
    }

    while (remaining > 0) {
        ResetEvent(event.get());
        OVERLAPPED ov{};
        ov.hEvent = event.get();

        DWORD readNow = 0;
        const BOOL ok = ReadFile(pipe, dst, remaining, &readNow, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            if (!waitForOverlapped(pipe, ov, timeoutMs, cancelEvent, readNow)) {
                return false;
            }
        }
        if (readNow == 0) {
            return false;
        }
        dst += readNow;
        remaining -= readNow;
    }
    return true;
}

bool writeExactOverlapped(HANDLE pipe,
                          const void* buffer,
                          DWORD totalBytes,
                          DWORD timeoutMs,
                          HANDLE cancelEvent) {
    const auto* src = static_cast<const unsigned char*>(buffer);
    DWORD remaining = totalBytes;
    UniqueHandle event(CreateEventW(nullptr, TRUE, FALSE, nullptr));
    if (!event) {
        return false;
    }

    while (remaining > 0) {
        ResetEvent(event.get());
        OVERLAPPED ov{};
        ov.hEvent = event.get();

        DWORD writtenNow = 0;
        const BOOL ok = WriteFile(pipe, src, remaining, &writtenNow, &ov);
        if (!ok) {
            const DWORD err = GetLastError();
            if (err != ERROR_IO_PENDING) {
                return false;
            }
            if (!waitForOverlapped(pipe, ov, timeoutMs, cancelEvent, writtenNow)) {
                return false;
            }
        }
        if (writtenNow == 0) {
            return false;
        }
        src += writtenNow;
        remaining -= writtenNow;
    }
    return true;
}

} // namespace

void IpcMessage::set(std::string_view key, std::string_view value) {
    fields[std::string(key)] = std::string(value);
}

void IpcMessage::setWide(std::string_view key, std::wstring_view value) {
    fields[std::string(key)] = wideToUtf8(value);
}

std::string IpcMessage::get(std::string_view key, std::string_view fallback) const {
    auto it = fields.find(std::string(key));
    if (it == fields.end()) {
        return std::string(fallback);
    }
    return it->second;
}

std::wstring IpcMessage::getWide(std::string_view key, std::wstring_view fallback) const {
    auto it = fields.find(std::string(key));
    if (it == fields.end()) {
        return std::wstring(fallback);
    }
    return utf8ToWide(it->second);
}

int IpcMessage::getInt(std::string_view key, int fallback) const {
    auto it = fields.find(std::string(key));
    if (it == fields.end()) {
        return fallback;
    }
    try {
        return std::stoi(it->second);
    } catch (...) {
        return fallback;
    }
}

std::string IpcMessage::serialize() const {
    std::string out;
    for (const auto& [k, v] : fields) {
        out += k;
        out.push_back('=');
        out += escapeValue(v);
        out.push_back('\n');
    }
    return out;
}

bool IpcMessage::deserialize(std::string_view payload, IpcMessage& outMsg) {
    outMsg.fields.clear();
    size_t pos = 0;
    while (pos < payload.size()) {
        const size_t nl = payload.find('\n', pos);
        const std::string_view line = (nl == std::string_view::npos)
            ? payload.substr(pos)
            : payload.substr(pos, nl - pos);
        if (!line.empty()) {
            const size_t eq = line.find('=');
            if (eq == std::string_view::npos || eq == 0) {
                return false;
            }
            const std::string key(line.substr(0, eq));
            const std::string val = unescapeValue(line.substr(eq + 1));
            outMsg.fields[key] = val;
        }
        if (nl == std::string_view::npos) {
            break;
        }
        pos = nl + 1;
    }
    return true;
}

IpcMessage IpcMessage::makeOk(std::wstring_view message) {
    IpcMessage msg;
    msg.set("ok", "1");
    msg.set("code", std::to_string(static_cast<int>(IpcErrorCode::Ok)));
    if (!message.empty()) {
        msg.setWide("message", message);
    }
    return msg;
}

IpcMessage IpcMessage::makeError(IpcErrorCode code, std::wstring_view message) {
    IpcMessage msg;
    msg.set("ok", "0");
    msg.set("code", std::to_string(static_cast<int>(code)));
    msg.setWide("message", message);
    return msg;
}

bool IpcMessage::isOk() const {
    return get("ok", "0") == "1";
}

IpcErrorCode IpcMessage::errorCode() const {
    return static_cast<IpcErrorCode>(getInt("code", static_cast<int>(IpcErrorCode::InternalError)));
}

std::wstring getCurrentUserSidString() {
    HANDLE rawToken = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &rawToken)) {
        return L"default";
    }
    UniqueHandle token(rawToken);

    DWORD needed = 0;
    GetTokenInformation(token.get(), TokenUser, nullptr, 0, &needed);
    if (needed == 0) {
        return L"default";
    }

    std::vector<unsigned char> buf(needed);
    if (!GetTokenInformation(token.get(), TokenUser, buf.data(), needed, &needed)) {
        return L"default";
    }

    const auto* tokenUser = reinterpret_cast<const TOKEN_USER*>(buf.data());
    LPWSTR rawSid = nullptr;
    if (!ConvertSidToStringSidW(tokenUser->User.Sid, &rawSid) || !rawSid) {
        return L"default";
    }
    UniqueLocalPtr<wchar_t> sidGuard(rawSid);
    return std::wstring(sidGuard.get());
}

std::wstring getDefaultPipeName() {
    return L"\\\\.\\pipe\\CMonitor_" + getCurrentUserSidString();
}

std::wstring getDefaultLifecycleMutexName() {
    return L"Local\\CMonitor_Lifecycle_" + getCurrentUserSidString();
}

bool writePipeFrame(HANDLE pipe,
                    const IpcMessage& msg,
                    DWORD timeoutMs,
                    HANDLE cancelEvent) {
    const std::string payload = msg.serialize();
    if (payload.size() > kMaxIpcFrameBytes) {
        return false;
    }
    const uint32_t length = static_cast<uint32_t>(payload.size());
    std::vector<unsigned char> frame(sizeof(length) + payload.size());
    std::memcpy(frame.data(), &length, sizeof(length));
    if (!payload.empty()) {
        std::memcpy(frame.data() + sizeof(length), payload.data(), payload.size());
    }
    return writeExactOverlapped(
        pipe, frame.data(), static_cast<DWORD>(frame.size()), timeoutMs, cancelEvent);
}

bool readPipeFrame(HANDLE pipe,
                   IpcMessage& outMsg,
                   DWORD timeoutMs,
                   HANDLE cancelEvent) {
    uint32_t length = 0;
    if (!readExactOverlapped(pipe, &length, static_cast<DWORD>(sizeof(length)), timeoutMs, cancelEvent)) {
        return false;
    }
    if (length > kMaxIpcFrameBytes) {
        return false;
    }
    std::string payload(length, '\0');
    if (length > 0 &&
        !readExactOverlapped(pipe, payload.data(), static_cast<DWORD>(length), timeoutMs, cancelEvent)) {
        return false;
    }
    return IpcMessage::deserialize(payload, outMsg);
}

} // namespace cmonitor
