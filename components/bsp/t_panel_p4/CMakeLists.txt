set(BSP_SRCS
    src/audio.cpp
    src/board.cpp
    src/camera.cpp
    src/display.cpp
    src/music.cpp
    src/music_file.cpp
    src/music_pcm.cpp
    src/music_memory.cpp
    src/music_profile.cpp
    src/power.cpp
    src/recording.cpp
    src/sd_card.cpp
    src/usb_msc_io.cpp
    src/touch.cpp
)

set(BSP_REQUIRES
    esp_driver_gpio
    esp_driver_i2c
    esp_driver_i2s
    esp_driver_cam
    esp_driver_isp
    esp_driver_ledc
    esp_driver_jpeg
    esp_driver_sdmmc
    esp_hw_support
    esp_lcd
    esp_mm
    esp_timer
    fatfs
    freertos
    heap
    peripheral_drivers_lib
    sdmmc
    vfs
)

# ESP-IDF discovers dependencies in a separate CMake process.
set(T_PANEL_P4_HARDWARE_VERSION "$ENV{T_PANEL_P4_BSP_PROFILE}")
include("${CMAKE_CURRENT_LIST_DIR}/profiles/profiles.cmake")
if("lora" IN_LIST T_PANEL_P4_FEATURES)
    list(APPEND BSP_SRCS src/lora.cpp src/radiolib_esp_idf_hal.cpp)
    list(APPEND BSP_REQUIRES esp_driver_spi)
endif()
if("esp32c5" IN_LIST T_PANEL_P4_FEATURES)
    list(APPEND BSP_SRCS src/slave_c5.cpp)
    list(APPEND BSP_REQUIRES
        bt
        esp_event
        esp_hosted
        esp_netif
        esp_wifi
        esp_wifi_remote
        nvs_flash
    )
endif()
if("qmi8658c" IN_LIST T_PANEL_P4_FEATURES OR "qmc6309" IN_LIST T_PANEL_P4_FEATURES)
    list(APPEND BSP_SRCS src/sensor.cpp)
endif()
if("drv2605" IN_LIST T_PANEL_P4_FEATURES)
    list(APPEND BSP_SRCS src/motor.cpp)
endif()

if(CONFIG_T_PANEL_P4_MUSIC_MP3_IRAM)
    set(music_fragments "music_mp3.lf")
endif()

idf_component_register(
    SRCS ${BSP_SRCS}
    LDFRAGMENTS ${music_fragments}
    INCLUDE_DIRS include
    PRIV_INCLUDE_DIRS private_include
    REQUIRES ${BSP_REQUIRES}
)

target_compile_features(${COMPONENT_LIB} PUBLIC cxx_std_17)

if(CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM OR CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_audio_simple_dec_process")
endif()
if(CONFIG_T_PANEL_P4_MUSIC_MP3_INTERNAL_RAM)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=media_lib_module_calloc")
endif()
if(CONFIG_T_PANEL_P4_MUSIC_DIAGNOSTICS)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_gmf_io_acquire_read")
endif()
if(CONFIG_ESP_AUDIO_SIMPLE_PLAYER_FILE_EN)
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=esp_gmf_io_file_init")
endif()

# Keep the allocation fix and alignment workaround in the BSP, without editing
# downloaded TinyUSB or ESP-IDF sources. Only the active MSC card is staged.
if(CONFIG_TINYUSB_MSC_ENABLED)
    include("${CMAKE_CURRENT_LIST_DIR}/cmake/tinyusb_msc_storage.cmake")
    target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=sdmmc_write_sectors")
    if(CONFIG_T_PANEL_P4_USB_MSC_DIAGNOSTICS)
        target_link_libraries(${COMPONENT_LIB} INTERFACE "-Wl,--wrap=sdmmc_read_sectors")
    endif()
endif()
