if(BUILD_TESTING)
  add_executable(console-search-test
    tests/console_search_test.c
    src/console_search.c
    ${TIO_HIGHLIGHT_SOURCES})
  target_compile_definitions(console-search-test PRIVATE TIO_SEARCH_TEST_CLOCK)
  target_include_directories(console-search-test PRIVATE src)
  target_link_libraries(console-search-test PRIVATE PkgConfig::GTK4 PkgConfig::PCRE2)
  target_compile_options(console-search-test PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic;-Wconversion>)
  add_test(NAME console-search COMMAND console-search-test)
  set_tests_properties(console-search PROPERTIES TIMEOUT 60)
endif()
