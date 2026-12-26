#include "ipc/RecoveryStore.hpp"

#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "monitor/MonitorManager.hpp"

#include <cstdint>
#include <fstream>
#include <sstream>
#include <string>

namespace cmonitor {
namespace {

void stripUtf8Bom(std::string& text) {
    if (text.size() >= 3 &&
        static_cast<unsigned char>(text[0]) == 0xEF &&
        static_cast<unsigned char>(text[1]) == 0xBB &&
        static_cast<unsigned char>(text[2]) == 0xBF) {
        text.erase(0, 3);
    }
}

bool parseUint64(std::wstring_view raw, uint64_t& outValue) {
    const std::wstring s = trim(raw);
    if (s.empty()) {
        return false;
    }
    try {
        size_t idx = 0;
        const unsigned long long val = std::stoull(s, &idx, 10);
        if (idx != s.size()) {
            return false;
        }
        outValue = static_cast<uint64_t>(val);
        return true;
    } catch (...) {
        return false;
    }
}

bool parseProcessPair(std::wstring_view raw, ProcessIdentity& outId) {
    const size_t comma = raw.find(L',');
    if (comma == std::wstring_view::npos) {
        return false;
    }
    uint64_t pidVal = 0;
    uint64_t timeVal = 0;
    if (!parseUint64(raw.substr(0, comma), pidVal) ||
        !parseUint64(raw.substr(comma + 1), timeVal)) {
        return false;
    }
    if (pidVal == 0) {
        return false;
    }
    outId.pid = static_cast<DWORD>(pidVal);
    outId.creationTime = timeVal;
    return true;
}

} // namespace

bool RecoveryStore::save(const RecoveryCheckpoint& checkpoint,
                         const std::filesystem::path& recoveryIniPath,
                         const std::filesystem::path& snapshotBinPath) {
    // Write snapshot.bin using MonitorManager's exact binary format first.
    if (!MonitorManager::saveSnapshotFiles(checkpoint.snapshot, recoveryIniPath, snapshotBinPath)) {
        return false;
    }

    // Rewrite recovery.ini atomically to include daemon identity and tracked session PIDs
    // while keeping the exact [Recovery] / [OriginalPositions] keys MonitorManager reads.
    std::wstring ini;
    ini += L"[Recovery]\r\n";
    ini += L"originalPrimaryDevicePath = " + checkpoint.snapshot.originalPrimaryDevicePath + L"\r\n";
    ini += L"activeMonitorDevicePath = " + checkpoint.snapshot.activeMonitorDevicePath + L"\r\n";
    ini += L"daemonPid = " + std::to_wstring(checkpoint.daemonProcess.pid) + L"\r\n";
    ini += L"daemonCreationTime = " + std::to_wstring(checkpoint.daemonProcess.creationTime) + L"\r\n";

    ini += L"\r\n[OriginalPositions]\r\n";
    for (const auto& pos : checkpoint.snapshot.originalPositions) {
        ini += pos.devicePath + L" = " + std::to_wstring(pos.posX) + L"," +
               std::to_wstring(pos.posY) + L"\r\n";
    }

    ini += L"\r\n[Sessions]\r\n";
    for (size_t i = 0; i < checkpoint.trackedProcesses.size(); ++i) {
        const auto& proc = checkpoint.trackedProcesses[i];
        if (proc.pid == 0) {
            continue;
        }
        ini += L"proc" + std::to_wstring(i) + L" = " +
               std::to_wstring(proc.pid) + L"," +
               std::to_wstring(proc.creationTime) + L"\r\n";
    }

    const std::string utf8 = wideToUtf8(ini);
    DWORD err = ERROR_SUCCESS;
    if (!atomicWriteFile(recoveryIniPath, utf8.data(), utf8.size(), &err)) {
        Logger::instance().logWin32Error(L"RecoveryStore", L"atomicWriteFile(recovery.ini)", err);
        return false;
    }
    return true;
}

bool RecoveryStore::load(const std::filesystem::path& recoveryIniPath,
                         const std::filesystem::path& snapshotBinPath,
                         RecoveryCheckpoint& outCheckpoint) {
    outCheckpoint = RecoveryCheckpoint{};
    if (!MonitorManager::loadSnapshotFiles(recoveryIniPath, snapshotBinPath, outCheckpoint.snapshot)) {
        return false;
    }

    std::ifstream iniFile(recoveryIniPath, std::ios::binary);
    if (!iniFile.is_open()) {
        return false;
    }

    std::ostringstream buffer;
    buffer << iniFile.rdbuf();
    std::string rawUtf8 = buffer.str();
    stripUtf8Bom(rawUtf8);

    std::wistringstream lines(utf8ToWide(rawUtf8));
    std::wstring line;
    std::wstring section;

    while (std::getline(lines, line)) {
        const std::wstring trimmedLine = trim(line);
        if (trimmedLine.empty() || trimmedLine.front() == L';' || trimmedLine.front() == L'#') {
            continue;
        }
        if (trimmedLine.front() == L'[' && trimmedLine.back() == L']') {
            section = toLower(trim(trimmedLine.substr(1, trimmedLine.size() - 2)));
            continue;
        }
        const size_t eq = trimmedLine.find(L'=');
        if (eq == std::wstring::npos) {
            continue;
        }
        const std::wstring key = toLower(trim(trimmedLine.substr(0, eq)));
        const std::wstring val = trim(trimmedLine.substr(eq + 1));

        if (section == L"recovery") {
            if (key == L"daemonpid") {
                uint64_t pidVal = 0;
                if (parseUint64(val, pidVal)) {
                    outCheckpoint.daemonProcess.pid = static_cast<DWORD>(pidVal);
                }
            } else if (key == L"daemoncreationtime") {
                uint64_t ctime = 0;
                if (parseUint64(val, ctime)) {
                    outCheckpoint.daemonProcess.creationTime = ctime;
                }
            }
        } else if (section == L"sessions") {
            ProcessIdentity proc;
            if (parseProcessPair(val, proc)) {
                outCheckpoint.trackedProcesses.push_back(proc);
            }
        }
    }

    return true;
}

void RecoveryStore::remove(const std::filesystem::path& recoveryIniPath,
                           const std::filesystem::path& snapshotBinPath) {
    MonitorManager::removeSnapshotFiles(recoveryIniPath, snapshotBinPath);
}

} // namespace cmonitor
