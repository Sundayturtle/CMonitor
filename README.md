# CMonitor

Lightweight Windows 10/11 background utility written in modern C++20 (pure WinAPI, zero third-party dependencies) that lets you launch games and apps natively on a chosen monitor directly from the Windows Explorer context menu.

## How It Works

Instead of injecting hooks or forcing window positions, CMonitor temporarily sets the selected display as the Windows primary monitor (`(0, 0)` on the virtual desktop) using the native CCD API (`QueryDisplayConfig` / `SetDisplayConfig`), launches the target application normally, tracks its process tree via a Job Object + I/O Completion Port (~0% idle CPU), and automatically restores the original display configuration once the application exits.

Key safety guarantees:
- Temporary switches **never** pass `SDC_SAVE_TO_DATABASE`, so Windows' persisted display layout stays intact across power loss or BSOD.
- Job Objects **never** set `JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE`, so closing or crashing CMonitor never kills your game.
- Atomic crash-recovery checkpoints (`recovery.ini` + `snapshot.bin`) handle daemon crashes, orphan process adoption, and hot-unplugged monitors.
- Single-monitor lock prevents conflicting concurrent switches to different displays while still allowing multiple launches on the same active monitor.

## Quick Start

1. Place `cmonitor.exe` in any folder (no installer or DLLs required — statically linked).
2. **Double-click `cmonitor.exe`**:
   - Automatically generates `config.ini` with documented defaults.
   - Registers the Explorer context menu (`enableContextMenu = true` by default, no admin rights required).
   - Starts the lightweight background coordinator with a system tray icon.
3. Right-click any `.exe`, `.bat`, `.cmd`, or `.lnk` file in Explorer → **Show more options** (`Shift + Right-click`) → **Launch on monitor** (or **Запустить на мониторе** on Russian Windows) → pick a display.
4. Click the **tray icon** anytime to restore displays, toggle the Explorer context menu, enable logon autostart, open `config.ini`, or exit.

If you move `cmonitor.exe` to a different folder and run it from there, Registry paths for autostart and the Explorer menu are automatically updated.

## Configuration (`config.ini`)

Lookup priority:
1. **Portable mode:** `config.ini` next to `cmonitor.exe` (used if it already exists there).
2. **Default mode:** `%LOCALAPPDATA%\CMonitor\config.ini` (auto-created on first run).

Logs (`cmonitor.log`) and crash-recovery files (`recovery.ini`, `snapshot.bin`) are always stored in `%LOCALAPPDATA%\CMonitor`.

### Options

| Key | Default | Description |
|-----|---------|-------------|
| `language` | `auto` | UI language (`auto` follows Windows UI language, `en` English, `ru` Russian). |
| `residentMode` | `true` | Keep coordinator running in background (`false` = exit automatically after all tracked apps close). |
| `enableContextMenu` | `true` | Register the Explorer context menu submenu (`HKCU`, no admin rights required). |
| `showTrayIcon` | `true` | Display the notification-area (system tray) status icon. |
| `autostart` | `false` | Start coordinator on Windows logon (synced with `HKCU\...\Run\CMonitor`). |
| `trayIconPath` | *(empty)* | Optional path to a custom `.ico` file. If empty, auto-loads `cmonitor.ico` (next to exe or AppData) or falls back to the built-in Windows monitor icon. |
| `switchSettleDelayMs` | `150` | Delay (ms) after switching primary monitor before launching the target. |
| `launcherGraceSeconds` | `10` | Bounded post-exit window (seconds) to detect games spawned by short-lived launchers (`0` disables). |
| `launcherWaitSeconds` | `2` | Delay (seconds) before scanning for newly spawned launcher child processes. |
| `enableLog` | `true` | Enable rotating UTF-8 log at `%LOCALAPPDATA%\CMonitor\cmonitor.log` (1 MB + `.old`). |

Optional `[LauncherRules]` section maps launcher executable names (case-insensitive) to one or more target game executables:

```ini
[LauncherRules]
launcher.exe = game.exe, game-win64-shipping.exe
```

## CLI Commands

Both `cmonitor.exe` (silent Windows GUI subsystem) and `cmonitor-cli.exe` (console output) share the same core library:

```powershell
# Display management
cmonitor-cli --list
cmonitor-cli --set-primary <index|devicePath>
cmonitor-cli --test-switch <index|devicePath> [seconds]
cmonitor-cli --restore

# Launching & coordinator control
cmonitor-cli --launch <index|devicePath> <targetPath> [args...]
cmonitor-cli --launch --monitor <index|devicePath> --target <targetPath> [--args <args>]
cmonitor-cli --status
cmonitor-cli --reload-config
cmonitor-cli --shutdown
cmonitor-cli --daemon

# Shell integration & autostart (HKCU, no admin rights required)
cmonitor-cli --install [--autostart]
cmonitor-cli --autostart <on|off>
cmonitor-cli --refresh-menu
cmonitor-cli --uninstall
```

## Project Structure

```text
src/
  common/    RAII wrappers (WinHandle.hpp), I18n, Paths, StringUtils, rotating Logger
  config/    ConfigManager (UTF-8 INI with English comment template)
  monitor/   MonitorManager & Win32DisplayBackend (CCD API)
  process/   ProcessManager (Job Objects + IOCP, UAC fallback, launcher heuristic) & ShortcutResolver
  ipc/       IpcProtocol, PipeServer, PipeClient, RecoveryStore, Coordinator
  shell/     ShellIntegration (HKCU ExtendedSubCommandsKey)
  app/       DisplayEventWindow, TrayIcon, AppCommands
  gui_main.cpp   cmonitor.exe entry point (WIN32 subsystem)
  cli_main.cpp   cmonitor-cli.exe entry point (console subsystem)
tests/       Zero-dependency unit & integration test suite (37 tests)
```

## Building & Testing

Requirements: CMake 3.20+ (configured for 4.1), Ninja, MinGW-w64 GCC 13+ (C++20).

```powershell
cmake -B build-release -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build-release --target cmonitor cmonitor-cli cmonitor_tests
.\build-release\cmonitor_tests.exe
```

Both executables are statically linked (`-static`) and depend only on standard Windows system DLLs (`ADVAPI32`, `KERNEL32`, `msvcrt`, `ole32`, `SHELL32`, `USER32`).

## Scope & Limitations (v1)

- On Windows 11, classic Registry context menus appear under **Show more options** (`Shift + Right-click`). Top-level menu support (`IExplorerCommand` COM + Sparse MSIX) is planned for a future version.
- Supports `.exe`, `.bat`, `.cmd`, and local `.lnk` shortcuts. Internet shortcuts (`.url`) and Microsoft Store/Xbox packaged apps (`AUMID`) are not supported in v1.
