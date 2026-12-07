# Keep the example source list automatic: newly added UI C/C++ files and
# generated C assets are picked up on the next CMake reconfigure.
# ESP-IDF also includes this file in script mode to scan requirements, so
# CONFIGURE_DEPENDS cannot be used here.
file(GLOB_RECURSE FACTORY_UI_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/ui/*.c"
    "${CMAKE_CURRENT_LIST_DIR}/ui/*.cpp"
)
file(GLOB_RECURSE FACTORY_SERVICE_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/app/services/*.c"
    "${CMAKE_CURRENT_LIST_DIR}/app/services/*.cpp"
)

list(APPEND EXAMPLE_SRCS
    "${CMAKE_CURRENT_LIST_DIR}/main.cpp"
    ${FACTORY_UI_SRCS}
    ${FACTORY_SERVICE_SRCS}
)

list(APPEND EXAMPLE_INCLUDE_DIRS
    "${CMAKE_CURRENT_LIST_DIR}"
)

set(FACTORY_LVGL_COMPONENT "lvgl")
if("$ENV{IDF_COMPONENT_MANAGER}" STREQUAL "0")
    set(FACTORY_LVGL_COMPONENT "lvgl__lvgl")
endif()

list(APPEND EXAMPLE_PRIV_REQUIRES
    esp_lcd
    esp_timer
    esp_netif
    esp_http_client
    mbedtls
    json
    freertos
    fatfs
    esp_audio_codec
    esp_driver_jpeg
    esp_driver_ppa
    esp_mm
    ${FACTORY_LVGL_COMPONENT}
    lvgl_page_manager
    peripheral_drivers_lib
    t_panel_p4
)
