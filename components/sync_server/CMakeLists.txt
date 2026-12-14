idf_component_register(
    SRCS "src/sync_server.c"
    INCLUDE_DIRS "include"
    REQUIRES
        sys_utils
        http_router
        bsp
        ui_core
        idle_face
        cjson
        wifi_manager
        storage_manager
        esp_app_format
        esp_timer
        esp_hw_support
        esp_system
        heap
    PRIV_REQUIRES mdns
)

idf_build_get_property(python PYTHON)
set(SYNC_WEB_SRC "${CMAKE_CURRENT_SOURCE_DIR}/web/index.html")
set(SYNC_WEB_GZ "${CMAKE_CURRENT_BINARY_DIR}/index.html.gz")

add_custom_command(
    OUTPUT "${SYNC_WEB_GZ}"
    COMMAND "${python}" "${CMAKE_CURRENT_SOURCE_DIR}/web/compress.py" "${SYNC_WEB_SRC}" "${SYNC_WEB_GZ}"
    DEPENDS "${SYNC_WEB_SRC}" "${CMAKE_CURRENT_SOURCE_DIR}/web/compress.py"
    COMMENT "Gzipping embedded web console (index.html -> index.html.gz)"
    VERBATIM
)
add_custom_target(sync_server_web_gz DEPENDS "${SYNC_WEB_GZ}")
add_dependencies(${COMPONENT_LIB} sync_server_web_gz)
target_add_binary_data(${COMPONENT_LIB} "${SYNC_WEB_GZ}" BINARY)
