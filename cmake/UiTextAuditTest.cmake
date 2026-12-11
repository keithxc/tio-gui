# Standalone test-only GTK audit, shared by native and VTE desktop builds.
if(BUILD_TESTING)
  add_executable(ui-text-audit-test tests/ui_text_audit_test.c)
  target_link_libraries(ui-text-audit-test PRIVATE PkgConfig::GTK4)
  target_compile_options(ui-text-audit-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>)
  add_test(NAME ui-text-audit COMMAND ui-text-audit-test)
  set_tests_properties(ui-text-audit PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30
    ENVIRONMENT "TIO_TEST_LAYOUT_DIR=${CMAKE_CURRENT_BINARY_DIR}/ui-text-audit")
endif()
