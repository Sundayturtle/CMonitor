#include "common/I18n.hpp"

#include "common/StringUtils.hpp"

#include <windows.h>

#include <atomic>

namespace cmonitor {
namespace {

std::atomic<int> g_activeLanguage{static_cast<int>(Language::En)};

constexpr UiStrings kEnglishStrings = {
    // Monitor labels
    L"Hz",
    L"[Primary]",
    L"[Active]",

    // Explorer context menu
    L"Launch on monitor",
    L"Unlock and restore monitor",
    L"Refresh monitor list",
    L"Explorer context menu installed.",
    L"Explorer context menu removed.",
    L"Explorer monitor list updated.",
    L"Autostart enabled.",
    L"Autostart disabled.",
    L"Some registry entries could not be removed.",

    // Coordinator messages
    L"Another monitor is currently active (",
    L"). Close running apps or run --restore.",

    // Tray tooltip & menu
    L"CMonitor \u2014 idle",
    L"CMonitor \u2014 active: ",
    L" (sessions: ",
    L"State: idle",
    L"Active: ",
    L"Restore monitor",
    L"Refresh monitor list",
    L"Explorer context menu",
    L"Start with Windows",
    L"Keep running in background (residentMode)",
    L"Language",
    L"Auto (System)",
    L"English",
    L"Русский",
    L"Open config.ini",
    L"Reload config.ini",
    L"Open log",
    L"Exit",

    // GUI dialogs
    L"CMonitor \u2014 Status",
    L"CMonitor \u2014 Launch Error",
    L"CMonitor \u2014 Connection Error",
    L"CMonitor \u2014 Monitor Locked",
    L"CMonitor \u2014 Install",
    L"CMonitor \u2014 Install Error",
    L"CMonitor \u2014 Uninstall",
    L"CMonitor \u2014 Uninstall Error",
    L"CMonitor \u2014 Refresh Menu",
    L"CMonitor \u2014 Restore",
    L"CMonitor \u2014 Autostart",
    L"CMonitor \u2014 Context Menu",
    L"\n\nOn Windows 11, \"Launch on monitor\" is located under:\nRight-click file \u2192 Show more options (Shift + Right-click).",
    L"\nBackground coordinator autostart enabled.",
    L"Failed to enumerate monitors: ",
    L"Failed to communicate with coordinator.",
    L"Failed to launch application.",
    L"Failed to restore monitor.",
    L"Unknown command: ",
    L"Coordinator: running (PID ",
    L"Coordinator: stopped\n",
    L"State: ",
    L"locked",
    L"idle",
    L"Active sessions: ",
    L"Active monitor: ",
    L"Context menu: ",
    L"installed",
    L"not installed",
    L"Autostart: ",
    L"enabled",
    L"disabled",
    L"Config: "
};

constexpr UiStrings kRussianStrings = {
    // Monitor labels
    L"Гц",
    L"[Основной]",
    L"[Активен]",

    // Explorer context menu
    L"Запустить на мониторе",
    L"Снять блокировку и восстановить монитор",
    L"Обновить список мониторов",
    L"Интеграция с меню проводника установлена.",
    L"Интеграция с меню проводника удалена.",
    L"Список мониторов в меню обновлён.",
    L"Автозапуск включён.",
    L"Автозапуск отключён.",
    L"Часть записей реестра не удалось удалить.",

    // Coordinator messages
    L"Другой монитор сейчас активен (",
    L"). Завершите текущие приложения или выполните --restore.",

    // Tray tooltip & menu
    L"CMonitor \u2014 ожидание",
    L"CMonitor \u2014 активен: ",
    L" (сессий: ",
    L"Состояние: ожидание",
    L"Активен: ",
    L"Сбросить монитор (восстановить)",
    L"Обновить список мониторов",
    L"Контекстное меню проводника",
    L"Автозапуск с Windows",
    L"Работать в фоне (residentMode)",
    L"Язык / Language",
    L"Авто (системный)",
    L"English",
    L"Русский",
    L"Открыть config.ini",
    L"Перечитать config.ini",
    L"Открыть лог",
    L"Выход",

    // GUI dialogs
    L"CMonitor \u2014 статус",
    L"CMonitor \u2014 ошибка запуска",
    L"CMonitor \u2014 ошибка связи",
    L"CMonitor \u2014 монитор заблокирован",
    L"CMonitor \u2014 установка",
    L"CMonitor \u2014 ошибка установки",
    L"CMonitor \u2014 удаление",
    L"CMonitor \u2014 ошибка удаления",
    L"CMonitor \u2014 обновление меню",
    L"CMonitor \u2014 восстановление",
    L"CMonitor \u2014 автозапуск",
    L"CMonitor \u2014 меню проводника",
    L"\n\nВ Windows 11 пункт «Запустить на мониторе» находится в меню:\nПКМ по файлу \u2192 Показать дополнительные параметры (Shift + ПКМ).",
    L"\nАвтозапуск фонового координатора включён.",
    L"Не удалось получить список мониторов: ",
    L"Не удалось связаться с координатором CMonitor.",
    L"Не удалось запустить приложение.",
    L"Не удалось восстановить монитор.",
    L"Неизвестная команда: ",
    L"Координатор: запущен (PID ",
    L"Координатор: остановлен\n",
    L"Состояние: ",
    L"заблокирован",
    L"ожидание",
    L"Активных сессий: ",
    L"Активный монитор: ",
    L"Контекстное меню: ",
    L"установлено",
    L"не установлено",
    L"Автозапуск: ",
    L"включён",
    L"отключён",
    L"Настройки: "
};

} // namespace

Language detectSystemLanguage() noexcept {
    const LANGID uiLang = GetUserDefaultUILanguage();
    return (PRIMARYLANGID(uiLang) == LANG_RUSSIAN) ? Language::Ru : Language::En;
}

std::wstring normalizeLanguageSetting(std::wstring_view raw) {
    const std::wstring lower = toLower(trim(raw));
    if (lower == L"auto" || lower == L"system") {
        return L"auto";
    }
    if (lower == L"en" || lower == L"eng" || lower == L"english") {
        return L"en";
    }
    if (lower == L"ru" || lower == L"rus" || lower == L"russian") {
        return L"ru";
    }
    return {};
}

Language resolveLanguage(std::wstring_view configValue, Language systemFallback) noexcept {
    const std::wstring normalized = normalizeLanguageSetting(configValue);
    if (normalized == L"ru") {
        return Language::Ru;
    }
    if (normalized == L"en") {
        return Language::En;
    }
    return systemFallback;
}

void setActiveLanguage(Language lang) noexcept {
    g_activeLanguage.store(static_cast<int>(lang), std::memory_order_relaxed);
}

Language getActiveLanguage() noexcept {
    return static_cast<Language>(g_activeLanguage.load(std::memory_order_relaxed));
}

const UiStrings& uiStrings(Language lang) noexcept {
    return (lang == Language::Ru) ? kRussianStrings : kEnglishStrings;
}

const UiStrings& uiStrings() noexcept {
    return uiStrings(getActiveLanguage());
}

} // namespace cmonitor
