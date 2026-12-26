#include "process/ShortcutResolver.hpp"

#include "common/Logger.hpp"
#include "common/WinHandle.hpp"

#include <shlobj.h>
#include <shobjidl.h>

#include <vector>

namespace cmonitor {

bool resolveShortcut(const std::filesystem::path& lnkPath,
                     ResolvedTarget& outTarget,
                     std::wstring* outError) {
    outTarget = ResolvedTarget{};

    ScopedComInit com(COINIT_APARTMENTTHREADED);
    if (!com.ok()) {
        if (outError) {
            *outError = L"CoInitializeEx failed (HRESULT " + std::to_wstring(com.result()) + L")";
        }
        Logger::instance().logWin32Error(L"ShortcutResolver", L"CoInitializeEx",
                                         static_cast<DWORD>(com.result()));
        return false;
    }

    ComPtr<IShellLinkW> shellLink;
    HRESULT hr = CoCreateInstance(
        CLSID_ShellLink,
        nullptr,
        CLSCTX_INPROC_SERVER,
        IID_IShellLinkW,
        reinterpret_cast<void**>(shellLink.put()));
    if (FAILED(hr) || !shellLink) {
        if (outError) {
            *outError = L"CoCreateInstance(CLSID_ShellLink) failed";
        }
        Logger::instance().logWin32Error(L"ShortcutResolver", L"CoCreateInstance",
                                         static_cast<DWORD>(hr));
        return false;
    }

    ComPtr<IPersistFile> persistFile;
    hr = shellLink->QueryInterface(IID_IPersistFile, reinterpret_cast<void**>(persistFile.put()));
    if (FAILED(hr) || !persistFile) {
        if (outError) {
            *outError = L"QueryInterface(IPersistFile) failed";
        }
        Logger::instance().logWin32Error(L"ShortcutResolver", L"QueryInterface(IPersistFile)",
                                         static_cast<DWORD>(hr));
        return false;
    }

    hr = persistFile->Load(lnkPath.c_str(), STGM_READ);
    if (FAILED(hr)) {
        if (outError) {
            *outError = L"Failed to load shortcut: " + lnkPath.wstring();
        }
        Logger::instance().logWin32Error(L"ShortcutResolver", L"IPersistFile::Load",
                                         static_cast<DWORD>(hr));
        return false;
    }

    wchar_t targetBuf[MAX_PATH * 4]{};
    hr = shellLink->GetPath(targetBuf, static_cast<int>(std::size(targetBuf)), nullptr, SLGP_RAWPATH);
    if (FAILED(hr) || targetBuf[0] == L'\0') {
        if (outError) {
            *outError = L"Shortcut does not point to a local executable path.";
        }
        Logger::instance().log(LogLevel::Warning, L"ShortcutResolver",
            L"Shortcut has no local target path: " + lnkPath.wstring());
        return false;
    }

    wchar_t argsBuf[4096]{};
    shellLink->GetArguments(argsBuf, static_cast<int>(std::size(argsBuf)));

    wchar_t workDirBuf[MAX_PATH * 4]{};
    shellLink->GetWorkingDirectory(workDirBuf, static_cast<int>(std::size(workDirBuf)));

    outTarget.targetPath = targetBuf;
    outTarget.arguments = argsBuf;
    if (workDirBuf[0] != L'\0') {
        outTarget.workingDirectory = workDirBuf;
    } else {
        outTarget.workingDirectory = outTarget.targetPath.parent_path();
    }

    return true;
}

} // namespace cmonitor
