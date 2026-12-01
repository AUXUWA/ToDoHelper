idf_component_register(
    SRCS "src/cloud_relay.c"
    INCLUDE_DIRS "include"
    REQUIRES
        sys_utils
        http_router
        cjson
        esp-tls
        mbedtls
        lwip
)
