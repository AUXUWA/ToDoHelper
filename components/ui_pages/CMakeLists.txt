idf_component_register(
    SRCS
        "src/ui_pages.c"
        "src/page_common.c"
        "src/page_splash.c"
        "src/page_home.c"
        "src/page_wifi.c"
        "src/page_todo.c"
        "src/page_weather.c"
        "src/page_calendar.c"
        "src/page_word.c"
        "src/page_settings.c"
        "src/page_ai_chat.c"
        "src/page_focus.c"
        "src/page_site.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES
        ui_core
        ui_assets
        sys_utils
        storage_manager
        wifi_manager
        todo_manager
        focus_service
        calendar_service
        schedule_service
        weather_service
        word_service
        site_service
        sync_server
        cloud_relay
        idle_face
        ai_service
        # voice_service: the AI page's microphone / speak buttons.
        voice_service
        lvgl
)
