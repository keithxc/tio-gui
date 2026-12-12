find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(TIO_GUI_TRANSLATIONS zh_CN zh_TW ja de ko)
set(TIO_GUI_MO_FILES)
set(extra_catalogs)
foreach(TIO_GUI_LANGUAGE IN LISTS TIO_GUI_TRANSLATIONS)
  set(TIO_GUI_MO
      "${CMAKE_CURRENT_BINARY_DIR}/locale/${TIO_GUI_LANGUAGE}/LC_MESSAGES/tio-gui.mo")
  add_custom_command(
    OUTPUT "${TIO_GUI_MO}"
    COMMAND ${CMAKE_COMMAND} -E make_directory
            "${CMAKE_CURRENT_BINARY_DIR}/locale/${TIO_GUI_LANGUAGE}/LC_MESSAGES"
    COMMAND ${GETTEXT_MSGFMT_EXECUTABLE}
            --check --output-file=${TIO_GUI_MO}
            "${CMAKE_CURRENT_SOURCE_DIR}/po/${TIO_GUI_LANGUAGE}.po"
    DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/po/${TIO_GUI_LANGUAGE}.po"
    VERBATIM
  )
  list(APPEND TIO_GUI_MO_FILES "${TIO_GUI_MO}")
  if(NOT TIO_GUI_LANGUAGE STREQUAL "zh_CN")
    list(APPEND extra_catalogs --catalog "${TIO_GUI_LANGUAGE}=${TIO_GUI_MO}")
  endif()
  install(FILES "${TIO_GUI_MO}"
          DESTINATION "${CMAKE_INSTALL_LOCALEDIR}/${TIO_GUI_LANGUAGE}/LC_MESSAGES")
endforeach()
add_custom_target(translations ALL DEPENDS ${TIO_GUI_MO_FILES})

set(native_catalog "${CMAKE_CURRENT_BINARY_DIR}/native_catalog.h")
add_custom_command(OUTPUT "${native_catalog}"
  COMMAND ${Python3_EXECUTABLE} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/native-catalog.py"
    "${CMAKE_CURRENT_BINARY_DIR}/locale/zh_CN/LC_MESSAGES/tio-gui.mo" "${native_catalog}" ${extra_catalogs}
  DEPENDS ${TIO_GUI_MO_FILES} "${CMAKE_CURRENT_SOURCE_DIR}/scripts/native-catalog.py" VERBATIM)
add_custom_target(native-catalog DEPENDS "${native_catalog}")
if(NOT WIN32 AND (BUILD_TESTING OR NOT TIO_GUI_SERIAL_ONLY))
  add_library(tio-ui-language STATIC src/ui_language.c)
  add_dependencies(tio-ui-language native-catalog)
  target_include_directories(tio-ui-language PUBLIC src PRIVATE "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(tio-ui-language PUBLIC PkgConfig::GTK4)
endif()
if(BUILD_TESTING)
  add_test(NAME catalog-generator COMMAND ${Python3_EXECUTABLE} -B "${CMAKE_CURRENT_SOURCE_DIR}/tests/test_native_catalog.py")
  add_executable(native-i18n-test tests/test_native_i18n.c src/native_i18n.c)
  add_dependencies(native-i18n-test native-catalog)
  target_include_directories(native-i18n-test PRIVATE src "${CMAKE_CURRENT_BINARY_DIR}")
  target_link_libraries(native-i18n-test PRIVATE PkgConfig::GTK4)
  add_test(NAME native-i18n COMMAND native-i18n-test)
  if(NOT WIN32)
    add_executable(ui-language-test tests/ui_language_test.c)
    target_link_libraries(ui-language-test PRIVATE tio-ui-language)
    add_test(NAME ui-language COMMAND ui-language-test)
  endif()
endif()

# Some device states and menu choices come from data tables. Keep their
# manually identified msgids when refreshing statically extractable strings.
find_program(TIO_GUI_XGETTEXT xgettext)
if(TIO_GUI_XGETTEXT)
  file(GLOB TIO_CATALOG_SOURCES RELATIVE "${CMAKE_CURRENT_SOURCE_DIR}" CONFIGURE_DEPENDS src/*.c src/*.h)
  add_custom_target(update-pot
    COMMAND ${TIO_GUI_XGETTEXT} --join-existing --from-code=UTF-8 --language=C
      --keyword=_ --keyword=N_ --keyword=ngettext:1,2 --keyword=ui_ntranslate:1,2
      --keyword=tio_ui_message:3 --keyword=native_ptranslate:1c,2 --keyword=tr:2
      --package-name=tio-gui --package-version=${PROJECT_VERSION}
      "--copyright-holder=tio-gui contributors"
      --msgid-bugs-address=https://github.com/keithxc/tio-gui/issues --no-location
      -o "${CMAKE_CURRENT_SOURCE_DIR}/po/tio-gui.pot" ${TIO_CATALOG_SOURCES}
    WORKING_DIRECTORY "${CMAKE_CURRENT_SOURCE_DIR}"
    COMMENT "Refreshing the application translation template"
    VERBATIM)
endif()
