#include "TestFramework.hpp"

#include "common/I18n.hpp"
#include "common/Logger.hpp"
#include "common/Paths.hpp"
#include "common/StringUtils.hpp"
#include "config/ConfigManager.hpp"
#include "monitor/MonitorTypes.hpp"

#include <windows.h>

#include <filesystem>
#include <fstream>
#include <sstream>

namespace {

std::filesystem::path makeTempDir(const std::wstring& suffix) {
    const auto base = std::filesystem::temp_directory_path() / (L"cmonitor_test_" + suffix);
    std::error_code ec;
    std::filesystem::remove_all(base, ec);
    std::filesystem::create_directories(base, ec);
    return base;
}

} // namespace

CM_TEST(test_string_utils_utf8_cyrillic_and_csv) {
    const std::wstring original = L"Запустить на мониторе — 144 Гц";
    const std::string utf8 = cmonitor::wideToUtf8(original);
    const std::wstring roundTrip = cmonitor::utf8ToWide(utf8);
    CM_EXPECT_EQ(roundTrip, original);

    const auto items = cmonitor::splitCsv(L" game1.exe , , game2.exe,  ");
    CM_EXPECT_EQ(items.size(), static_cast<size_t>(2));
    CM_EXPECT_EQ(items[0], std::wstring(L"game1.exe"));
    CM_EXPECT_EQ(items[1], std::wstring(L"game2.exe"));
    CM_EXPECT_EQ(cmonitor::toLower(L"Launcher.EXE"), std::wstring(L"launcher.exe"));
}

