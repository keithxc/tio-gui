# All settings implementation modules, shared by application and test callers.
set(TIO_SETTINGS_SOURCES
    "${CMAKE_CURRENT_LIST_DIR}/../src/payload.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/quick_groups.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/quick_groups_json.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/settings.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/settings_session.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/settings_keyfile.c"
    "${CMAKE_CURRENT_LIST_DIR}/../src/settings_store.c"
)
