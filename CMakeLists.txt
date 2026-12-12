cmake_minimum_required(VERSION 3.20)

file(STRINGS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION" TIO_GUI_VERSION LIMIT_COUNT 1)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/VERSION")

project(
  tio-gui
  VERSION "${TIO_GUI_VERSION}"
  DESCRIPTION "A lightweight, reliable GUI for tio"
  LANGUAGES C
)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)

option(TIO_GUI_BUILD_DESKTOP "Build the desktop application" ON)
option(TIO_GUI_BUILD_AGENT "Build the headless native serial agent" OFF)
if(TIO_GUI_BUILD_AGENT)
  include(cmake/SerialAgent.cmake)
endif()
if(NOT TIO_GUI_BUILD_DESKTOP)
  if(NOT TIO_GUI_BUILD_AGENT)
    message(FATAL_ERROR "Enable at least one of TIO_GUI_BUILD_DESKTOP or TIO_GUI_BUILD_AGENT")
  endif()
  return()
endif()

include(cmake/SettingsSources.cmake)
set(TIO_HIGHLIGHT_SOURCES src/highlighter.c src/highlight_rules.c)
set(TIO_PROFILE_SOURCES
  src/workspace_profile.c src/workspace_profile_json.c src/workspace_profile_serial.c
  src/workspace_profile_sequence.c src/workspace_profile_ui.c src/serial_options.c
)
set(TIO_LOG_SOURCES src/log_io.c src/log_rotation.c)
set(TIO_PLOTTER_SOURCES
  src/serial_plotter.c src/serial_plotter_core.c src/serial_plotter_draw.c src/serial_plotter_export.c
)
set(TIO_TRANSFER_SOURCES src/transfer.c src/xmodem.c src/xmodem_io.c)
set(TIO_SERIAL_WORKSPACE_SOURCES
  ${TIO_PLOTTER_SOURCES}
  src/sequence.c src/sequence_runner.c
  src/periodic.c src/serial_composer.c
  src/serial_frame.c src/crt_display.c src/crt_mouse.c src/crt_lines.c
  src/command_deck.c src/command_deck_io.c
)

set(TIO_GUI_SERIAL_DEFAULT OFF)
if(WIN32 OR APPLE)
  set(TIO_GUI_SERIAL_DEFAULT ON)
endif()
option(TIO_GUI_SERIAL_ONLY "Build the standalone native serial console" ${TIO_GUI_SERIAL_DEFAULT})
include(CTest)
if(BUILD_TESTING AND NOT WIN32)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME appimage-offset COMMAND ${Python3_EXECUTABLE} -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_appimage_extract.py")
  if(DEFINED ENV{MYGIT_TESTS_DIR} AND NOT "$ENV{MYGIT_TESTS_DIR}" STREQUAL "")
    set(package_fixture_args --scratch "$ENV{MYGIT_TESTS_DIR}/packaging-regressions")
  endif()
  add_test(NAME packaging-safety COMMAND ${Python3_EXECUTABLE} -B
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/packaging_security_test.py" ${package_fixture_args})
endif()
find_package(PkgConfig REQUIRED)
pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4>=4.12)
add_library(tio-adaptive-ui STATIC
  src/ui_adaptive_metrics.c
  src/ui_adaptive_bar.c
  src/ui_adaptive_controls.c
)
target_include_directories(tio-adaptive-ui PUBLIC src)
target_link_libraries(tio-adaptive-ui PUBLIC PkgConfig::GTK4)
target_compile_options(tio-adaptive-ui PRIVATE
  $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>)

include(cmake/AdaptiveComponents.cmake)
include(cmake/ReleaseUpdate.cmake)
if(TIO_GUI_SERIAL_ONLY)
  include(cmake/SerialOnly.cmake)
  include(cmake/SerialWorkspaceTests.cmake)
  include(cmake/Wave9Stress.cmake)
  return()
endif()

include(GNUInstallDirs)
find_package(Gettext REQUIRED)
include(cmake/UiTextAuditTest.cmake)
include(cmake/LogWriterTests.cmake)
pkg_check_modules(VTE REQUIRED IMPORTED_TARGET vte-2.91-gtk4>=0.74)
# VteRegex compile flags are PCRE2 compile flags; take them from the header
# rather than hard-coding the numeric values.
pkg_check_modules(PCRE2 REQUIRED IMPORTED_TARGET libpcre2-8)
include(cmake/ConsoleSearch.cmake)
pkg_check_modules(GIO_UNIX REQUIRED IMPORTED_TARGET gio-unix-2.0)

include(cmake/Catalogs.cmake)

