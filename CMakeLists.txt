cmake_minimum_required(VERSION 4.1)
project(monitorchooser LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

enable_testing()

add_library(cmonitor_core STATIC
    src/common/I18n.cpp
    src/common/StringUtils.cpp
    src/common/Paths.cpp
    src/common/Logger.cpp
    src/config/ConfigManager.cpp
    src/monitor/Win32DisplayBackend.cpp
    src/monitor/MonitorManager.cpp
    src/process/ShortcutResolver.cpp
    src/process/ProcessManager.cpp
    src/ipc/RecoveryStore.cpp
    src/ipc/IpcProtocol.cpp
    src/ipc/PipeServer.cpp
    src/ipc/PipeClient.cpp
    src/ipc/Coordinator.cpp
    src/shell/ShellIntegration.cpp
    src/app/DisplayEventWindow.cpp
    src/app/TrayIcon.cpp
    src/app/AppCommands.cpp
)

target_include_directories(cmonitor_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(cmonitor_core PUBLIC
    UNICODE
    _UNICODE
    WIN32_LEAN_AND_MEAN
    NOMINMAX
    _WIN32_WINNT=0x0A00
)

if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
    target_compile_options(cmonitor_core PRIVATE -Wall -Wextra -Wpedantic)
endif()

target_link_libraries(cmonitor_core PUBLIC
    user32
    gdi32
    advapi32
    shell32
    ole32
    shlwapi
    uuid
)

function(cmonitor_configure_exe target_name)
    if(CMAKE_CXX_COMPILER_ID MATCHES "GNU|Clang")
        target_compile_options(${target_name} PRIVATE
            -Wall
            -Wextra
            -Wpedantic
            $<$<CONFIG:Release>:-ffunction-sections>
            $<$<CONFIG:Release>:-fdata-sections>
        )
    endif()
    if(MINGW)
        target_link_options(${target_name} PRIVATE
            -municode
            -static
            $<$<CONFIG:Release>:-Wl,--gc-sections>
            $<$<CONFIG:Release>:-s>
        )
    endif()
endfunction()

add_executable(cmonitor WIN32
    src/gui_main.cpp
)
target_link_libraries(cmonitor PRIVATE cmonitor_core)
cmonitor_configure_exe(cmonitor)

add_executable(cmonitor-cli
    src/cli_main.cpp
)
target_link_libraries(cmonitor-cli PRIVATE cmonitor_core)
cmonitor_configure_exe(cmonitor-cli)

add_executable(cmonitor_tests
    tests/test_main.cpp
    tests/test_common_config.cpp
    tests/test_monitor_manager.cpp
    tests/test_process_coordinator.cpp
    tests/test_shell_integration.cpp
)
target_link_libraries(cmonitor_tests PRIVATE cmonitor_core)
cmonitor_configure_exe(cmonitor_tests)

add_test(NAME cmonitor_tests COMMAND cmonitor_tests)
