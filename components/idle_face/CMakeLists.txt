idf_component_register(
    SRCS "src/idle_face.c"
         "src/idle_face_touch.c"
         "src/idle_face_ambient.c"
         "src/idle_face_voice.c"
    INCLUDE_DIRS "include"
    REQUIRES sys_utils bsp ui_core lvgl focus_service weather_service todo_manager
)
