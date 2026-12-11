# Shared component regression test: included before the native/desktop split.
if(BUILD_TESTING)
  add_executable(ui-adaptive-components-test tests/ui_adaptive_components_test.c)
  target_link_libraries(ui-adaptive-components-test PRIVATE tio-adaptive-ui)
  target_compile_options(ui-adaptive-components-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>)
  add_test(NAME ui-adaptive-components COMMAND ui-adaptive-components-test)
  # Use a process-local settings backend for live font/scale changes.
  set_tests_properties(ui-adaptive-components PROPERTIES
    SKIP_RETURN_CODE 77 TIMEOUT 60
    ENVIRONMENT "GTK_A11Y=none;GSETTINGS_BACKEND=memory;GSK_RENDERER=cairo")
endif()
