# Both front ends use the same command model, scheduler and instrument widgets.
if(NOT BUILD_TESTING OR WIN32)
  return()
endif()
add_executable(serial-log-rotation-test tests/w15_rotation_test.c
  ${TIO_LOG_SOURCES} src/capture_retention.c)
target_compile_definitions(serial-log-rotation-test PRIVATE TIO_LOG_WRITER_TEST)
target_include_directories(serial-log-rotation-test PRIVATE src)
target_link_libraries(serial-log-rotation-test PRIVATE PkgConfig::GTK4)
add_test(NAME serial-log-rotation COMMAND serial-log-rotation-test)
set_tests_properties(serial-log-rotation PROPERTIES TIMEOUT 60)

# Header-only parser vectors require neither GTK nor a display. Keep this shared
# by the native console (including macOS) and VTE desktop test configurations.
add_executable(analyzer-binary-test tests/analyzer_binary_test.c)
# SerialOnly adds directory-wide runtime libraries; vectors use only libc.
set_property(TARGET analyzer-binary-test PROPERTY LINK_LIBRARIES "")
add_test(NAME analyzer-binary COMMAND analyzer-binary-test)
set_tests_properties(analyzer-binary PROPERTIES TIMEOUT 10)
if(TIO_GUI_SERIAL_ONLY)
  set(workspace_test_library native-console)
  set(workspace_backend_tests composer_native)
  set(adaptive_fixture native)
else()
  set(workspace_test_library tio-gui-desktop)
  set(workspace_backend_tests instrument_desktop)
  set(adaptive_fixture desktop)
endif()
add_executable(serial-highlight-rules-test tests/w15_highlight_test.c)
target_link_libraries(serial-highlight-rules-test PRIVATE ${workspace_test_library})
add_test(NAME serial-highlight-rules COMMAND serial-highlight-rules-test)
add_executable(serial-workspace-profile-test tests/w15_profile_test.c)
target_link_libraries(serial-workspace-profile-test PRIVATE ${workspace_test_library})
add_test(NAME serial-workspace-profile COMMAND serial-workspace-profile-test)
if(TIO_GUI_SERIAL_ONLY)
  add_executable(serial-highlight-terminal-test tests/w15_highlight_native_test.c)
  target_link_libraries(serial-highlight-terminal-test PRIVATE native-console)
  add_test(NAME serial-highlight-terminal COMMAND serial-highlight-terminal-test)
endif()

add_executable(serial-plotter-test tests/serial_plotter_test.c src/serial_plotter_core.c)
target_include_directories(serial-plotter-test PRIVATE src)
target_link_libraries(serial-plotter-test PRIVATE PkgConfig::GTK4 m)
add_test(NAME serial-plotter COMMAND serial-plotter-test)

add_executable(xmodem-test tests/xmodem_test.c src/xmodem.c)
target_include_directories(xmodem-test PRIVATE src)
target_compile_options(xmodem-test PRIVATE -UNDEBUG)
add_test(NAME xmodem COMMAND xmodem-test)
set_tests_properties(xmodem PROPERTIES TIMEOUT 20)

add_executable(xmodem-wire-test tests/xmodem_wire_test.c src/native_bridge.c ${TIO_TRANSFER_SOURCES})
target_include_directories(xmodem-wire-test PRIVATE src)
target_link_libraries(xmodem-wire-test PRIVATE PkgConfig::GIO_UNIX)
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  target_link_libraries(xmodem-wire-test PRIVATE util)
endif()
add_test(NAME xmodem-wire COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/tests/build_environment.py $<TARGET_FILE:xmodem-wire-test>)
set_tests_properties(xmodem-wire PROPERTIES TIMEOUT 90)

if(NOT TIO_GUI_SERIAL_ONLY AND CMAKE_SYSTEM_NAME STREQUAL "Linux")
  add_executable(serial-log-rotation-vte-test tests/w15_rotation_vte_test.c)
  target_link_libraries(serial-log-rotation-vte-test PRIVATE tio-gui-desktop)
  add_test(NAME serial-log-rotation-vte COMMAND ${Python3_EXECUTABLE}
    ${CMAKE_CURRENT_SOURCE_DIR}/tests/build_environment.py $<TARGET_FILE:serial-log-rotation-vte-test>)
  set_tests_properties(serial-log-rotation-vte PROPERTIES TIMEOUT 120
    ENVIRONMENT "GTK_A11Y=none;GSK_RENDERER=cairo;GSETTINGS_BACKEND=memory")

  add_executable(desktop-capture-baud-test tests/desktop_capture_baud_test.c)
  target_link_libraries(desktop-capture-baud-test PRIVATE tio-gui-desktop)
  add_test(NAME desktop-capture-baud COMMAND desktop-capture-baud-test)
endif()

file(GLOB adaptive_catalogs CONFIGURE_DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/po/*.po")
set(adaptive_locales en)
foreach(catalog IN LISTS adaptive_catalogs)
  get_filename_component(locale "${catalog}" NAME_WE)
  list(APPEND adaptive_locales "${locale}")
endforeach()
list(REMOVE_DUPLICATES adaptive_locales)
add_executable(ui-adaptive-matrix-test tests/ui_adaptive_matrix_test.c
  tests/ui_adaptive_${adaptive_fixture}.c)
target_link_libraries(ui-adaptive-matrix-test PRIVATE ${workspace_test_library})
add_test(NAME ui-adaptive-matrix COMMAND ${Python3_EXECUTABLE}
  ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_adaptive_runner.py
  $<TARGET_FILE:ui-adaptive-matrix-test> ${adaptive_locales})
set_tests_properties(ui-adaptive-matrix PROPERTIES TIMEOUT 1800
  ENVIRONMENT "GSK_RENDERER=cairo;GTK_A11Y=none;GSETTINGS_BACKEND=memory")
foreach(component groups groups_gtk composer composer_ui sequence_runner
                  display_frames display_ui instrument_lines instrument_mouse ${workspace_backend_tests})
  string(REPLACE "_" "-" test_name "serial-${component}")
  add_executable(${test_name}-test tests/w6_${component}_test.c)
  target_link_libraries(${test_name}-test PRIVATE ${workspace_test_library})
  add_test(NAME ${test_name} COMMAND ${test_name}-test)
  set_tests_properties(${test_name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)
endforeach()
set_tests_properties(serial-display-ui PROPERTIES TIMEOUT 60)
set_tests_properties(serial-instrument-mouse PROPERTIES
  ENVIRONMENT "TIO_INSTRUMENT_TEST_WORK=${CMAKE_CURRENT_BINARY_DIR}")
if(TIO_GUI_SERIAL_ONLY)
  add_executable(serial-crt-workflow-test tests/serial_crt_workflow_test.c)
  target_link_libraries(serial-crt-workflow-test PRIVATE native-console)
  add_test(NAME serial-crt-workflow COMMAND serial-crt-workflow-test)
  set_tests_properties(serial-crt-workflow PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
endif()
