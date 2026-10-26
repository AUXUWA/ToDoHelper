# The `assets` partition is produced here rather than in main/, so that the
# generated mmap header exists before this component is compiled.
set(TODOHELPER_ASSETS_DIR "${CMAKE_CURRENT_LIST_DIR}/../../assets/ui")
# The CJK TTF lives with ui_core (it is the checked-in master copy); it is
# staged into the partition instead of being duplicated in the repository.
set(TODOHELPER_ASSETS_FONT "${CMAKE_CURRENT_LIST_DIR}/../ui_core/fonts/ui_cjk.ttf")
# Build-time staging directory: the packer only scans ONE flat directory, so the
# PNG icons and the TTF are collected here at configure time.
set(TODOHELPER_ASSETS_STAGE "${CMAKE_CURRENT_BINARY_DIR}/asset_stage")

idf_component_register(
    SRCS "src/ui_assets.c"
    INCLUDE_DIRS "include"
    PRIV_INCLUDE_DIRS "src"
    REQUIRES sys_utils lvgl esp_lvgl_adapter esp_mmap_assets
)

if(NOT EXISTS "${TODOHELPER_ASSETS_DIR}")
    message(FATAL_ERROR "UI assets directory not found: ${TODOHELPER_ASSETS_DIR}")
endif()

# Rebuild the staging area from scratch every configure run, so a deleted icon
# does not linger in the image.
file(REMOVE_RECURSE "${TODOHELPER_ASSETS_STAGE}")
file(MAKE_DIRECTORY "${TODOHELPER_ASSETS_STAGE}")
file(GLOB TODOHELPER_ASSET_PNGS "${TODOHELPER_ASSETS_DIR}/*.png")
if(TODOHELPER_ASSET_PNGS)
    file(COPY ${TODOHELPER_ASSET_PNGS} DESTINATION "${TODOHELPER_ASSETS_STAGE}")
endif()
if(EXISTS "${TODOHELPER_ASSETS_FONT}")
    # 1.25 MB of TTF: this is what lets ui_fonts serve FreeType from memory
    # mapped flash instead of reading the card on every boot (~430 ms).
    configure_file("${TODOHELPER_ASSETS_FONT}" "${TODOHELPER_ASSETS_STAGE}/ui_cjk.ttf" COPYONLY)
else()
    message(WARNING "CJK font not found at ${TODOHELPER_ASSETS_FONT}; "
                    "the font will only be loadable from storage")
endif()

# MMAP_FILE_SUPPORT_FORMAT must list every extension that should end up in the
# image; the packer only scans the top level of the directory.
spiffs_create_partition_assets(assets "${TODOHELPER_ASSETS_STAGE}" FLASH_IN_PROJECT
    MMAP_FILE_SUPPORT_FORMAT ".png,.ttf"
    IMPORT_INC_PATH "${CMAKE_CURRENT_LIST_DIR}/src"
)

add_dependencies(${COMPONENT_LIB} assets_assets_bin)
