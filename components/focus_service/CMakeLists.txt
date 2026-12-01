idf_component_register(
    SRCS "src/focus_service.c"
    INCLUDE_DIRS "include"
    REQUIRES
        sys_utils
        http_router
        bsp
        cjson
        esp_timer
)
