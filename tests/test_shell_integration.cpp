#include "TestFramework.hpp"

#include "app/AppCommands.hpp"
#include "app/DisplayEventWindow.hpp"
#include "app/TrayIcon.hpp"
#include "common/I18n.hpp"
#include "common/WinHandle.hpp"
#include "shell/ShellIntegration.hpp"

#include <windows.h>

#include <atomic>
#include <string>
#include <vector>

namespace {

std::atomic<int> g_shellTestCounter{1};

struct ScopedSandboxRegistry {
    std::wstring rootSubKey;
    cmonitor::ShellRegistryPaths paths;

    ScopedSandboxRegistry() {
        const int id = g_shellTestCounter.fetch_add(1);
        rootSubKey = L"Software\\CMonitorTest_" + std::to_wstring(GetCurrentProcessId()) +
                     L"_" + std::to_wstring(id);
        paths.classesSubKey = rootSubKey + L"\\Classes";
        paths.runSubKey = rootSubKey + L"\\Run";
        paths.menuStoreKeyName = L"CMonitor.Menu";
        paths.runValueName = L"CMonitor";
        RegDeleteTreeW(HKEY_CURRENT_USER, rootSubKey.c_str());
    }

    ~ScopedSandboxRegistry() {
        RegDeleteTreeW(HKEY_CURRENT_USER, rootSubKey.c_str());
    }
};

std::wstring readRegString(const std::wstring& subKey, const wchar_t* valueName) {
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_READ, &raw) != ERROR_SUCCESS) {
        return {};
    }
    cmonitor::UniqueRegKey key(raw);
    DWORD type = 0;
    DWORD bytes = 0;
    if (RegQueryValueExW(key.get(), valueName, nullptr, &type, nullptr, &bytes) != ERROR_SUCCESS ||
        type != REG_SZ || bytes == 0) {
        return {};
    }
    std::wstring buf(bytes / sizeof(wchar_t), L'\0');
    if (RegQueryValueExW(key.get(), valueName, nullptr, &type,
                         reinterpret_cast<BYTE*>(buf.data()), &bytes) != ERROR_SUCCESS) {
        return {};
    }
    while (!buf.empty() && buf.back() == L'\0') {
        buf.pop_back();
    }
    return buf;
}

bool regKeyExists(const std::wstring& subKey) {
    HKEY raw = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, subKey.c_str(), 0, KEY_READ, &raw) != ERROR_SUCCESS) {
        return false;
    }
    cmonitor::UniqueRegKey key(raw);
    return true;
}

std::vector<cmonitor::MonitorInfo> makeSampleMonitors() {
    cmonitor::MonitorInfo m1;
    m1.index = 1;
    m1.devicePath = L"\\\\?\\DISPLAY#MON1#1";
    m1.friendlyName = L"KG271U";
    m1.width = 2560;
    m1.height = 1440;
    m1.refreshRateHz = 144.0;
    m1.isPrimary = true;

    cmonitor::MonitorInfo m2;
    m2.index = 2;
    m2.devicePath = L"\\\\?\\DISPLAY#MON2#2";
    m2.friendlyName = L"Laptop Panel";
    m2.width = 1920;
    m2.height = 1080;
    m2.refreshRateHz = 60.0;
    m2.isPrimary = false;

    return {m1, m2};
}

} // namespace

