idf_component_register(
    SRCS
        "src/ai_service.c"
        "src/ai_service_http.c"
        "src/ai_tools.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES
        sys_utils
        storage_manager
        http_router
        bsp
        ui_core
        todo_manager
        focus_service
        schedule_service
        weather_service
        word_service
        idle_face
        cjson
        esp_http_client
        esp-tls
        mbedtls
        esp_timer
)
