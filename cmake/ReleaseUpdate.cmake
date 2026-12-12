# Both desktop implementations use the same release parser and cache.
pkg_check_modules(JSON_GLIB REQUIRED IMPORTED_TARGET json-glib-1.0>=1.6)
add_library(tio-release-update STATIC src/release_update.c
  src/release_update_metadata.c src/release_update_cache.c)
target_include_directories(tio-release-update PUBLIC src)
target_link_libraries(tio-release-update PUBLIC PkgConfig::JSON_GLIB)

add_library(tio-release-checker STATIC src/release_checker.c src/release_http.c)
target_link_libraries(tio-release-checker PUBLIC tio-release-update)
target_compile_definitions(tio-release-checker PRIVATE TIO_GUI_VERSION="${PROJECT_VERSION}")
if(WIN32)
  target_sources(tio-release-checker PRIVATE src/release_http_winhttp.c)
  target_link_libraries(tio-release-checker PRIVATE winhttp)
elseif(APPLE)
  # Select the SDK stub explicitly, even when the build shell has its own curl.
  set(update_sdk "${CMAKE_OSX_SYSROOT}")
  if(NOT IS_DIRECTORY "${update_sdk}")
    execute_process(COMMAND xcrun --sdk macosx --show-sdk-path
      OUTPUT_VARIABLE update_sdk OUTPUT_STRIP_TRAILING_WHITESPACE COMMAND_ERROR_IS_FATAL ANY)
  endif()
  target_sources(tio-release-checker PRIVATE src/release_http_curl.c)
  target_link_libraries(tio-release-checker PRIVATE "${update_sdk}/usr/lib/libcurl.tbd")
else()
  pkg_check_modules(SOUP REQUIRED IMPORTED_TARGET libsoup-3.0>=3.0)
  target_sources(tio-release-checker PRIVATE src/release_http_soup.c)
  target_link_libraries(tio-release-checker PRIVATE PkgConfig::SOUP)
endif()
foreach(target tio-release-update tio-release-checker)
  target_compile_options(${target} PRIVATE
    $<$<C_COMPILER_ID:GNU,Clang,AppleClang>:-Wall;-Wextra;-Wpedantic>)
endforeach()

if(BUILD_TESTING)
  add_executable(release-update-test tests/release_update_test.c)
  target_link_libraries(release-update-test PRIVATE tio-release-update)
  add_test(NAME release-update COMMAND release-update-test)
  add_executable(release-loopback-test tests/release_loopback_test.c)
  target_link_libraries(release-loopback-test PRIVATE tio-release-checker)
  find_package(Python3 REQUIRED COMPONENTS Interpreter)
  add_test(NAME release-loopback COMMAND ${Python3_EXECUTABLE}
    "${CMAKE_CURRENT_SOURCE_DIR}/tests/release_loopback_fixture.py" $<TARGET_FILE:release-loopback-test>
    --scratch "${CMAKE_CURRENT_BINARY_DIR}/Testing/release-loopback")
  set_tests_properties(release-loopback PROPERTIES TIMEOUT 60)
endif()