CM_TEST(test_parse_launch_args_named_and_positional) {
    {
        wchar_t a0[] = L"cmonitor.exe";
        wchar_t a1[] = L"--launch";
        wchar_t a2[] = L"--monitor";
        wchar_t a3[] = L"\\\\?\\DISPLAY#MON1#1";
        wchar_t a4[] = L"--target";
        wchar_t a5[] = L"C:\\Games\\Game.exe";
        wchar_t a6[] = L"--args";
        wchar_t a7[] = L"-windowed";
        wchar_t* argv[] = {a0, a1, a2, a3, a4, a5, a6, a7};

        cmonitor::ParsedLaunchArgs parsed;
        std::wstring err;
        CM_EXPECT_TRUE(cmonitor::parseLaunchArgs(8, argv, 2, parsed, err));
        CM_EXPECT_EQ(parsed.monitor, std::wstring(L"\\\\?\\DISPLAY#MON1#1"));
        CM_EXPECT_EQ(parsed.target, std::wstring(L"C:\\Games\\Game.exe"));
        CM_EXPECT_EQ(parsed.args, std::wstring(L"-windowed"));
    }

    {
        wchar_t a0[] = L"cmonitor-cli.exe";
        wchar_t a1[] = L"--launch";
        wchar_t a2[] = L"2";
        wchar_t a3[] = L"C:\\Windows\\System32\\cmd.exe";
        wchar_t a4[] = L"/c";
        wchar_t a5[] = L"echo hello world";
        wchar_t* argv[] = {a0, a1, a2, a3, a4, a5};

        cmonitor::ParsedLaunchArgs parsed;
        std::wstring err;
        CM_EXPECT_TRUE(cmonitor::parseLaunchArgs(6, argv, 2, parsed, err));
        CM_EXPECT_EQ(parsed.monitor, std::wstring(L"2"));
        CM_EXPECT_EQ(parsed.target, std::wstring(L"C:\\Windows\\System32\\cmd.exe"));
        CM_EXPECT_EQ(parsed.args, std::wstring(L"/c \"echo hello world\""));
    }
}

CM_TEST(test_shell_install_creates_progids_and_menu_items) {
    const auto prevLang = cmonitor::getActiveLanguage();
    cmonitor::setActiveLanguage(cmonitor::Language::Ru);

    ScopedSandboxRegistry sandbox;
    cmonitor::ShellIntegration shell(sandbox.paths);
    const auto monitors = makeSampleMonitors();
    const std::filesystem::path exePath = L"C:\\Tools\\CMonitor\\cmonitor.exe";

    CM_EXPECT_FALSE(shell.isInstalled());
    const auto res = shell.install(exePath, monitors, L"", false, false);
    CM_EXPECT_TRUE(res.ok);
    CM_EXPECT_TRUE(shell.isInstalled());

    for (const wchar_t* progId : {L"exefile", L"batfile", L"cmdfile", L"lnkfile"}) {
        const std::wstring key = sandbox.paths.classesSubKey + L"\\" + progId + L"\\shell\\CMonitor";
        CM_EXPECT_EQ(readRegString(key, L"MUIVerb"), std::wstring(L"Запустить на мониторе"));
        CM_EXPECT_EQ(readRegString(key, L"ExtendedSubCommandsKey"), std::wstring(L"CMonitor.Menu"));
    }

    const std::wstring store = sandbox.paths.classesSubKey + L"\\CMonitor.Menu\\shell";
    CM_EXPECT_TRUE(regKeyExists(store + L"\\01_mon"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\02_mon"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\99_refresh"));
    CM_EXPECT_FALSE(regKeyExists(store + L"\\98_restore"));

    const std::wstring cmd1 = readRegString(store + L"\\01_mon\\command", nullptr);
    CM_EXPECT_TRUE(cmd1.find(L"--launch --monitor \"\\\\?\\DISPLAY#MON1#1\" --target \"%1\"") != std::wstring::npos);

    cmonitor::setActiveLanguage(prevLang);
}

CM_TEST(test_shell_install_respects_english_and_russian_language) {
    const auto prevLang = cmonitor::getActiveLanguage();
    ScopedSandboxRegistry sandbox;
    cmonitor::ShellIntegration shell(sandbox.paths);
    const auto monitors = makeSampleMonitors();
    const std::filesystem::path exePath = L"C:\\Tools\\CMonitor\\cmonitor.exe";

    cmonitor::setActiveLanguage(cmonitor::Language::En);
    CM_EXPECT_TRUE(shell.install(exePath, monitors, L"", false, false).ok);
    CM_EXPECT_EQ(readRegString(sandbox.paths.classesSubKey + L"\\exefile\\shell\\CMonitor", L"MUIVerb"),
                 std::wstring(L"Launch on monitor"));
    CM_EXPECT_TRUE(readRegString(sandbox.paths.classesSubKey + L"\\CMonitor.Menu\\shell\\01_mon", L"MUIVerb")
                       .find(L"[Primary]") != std::wstring::npos);

    cmonitor::setActiveLanguage(cmonitor::Language::Ru);
    CM_EXPECT_TRUE(shell.install(exePath, monitors, L"", false, false).ok);
    CM_EXPECT_EQ(readRegString(sandbox.paths.classesSubKey + L"\\exefile\\shell\\CMonitor", L"MUIVerb"),
                 std::wstring(L"Запустить на мониторе"));
    CM_EXPECT_TRUE(readRegString(sandbox.paths.classesSubKey + L"\\CMonitor.Menu\\shell\\01_mon", L"MUIVerb")
                       .find(L"[Основной]") != std::wstring::npos);

    cmonitor::setActiveLanguage(prevLang);
}

