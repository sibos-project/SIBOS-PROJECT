include("${CMAKE_CURRENT_LIST_DIR}/../common/cmake/project_config.cmake")

sibos_config_get(DEVICES_ENABLE_SD_CARD SIBOS_CFG_DEVICES_ENABLE_SD_CARD)

set(storage_sources
    "src/storage_manager.c"
)

set(storage_private_requires
    fatfs
    esp_timer
    esp_driver_gpio
    esp_driver_spi
    esp_driver_sdspi
)

if(SIBOS_CFG_DEVICES_ENABLE_SD_CARD)
    list(APPEND storage_sources "src/sd_card.c")
    list(APPEND storage_sources "src/sd_shared_rgb_led.c")

    # Public include paths are supplied through component dependencies; do not
    # duplicate them via PRIV_INCLUDE_DIRS (IDF validates ownership strictly).
    list(APPEND storage_private_requires
        espressif__led_strip
        esp_driver_rmt
        esp_hal_rmt
    )
endif()

idf_component_register(
    SRCS ${storage_sources}
    INCLUDE_DIRS "include"
    REQUIRES
        common
        nvs_flash
        sdmmc
        littlefs
    PRIV_REQUIRES ${storage_private_requires}
)
