# Shared production logic only: no display, serial device or application startup.
# Agent-only exits before this include; Windows retains its existing dependency set.
if(NOT BUILD_TESTING OR WIN32)
  return()
endif()
function(wave9_test name)
  add_executable(wave9-${name}-test tests/wave9_${name}_test.c ${ARGN})
  target_include_directories(wave9-${name}-test PRIVATE src)
  target_link_libraries(wave9-${name}-test PRIVATE PkgConfig::GTK4 PkgConfig::PCRE2 tio-ui-language)
  target_compile_options(wave9-${name}-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>)
  add_test(NAME wave9-${name} COMMAND wave9-${name}-test)
  set_tests_properties(wave9-${name} PROPERTIES TIMEOUT 120 LABELS "wave9;stress"
    ENVIRONMENT "GSETTINGS_BACKEND=memory;GTK_A11Y=none;TIO_WAVE9_WORK=${CMAKE_CURRENT_BINARY_DIR}/wave9-data")
endfunction()
wave9_test(parser src/payload.c src/serial_format.c)
# Runner source is included by the test to substitute clock/source plumbing only.
wave9_test(expect src/sequence.c src/payload.c)
wave9_test(persistence ${TIO_SETTINGS_SOURCES} src/quick_presets.c)
wave9_test(benchmark ${TIO_HIGHLIGHT_SOURCES} src/console_search.c)
set_tests_properties(wave9-benchmark PROPERTIES LABELS "wave9;stress;benchmark" RUN_SERIAL TRUE)
