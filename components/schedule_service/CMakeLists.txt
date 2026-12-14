idf_component_register(
    SRCS
        "src/schedule_service.c"
    INCLUDE_DIRS "include"
    REQUIRES
        sys_utils
        storage_manager
        http_router
        cjson
)