set(TIO_GUI_DESKTOP_SOURCES
  src/desktop_composer.c src/desktop_display.c src/desktop_instrument.c src/desktop_instrument_lines.c src/desktop_capture_baud.c src/desktop_deck.c
  src/desktop_about.c
  src/desktop_actions.c
  src/desktop_appearance.c
  src/desktop_application.c
  src/desktop_backup.c
  src/desktop_common.c
  src/desktop_compare.c
  src/desktop_config.c
  src/desktop_connection.c
  src/desktop_devices.c
  src/desktop_lifecycle.c
  src/desktop_preferences.c
  src/desktop_profiles.c
  src/desktop_raw.c
  src/desktop_scroll.c
  src/desktop_search.c
  src/desktop_send.c
  src/desktop_sequence.c
  src/desktop_serial_tools.c
  src/desktop_tabs.c
  src/desktop_widgets.c
)

add_library(tio-gui-desktop STATIC
  src/release_ui.c
  ${TIO_LOG_SOURCES} src/log_rotation_controls.c
  ${TIO_PROFILE_SOURCES} src/highlight_editor.c
  src/console_search.c
  ${TIO_GUI_DESKTOP_SOURCES}
  ${TIO_SETTINGS_SOURCES}
  ${TIO_HIGHLIGHT_SOURCES}
  src/quick_presets.c
  ${TIO_SERIAL_WORKSPACE_SOURCES}
  src/connection_state.c
  src/log_model.c
  src/analyzer.c
  src/capture.c src/capture_retention.c
  ${TIO_TRANSFER_SOURCES}
  src/plugin.c
  src/plugin_ui.c
  src/modbus.c
  src/modbus_ui.c
)
add_dependencies(tio-gui-desktop native-catalog)
target_include_directories(tio-gui-desktop PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
target_link_libraries(tio-gui-desktop PUBLIC
  tio-release-checker
  tio-adaptive-ui
  m
  tio-ui-language
  PkgConfig::GIO_UNIX
  PkgConfig::GTK4
  PkgConfig::VTE
  PkgConfig::PCRE2
  PkgConfig::JSON_GLIB
)
target_compile_definitions(tio-gui-desktop PRIVATE TIO_APP_CATALOG PUBLIC
  TIO_GUI_VERSION="${PROJECT_VERSION}"
  TIO_GUI_LOCALE_DIR="${CMAKE_INSTALL_FULL_LOCALEDIR}"
  TIO_GUI_BUILD_LOCALE_DIR="${CMAKE_CURRENT_BINARY_DIR}/locale"
)
target_compile_options(tio-gui-desktop PRIVATE
  $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

add_executable(tio-gui src/main.c)
target_link_libraries(tio-gui PRIVATE tio-gui-desktop)
target_compile_options(tio-gui PRIVATE
  $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
)

if(BUILD_TESTING)
  add_executable(settings-store-test tests/settings_store_test.c ${TIO_SETTINGS_SOURCES})
  target_include_directories(settings-store-test PRIVATE src)
  target_link_libraries(settings-store-test PRIVATE PkgConfig::GTK4)
  target_compile_options(settings-store-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Wconversion>)
  add_test(NAME settings-store COMMAND settings-store-test)
  set_tests_properties(settings-store PROPERTIES TIMEOUT 60)
  add_executable(modbus-test tests/modbus_test.c src/modbus.c)
  target_include_directories(modbus-test PRIVATE src)
  target_link_libraries(modbus-test PRIVATE PkgConfig::GTK4)
  add_test(NAME modbus COMMAND modbus-test)
  add_executable(modbus-ui-test tests/modbus_ui_test.c src/modbus.c src/payload.c)
  target_include_directories(modbus-ui-test PRIVATE src)
  target_link_libraries(modbus-ui-test PRIVATE tio-adaptive-ui tio-ui-language PkgConfig::GTK4)
  add_executable(plugin-ui-test tests/plugin_ui_test.c src/plugin.c)
  target_include_directories(plugin-ui-test PRIVATE src)
  target_link_libraries(plugin-ui-test PRIVATE tio-adaptive-ui tio-ui-language PkgConfig::GTK4)
  add_executable(plugin-test tests/plugin_test.c src/plugin.c)
  target_include_directories(plugin-test PRIVATE src)
  target_link_libraries(plugin-test PRIVATE PkgConfig::GTK4)
  add_executable(transfer-test tests/transfer_test.c ${TIO_TRANSFER_SOURCES})
  target_include_directories(transfer-test PRIVATE src)
  target_link_libraries(transfer-test PRIVATE PkgConfig::GTK4)
  add_executable(capture-test tests/capture_test.c src/capture.c src/capture_retention.c)
  target_include_directories(capture-test PRIVATE src)
  target_link_libraries(capture-test PRIVATE PkgConfig::GIO_UNIX PkgConfig::GTK4 PkgConfig::JSON_GLIB)
  add_test(NAME capture COMMAND capture-test)
  add_executable(analyzer-test tests/analyzer_test.c ${TIO_PLOTTER_SOURCES} src/log_model.c src/capture.c src/capture_retention.c src/plugin.c src/plugin_ui.c)
  target_include_directories(analyzer-test PRIVATE src)
  target_link_libraries(analyzer-test PRIVATE tio-adaptive-ui tio-ui-language PkgConfig::GIO_UNIX PkgConfig::GTK4 PkgConfig::PCRE2 PkgConfig::JSON_GLIB m)
  add_executable(log-model-test tests/log_model_test.c src/log_model.c)
  target_include_directories(log-model-test PRIVATE src)
  target_link_libraries(log-model-test PRIVATE PkgConfig::GTK4 PkgConfig::PCRE2 PkgConfig::JSON_GLIB)
  add_test(NAME log-model COMMAND log-model-test)
  add_executable(connection-state-test tests/connection_state_test.c src/connection_state.c)
  target_include_directories(connection-state-test PRIVATE src)
  target_link_libraries(connection-state-test PRIVATE PkgConfig::GTK4)
  add_test(NAME connection-state COMMAND connection-state-test)
  add_library(serial-ioctl-shim SHARED tests/serial_ioctl_shim.c)
  add_executable(serial-options-test tests/serial_options_test.c src/serial_options.c ${TIO_SETTINGS_SOURCES})
  target_include_directories(serial-options-test PRIVATE src)
  target_link_libraries(serial-options-test PRIVATE PkgConfig::GTK4)
  add_test(NAME serial-options COMMAND serial-options-test)
  add_executable(sequence-test tests/sequence_test.c src/sequence.c src/sequence_runner.c src/payload.c)
  target_include_directories(sequence-test PRIVATE src)
  target_link_libraries(sequence-test PRIVATE tio-ui-language PkgConfig::GTK4 PkgConfig::PCRE2)
  add_test(NAME sequence COMMAND sequence-test)
  add_executable(quick-presets-test tests/quick_presets_test.c src/quick_presets.c ${TIO_SETTINGS_SOURCES})
  target_include_directories(quick-presets-test PRIVATE src)
  target_link_libraries(quick-presets-test PRIVATE PkgConfig::GTK4)
  add_test(NAME quick-presets COMMAND quick-presets-test)
  add_executable(payload-test tests/payload_test.c src/payload.c)
  target_include_directories(payload-test PRIVATE src)
  target_link_libraries(payload-test PRIVATE PkgConfig::GTK4)
  add_test(NAME payload COMMAND payload-test)
  add_executable(highlighter-test
    tests/highlighter_test.c
    ${TIO_HIGHLIGHT_SOURCES}
  )
  target_include_directories(highlighter-test PRIVATE src)
  target_link_libraries(highlighter-test PRIVATE PkgConfig::GTK4)
  target_compile_options(highlighter-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang>:-Wall -Wextra -Wpedantic -Wconversion>
  )
  add_test(NAME highlighter COMMAND highlighter-test)
endif()
if(BUILD_TESTING)
  # These tests exercise the private desktop API and share the compiled UI.
  add_executable(scroll-test tests/scroll_test.c)
  # Requires a display: run manually in a desktop session or under Xvfb.
  add_executable(keyboard-test tests/keyboard_test.c)
  add_executable(quick-editor-test tests/quick_editor_test.c)
  add_executable(session-restore-test tests/session_restore_test.c)
  foreach(TIO_GUI_UI_TEST scroll-test keyboard-test quick-editor-test session-restore-test)
    target_link_libraries(${TIO_GUI_UI_TEST} PRIVATE tio-gui-desktop)
  endforeach()
  add_test(NAME session-restore COMMAND session-restore-test)
  set_tests_properties(session-restore PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
endif()

install(TARGETS tio-gui RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
include(cmake/SerialWorkspaceTests.cmake)
install(FILES data/io.github.keithxc.tio_gui.desktop
        DESTINATION ${CMAKE_INSTALL_DATADIR}/applications)
install(FILES data/io.github.keithxc.tio_gui.metainfo.xml
        DESTINATION ${CMAKE_INSTALL_DATADIR}/metainfo)

foreach(TIO_GUI_ICON_SIZE 16 32 48 64 128 256 512)
  install(
    FILES
      data/icons/hicolor/${TIO_GUI_ICON_SIZE}x${TIO_GUI_ICON_SIZE}/apps/io.github.keithxc.tio_gui.png
    DESTINATION
      ${CMAKE_INSTALL_DATADIR}/icons/hicolor/${TIO_GUI_ICON_SIZE}x${TIO_GUI_ICON_SIZE}/apps
  )
endforeach()

include(cmake/Wave9Stress.cmake)