CM_TEST(test_logger_format_and_rotation) {
    const std::wstring errText = cmonitor::Logger::formatWin32Error(ERROR_FILE_NOT_FOUND);
    CM_EXPECT_FALSE(errText.empty());

    const auto dir = makeTempDir(L"log");
    const auto logPath = dir / L"test.log";
    cmonitor::Logger::instance().initialize(logPath, true, cmonitor::LogLevel::Info, 256);

    for (int i = 0; i < 10; ++i) {
        cmonitor::Logger::instance().log(
            cmonitor::LogLevel::Info, L"Test",
            L"Log entry with Cyrillic text: Монитор " + std::to_wstring(i));
    }

    CM_EXPECT_TRUE(std::filesystem::exists(logPath));
    CM_EXPECT_TRUE(std::filesystem::exists(std::filesystem::path(logPath.wstring() + L".old")));

    cmonitor::Logger::instance().setEnabled(false);
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_config_missing_returns_defaults) {
    const auto dir = makeTempDir(L"cfg_missing");
    const auto cfg = cmonitor::ConfigManager::load(dir / L"does_not_exist.ini");
    CM_EXPECT_TRUE(cfg.residentMode);
    CM_EXPECT_EQ(cfg.switchSettleDelayMs, 150);
    CM_EXPECT_EQ(cfg.launcherGraceSeconds, 10);
    CM_EXPECT_EQ(cfg.launcherWaitSeconds, 2);
    CM_EXPECT_TRUE(cfg.enableLog);
    CM_EXPECT_TRUE(cfg.launcherRules.empty());
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_config_save_and_load_round_trip) {
    const auto dir = makeTempDir(L"cfg_rt");
    const auto path = dir / L"config.ini";

    cmonitor::AppConfig out;
    out.residentMode = false;
    out.switchSettleDelayMs = 250;
    out.launcherGraceSeconds = 15;
    out.launcherWaitSeconds = 3;
    out.enableLog = false;
    out.launcherRules[L"launcher.exe"] = {L"game1.exe", L"game2.exe"};

    CM_EXPECT_TRUE(cmonitor::ConfigManager::save(path, out));

    const auto in = cmonitor::ConfigManager::load(path);
    CM_EXPECT_FALSE(in.residentMode);
    CM_EXPECT_EQ(in.switchSettleDelayMs, 250);
    CM_EXPECT_EQ(in.launcherGraceSeconds, 15);
    CM_EXPECT_EQ(in.launcherWaitSeconds, 3);
    CM_EXPECT_FALSE(in.enableLog);
    CM_EXPECT_TRUE(in.launcherRules.count(L"launcher.exe") == 1);
    CM_EXPECT_EQ(in.launcherRules.at(L"launcher.exe").size(), static_cast<size_t>(2));
    CM_EXPECT_EQ(in.launcherRules.at(L"launcher.exe")[0], std::wstring(L"game1.exe"));
    CM_EXPECT_EQ(in.launcherRules.at(L"launcher.exe")[1], std::wstring(L"game2.exe"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_config_malformed_and_defaults) {
    const auto dir = makeTempDir(L"cfg_malformed");
    const auto path = dir / L"config.ini";

    {
        std::ofstream f(path, std::ios::binary);
        // UTF-8 BOM + comments + negative/invalid values + mixed-case duplicate rules
        const unsigned char bom[] = {0xEF, 0xBB, 0xBF};
        f.write(reinterpret_cast<const char*>(bom), sizeof(bom));
        f << "# comment\r\n"
          << "[General]\r\n"
          << "residentMode = maybe\r\n"
          << "switchSettleDelayMs = -50\r\n"
          << "launcherGraceSeconds = abc\r\n"
          << "launcherWaitSeconds = 4\r\n"
          << "; another comment\r\n"
          << "[LauncherRules]\r\n"
          << "MyLauncher.EXE = GameA.EXE, gamea.exe, GameB.exe\r\n";
    }

    const auto cfg = cmonitor::ConfigManager::load(path);
    CM_EXPECT_TRUE(cfg.residentMode);              // default preserved
    CM_EXPECT_EQ(cfg.switchSettleDelayMs, 0);      // negative clamped to 0
    CM_EXPECT_EQ(cfg.launcherGraceSeconds, 10);    // default preserved
    CM_EXPECT_EQ(cfg.launcherWaitSeconds, 4);      // valid parsed
    CM_EXPECT_TRUE(cfg.launcherRules.count(L"mylauncher.exe") == 1);
    CM_EXPECT_EQ(cfg.launcherRules.at(L"mylauncher.exe").size(), static_cast<size_t>(2));
    CM_EXPECT_EQ(cfg.launcherRules.at(L"mylauncher.exe")[0], std::wstring(L"gamea.exe"));
    CM_EXPECT_EQ(cfg.launcherRules.at(L"mylauncher.exe")[1], std::wstring(L"gameb.exe"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_config_path_portable_and_appdata_fallback) {
    const auto exeDir = makeTempDir(L"path_exe");
    const auto appDataDir = makeTempDir(L"path_appdata");

    // No config next to exe -> falls back to AppData.
    CM_EXPECT_EQ(cmonitor::resolveConfigPathForDir(exeDir, appDataDir),
                 appDataDir / L"config.ini");

    // Portable config next to exe takes priority.
    {
        std::ofstream f(exeDir / L"config.ini", std::ios::binary);
        f << "[General]\r\nshowTrayIcon = false\r\n";
    }
    CM_EXPECT_EQ(cmonitor::resolveConfigPathForDir(exeDir, appDataDir),
                 exeDir / L"config.ini");

    std::error_code ec;
    std::filesystem::remove_all(exeDir, ec);
    std::filesystem::remove_all(appDataDir, ec);
}

CM_TEST(test_custom_tray_icon_resolution_priority) {
    const auto exeDir = makeTempDir(L"ico_exe");
    const auto appDataDir = makeTempDir(L"ico_appdata");

    // None exist -> empty path (caller uses built-in Windows monitor icon).
    CM_EXPECT_TRUE(cmonitor::resolveCustomTrayIconPath(L"", exeDir, appDataDir).empty());

    // Priority 3: AppData cmonitor.ico
    const auto appDataIco = appDataDir / L"cmonitor.ico";
    { std::ofstream f(appDataIco, std::ios::binary); f << "ico"; }
    CM_EXPECT_EQ(cmonitor::resolveCustomTrayIconPath(L"", exeDir, appDataDir), appDataIco);

    // Priority 2: exeDir cmonitor.ico overrides AppData
    const auto exeDirIco = exeDir / L"cmonitor.ico";
    { std::ofstream f(exeDirIco, std::ios::binary); f << "ico"; }
    CM_EXPECT_EQ(cmonitor::resolveCustomTrayIconPath(L"", exeDir, appDataDir), exeDirIco);

    // Priority 1: explicit trayIconPath overrides both (with or without surrounding quotes)
    const auto explicitIco = exeDir / L"custom.ico";
    { std::ofstream f(explicitIco, std::ios::binary); f << "ico"; }
    CM_EXPECT_EQ(cmonitor::resolveCustomTrayIconPath(L"custom.ico", exeDir, appDataDir), explicitIco);
    CM_EXPECT_EQ(cmonitor::resolveCustomTrayIconPath(L"\"" + explicitIco.wstring() + L"\"", exeDir, appDataDir), explicitIco);

    // ConfigManager::load must also strip quotes pasted from Explorer "Copy as path".
    const auto cfgPath = exeDir / L"quoted.ini";
    {
        std::ofstream f(cfgPath, std::ios::binary);
        f << "[General]\r\ntrayIconPath = \"" << cmonitor::wideToUtf8(explicitIco.wstring()) << "\"\r\n";
    }
    CM_EXPECT_EQ(cmonitor::ConfigManager::load(cfgPath).trayIconPath, explicitIco.wstring());

    std::error_code ec;
    std::filesystem::remove_all(exeDir, ec);
    std::filesystem::remove_all(appDataDir, ec);
}

CM_TEST(test_config_load_or_create_with_tray_and_autostart) {
    const auto dir = makeTempDir(L"cfg_autocreate");
    const auto path = dir / L"config.ini";
    CM_EXPECT_FALSE(std::filesystem::exists(path));

    auto cfg = cmonitor::ConfigManager::loadOrCreate(path);
    CM_EXPECT_TRUE(std::filesystem::exists(path));
    CM_EXPECT_EQ(cfg.language, std::wstring(L"auto"));
    CM_EXPECT_TRUE(cfg.enableContextMenu);
    CM_EXPECT_TRUE(cfg.showTrayIcon);
    CM_EXPECT_FALSE(cfg.autostart);
    CM_EXPECT_TRUE(cfg.trayIconPath.empty());

    // Verify generated file contains English comments and key names.
    {
        std::ifstream f(path, std::ios::binary);
        std::ostringstream ss;
        ss << f.rdbuf();
        const std::string text = ss.str();
        CM_EXPECT_TRUE(text.find("# CMonitor Configuration") != std::string::npos);
        CM_EXPECT_TRUE(text.find("language = auto") != std::string::npos);
        CM_EXPECT_TRUE(text.find("enableContextMenu = true") != std::string::npos);
        CM_EXPECT_TRUE(text.find("showTrayIcon = true") != std::string::npos);
        CM_EXPECT_TRUE(text.find("autostart = false") != std::string::npos);
        CM_EXPECT_TRUE(text.find("trayIconPath =") != std::string::npos);
    }

    // Round-trip preserving case on trayIconPath and explicit language.
    cfg.language = L"ru";
    cfg.enableContextMenu = false;
    cfg.showTrayIcon = false;
    cfg.autostart = true;
    cfg.trayIconPath = L"C:\\Icons\\MyMonitor.ico";
    CM_EXPECT_TRUE(cmonitor::ConfigManager::save(path, cfg));

    const auto reloaded = cmonitor::ConfigManager::load(path);
    CM_EXPECT_EQ(reloaded.language, std::wstring(L"ru"));
    CM_EXPECT_FALSE(reloaded.enableContextMenu);
    CM_EXPECT_FALSE(reloaded.showTrayIcon);
    CM_EXPECT_TRUE(reloaded.autostart);
    CM_EXPECT_EQ(reloaded.trayIconPath, std::wstring(L"C:\\Icons\\MyMonitor.ico"));

    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
}

CM_TEST(test_i18n_language_resolution_and_strings) {
    CM_EXPECT_TRUE(cmonitor::resolveLanguage(L"en", cmonitor::Language::Ru) == cmonitor::Language::En);
    CM_EXPECT_TRUE(cmonitor::resolveLanguage(L"ru", cmonitor::Language::En) == cmonitor::Language::Ru);
    CM_EXPECT_TRUE(cmonitor::resolveLanguage(L"auto", cmonitor::Language::Ru) == cmonitor::Language::Ru);
    CM_EXPECT_TRUE(cmonitor::resolveLanguage(L"auto", cmonitor::Language::En) == cmonitor::Language::En);
    CM_EXPECT_TRUE(cmonitor::resolveLanguage(L"invalid", cmonitor::Language::En) == cmonitor::Language::En);
    CM_EXPECT_EQ(cmonitor::normalizeLanguageSetting(L"EN"), std::wstring(L"en"));
    CM_EXPECT_EQ(cmonitor::normalizeLanguageSetting(L"russian"), std::wstring(L"ru"));
    CM_EXPECT_TRUE(cmonitor::normalizeLanguageSetting(L"fr").empty());

    cmonitor::MonitorInfo mon;
    mon.index = 1;
    mon.friendlyName = L"KG271U";
    mon.width = 2560;
    mon.height = 1440;
    mon.refreshRateHz = 144.0;
    mon.isPrimary = true;

    const auto enLabel = cmonitor::formatMonitorLabel(mon, cmonitor::Language::En);
    const auto ruLabel = cmonitor::formatMonitorLabel(mon, cmonitor::Language::Ru);
    CM_EXPECT_TRUE(enLabel.find(L"Hz") != std::wstring::npos);
    CM_EXPECT_TRUE(enLabel.find(L"[Primary]") != std::wstring::npos);
    CM_EXPECT_TRUE(ruLabel.find(L"Гц") != std::wstring::npos);
    CM_EXPECT_TRUE(ruLabel.find(L"[Основной]") != std::wstring::npos);
}
