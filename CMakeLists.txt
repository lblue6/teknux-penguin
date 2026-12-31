cmake_minimum_required(VERSION 3.22)

project(TeknuxPenguin
    VERSION 0.1.0
    DESCRIPTION "Lichii-inspired Qt6 frontend exclusively for TeknoParrot games on Linux & SteamOS"
    LANGUAGES CXX
)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

option(PARROTLICHII_BUILD_GUI "Build the Qt6 Widgets desktop/SteamOS GUI" ON)
option(PARROTLICHII_BUILD_TESTS "Build core unit tests" ON)

# ------------------------------------------------------------------------------
# Core library (pure C++20, zero Qt dependency for fast testing & reuse)
# ------------------------------------------------------------------------------
add_library(parrotlichii_core STATIC
    src/core/profile_filter.cpp
    src/core/xml_profile_parser.cpp
    src/core/json_metadata_parser.cpp
    src/core/library_scanner.cpp
    src/core/library_cache.cpp
    src/core/app_settings.cpp
    src/core/deck_keymap.cpp
    src/backend/runner_factory.cpp
    src/backend/wine_locator.cpp
    src/steamos/xdg_paths.cpp
    src/steamos/udev_checker.cpp
    src/steamos/steam_shortcut_writer.cpp
)

target_include_directories(parrotlichii_core PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_options(parrotlichii_core PRIVATE
    -Wall -Wextra -Wpedantic
)

find_package(Threads REQUIRED)
target_link_libraries(parrotlichii_core PUBLIC Threads::Threads)

# ------------------------------------------------------------------------------
# Headless CLI launcher (used by SteamOS Non-Steam shortcuts / scripts)
# ------------------------------------------------------------------------------
add_executable(parrotlichii-cli
    src/cli/main_cli.cpp
)
target_link_libraries(parrotlichii-cli PRIVATE parrotlichii_core)

# ------------------------------------------------------------------------------
# Qt6 Widgets GUI (Lichii-style frontend with TeknoParrot Red/Blue logo theme)
# ------------------------------------------------------------------------------
if(PARROTLICHII_BUILD_GUI)
    find_package(Qt6 REQUIRED COMPONENTS Core Gui Widgets Svg)
    set(CMAKE_AUTOMOC ON)
    set(CMAKE_AUTORCC ON)
    set(CMAKE_AUTOUIC ON)

    add_executable(parrotlichii
        src/ui/theme.cpp
        src/ui/spotlight_header.cpp
        src/ui/settings_dialog.cpp
        src/ui/pause_exit_dialog.cpp
        src/ui/main_window.cpp
        src/ui/main.cpp
        resources.qrc
    )

    target_link_libraries(parrotlichii PRIVATE
        parrotlichii_core
        Qt6::Core
        Qt6::Gui
        Qt6::Widgets
        Qt6::Svg
    )

    install(TARGETS parrotlichii parrotlichii-cli RUNTIME DESTINATION bin)
    install(FILES assets/icons/teknux_penguin.png DESTINATION share/icons/hicolor/256x256/apps RENAME parrotlichii.png)
    install(FILES packaging/parrotlichii.desktop DESTINATION share/applications)
endif()

# ------------------------------------------------------------------------------
# Unit tests
# ------------------------------------------------------------------------------
if(PARROTLICHII_BUILD_TESTS)
    enable_testing()
    add_executable(parrotlichii_tests tests/test_core.cpp)
    target_link_libraries(parrotlichii_tests PRIVATE parrotlichii_core)
    add_test(NAME core_tests COMMAND parrotlichii_tests)
endif()
