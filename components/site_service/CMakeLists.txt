idf_component_register(
    SRCS
        "src/site_service.c"
    INCLUDE_DIRS "include"
    REQUIRES
        sys_utils
        storage_manager
        http_router
        cjson
        esp_http_client
        esp-tls
        mbedtls
        esp_timer
    PRIV_REQUIRES
        espressif__esp_new_jpeg
        espressif__libpng
)