CM_TEST(test_shell_refresh_locked_hides_other_monitors_and_adds_restore) {
    const auto prevLang = cmonitor::getActiveLanguage();
    cmonitor::setActiveLanguage(cmonitor::Language::Ru);

    ScopedSandboxRegistry sandbox;
    cmonitor::ShellIntegration shell(sandbox.paths);
    const auto monitors = makeSampleMonitors();
    const std::filesystem::path exePath = L"C:\\Tools\\CMonitor\\cmonitor.exe";

    CM_EXPECT_TRUE(shell.install(exePath, monitors, L"", false, false).ok);
    CM_EXPECT_TRUE(shell.refreshMenu(exePath, monitors, L"\\\\?\\DISPLAY#MON2#2").ok);

    const std::wstring store = sandbox.paths.classesSubKey + L"\\CMonitor.Menu\\shell";
    // Monitor 1 must be gone; only locked Monitor 2 + restore + refresh remain.
    CM_EXPECT_FALSE(regKeyExists(store + L"\\01_mon"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\02_mon"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\98_restore"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\99_refresh"));

    const std::wstring label2 = readRegString(store + L"\\02_mon", L"MUIVerb");
    CM_EXPECT_TRUE(label2.find(L"[Активен]") != std::wstring::npos);

    // Unlocking restores both monitors and removes 98_restore.
    CM_EXPECT_TRUE(shell.refreshMenu(exePath, monitors, L"").ok);
    CM_EXPECT_TRUE(regKeyExists(store + L"\\01_mon"));
    CM_EXPECT_TRUE(regKeyExists(store + L"\\02_mon"));
    CM_EXPECT_FALSE(regKeyExists(store + L"\\98_restore"));

    cmonitor::setActiveLanguage(prevLang);
}

CM_TEST(test_shell_autostart_toggle_and_clean_uninstall) {
    ScopedSandboxRegistry sandbox;
    cmonitor::ShellIntegration shell(sandbox.paths);
    const auto monitors = makeSampleMonitors();
    const std::filesystem::path exePath = L"C:\\Tools\\CMonitor\\cmonitor.exe";

    CM_EXPECT_TRUE(shell.install(exePath, monitors, L"", true, false).ok);
    CM_EXPECT_TRUE(shell.isAutostartEnabled());
    CM_EXPECT_EQ(readRegString(sandbox.paths.runSubKey, L"CMonitor"),
                 std::wstring(L"\"C:\\Tools\\CMonitor\\cmonitor.exe\" --daemon"));

    CM_EXPECT_TRUE(shell.setAutostart({}, false).ok);
    CM_EXPECT_FALSE(shell.isAutostartEnabled());

    CM_EXPECT_TRUE(shell.setAutostart(exePath, true).ok);
    CM_EXPECT_TRUE(shell.isAutostartEnabled());

    CM_EXPECT_TRUE(shell.uninstall(false).ok);
    CM_EXPECT_FALSE(shell.isInstalled());
    CM_EXPECT_FALSE(shell.isAutostartEnabled());
    CM_EXPECT_FALSE(regKeyExists(sandbox.paths.classesSubKey + L"\\CMonitor.Menu"));
}

CM_TEST(test_display_event_window_debounce_and_queryendsession) {
    std::atomic<int> displayChangeCount{0};
    std::atomic<int> sessionEndCount{0};

    cmonitor::DisplayEventWindow::Callbacks cbs;
    cbs.onDisplayChange = [&]() { displayChangeCount.fetch_add(1); };
    cbs.onSessionEnding = [&]() { sessionEndCount.fetch_add(1); };

    cmonitor::DisplayEventWindow win(cbs, 60);
    CM_EXPECT_TRUE(win.create());
    HWND hwnd = win.hwnd();
    CM_EXPECT_TRUE(hwnd != nullptr);

    // Three rapid WM_DISPLAYCHANGE messages must coalesce into 1 callback.
    PostMessageW(hwnd, WM_DISPLAYCHANGE, 32, 0);
    PostMessageW(hwnd, WM_DISPLAYCHANGE, 32, 0);
    PostMessageW(hwnd, WM_DISPLAYCHANGE, 32, 0);

    // Pump messages for ~180 ms.
    const DWORD start = GetTickCount();
    while ((GetTickCount() - start) < 180) {
        MSG msg{};
        while (PeekMessageW(&msg, hwnd, 0, 0, PM_REMOVE)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
        Sleep(10);
    }

    CM_EXPECT_EQ(displayChangeCount.load(), 1);

    // WM_QUERYENDSESSION must fire callback once and return TRUE.
    const LRESULT qres = SendMessageW(hwnd, WM_QUERYENDSESSION, 0, 0);
    CM_EXPECT_EQ(qres, static_cast<LRESULT>(TRUE));
    CM_EXPECT_EQ(sessionEndCount.load(), 1);

    // Second session-end notification is idempotent.
    SendMessageW(hwnd, WM_QUERYENDSESSION, 0, 0);
    CM_EXPECT_EQ(sessionEndCount.load(), 1);

    win.destroy();
}

CM_TEST(test_tray_icon_lifecycle_and_custom_notify) {
    std::atomic<int> notifyCount{0};
    cmonitor::DisplayEventWindow::Callbacks cbs;
    cbs.onCustomNotify = [&]() { notifyCount.fetch_add(1); };

    cmonitor::DisplayEventWindow win(cbs, 50);
    CM_EXPECT_TRUE(win.create());

    win.requestNotify();
    MSG msg{};
    while (PeekMessageW(&msg, win.hwnd(), 0, 0, PM_REMOVE)) {
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    CM_EXPECT_EQ(notifyCount.load(), 1);

    cmonitor::TrayIcon tray;
    const bool shown = tray.show(
        win.hwnd(),
        cmonitor::DisplayEventWindow::kTrayCallbackMsg,
        L"",
        L"CMonitor — test");
    if (shown) {
        CM_EXPECT_TRUE(tray.isVisible());
        tray.updateTooltip(L"CMonitor — updated");
        tray.readdAfterTaskbarRestart();
        CM_EXPECT_TRUE(tray.isVisible());
        tray.hide();
        CM_EXPECT_FALSE(tray.isVisible());
    }

    win.destroy();
}

CM_TEST(test_shell_uninstall_preserves_autostart_when_requested) {
    ScopedSandboxRegistry sandbox;
    cmonitor::ShellIntegration shell(sandbox.paths);
    const auto monitors = makeSampleMonitors();
    const std::filesystem::path exePath = L"C:\\Tools\\CMonitor\\cmonitor.exe";

    CM_EXPECT_TRUE(shell.install(exePath, monitors, L"", true, false).ok);
    CM_EXPECT_TRUE(shell.isInstalled());
    CM_EXPECT_TRUE(shell.isAutostartEnabled());

    // Toggling off only context menu must leave autostart untouched.
    CM_EXPECT_TRUE(shell.uninstall(false, false).ok);
    CM_EXPECT_FALSE(shell.isInstalled());
    CM_EXPECT_TRUE(shell.isAutostartEnabled());

    // Full uninstall removes autostart as well.
    CM_EXPECT_TRUE(shell.uninstall(false, true).ok);
    CM_EXPECT_FALSE(shell.isAutostartEnabled());
}
