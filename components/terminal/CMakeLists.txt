include("${CMAKE_CURRENT_LIST_DIR}/../../components/common/cmake/project_config.cmake")

# Always-built command console and bounded application log capture.
set(sources
    "src/console/terminal_command.c"
    "src/console/terminal_command_devices.c"
    "src/console/terminal_command_network.c"
    "src/console/terminal_command_storage.c"
    "src/console/terminal_command_system.c"
    "src/console/terminal_command_ui.c"
    "src/console/terminal_log.c"
)

# Optional per-device diagnostics are not compiled into the normal console build.
set(test_sources)

sibos_config_get(TERMINAL_TESTS_ENABLE SIBOS_CFG_TERMINAL_TESTS_ENABLE)
sibos_config_get(TERMINAL_TESTS_INA226 SIBOS_CFG_TERMINAL_TESTS_INA226)
sibos_config_get(TERMINAL_TESTS_DS3231 SIBOS_CFG_TERMINAL_TESTS_DS3231)
sibos_config_get(TERMINAL_TESTS_DS18B20 SIBOS_CFG_TERMINAL_TESTS_DS18B20)
sibos_config_get(TERMINAL_TESTS_SD_CARD SIBOS_CFG_TERMINAL_TESTS_SD_CARD)
sibos_config_get(TERMINAL_TESTS_PZEM004T SIBOS_CFG_TERMINAL_TESTS_PZEM004T)
sibos_config_get(TERMINAL_TESTS_PZEM017 SIBOS_CFG_TERMINAL_TESTS_PZEM017)

if(SIBOS_CFG_TERMINAL_TESTS_ENABLE)
    list(APPEND test_sources
        "src/device_tests/terminal_tests.c"
        "src/device_tests/terminal_test_common.c"
    )
    if(SIBOS_CFG_TERMINAL_TESTS_INA226)
        list(APPEND test_sources "src/device_tests/ina226_test.c")
    endif()
    if(SIBOS_CFG_TERMINAL_TESTS_DS3231)
        list(APPEND test_sources "src/device_tests/ds3231_test.c")
    endif()
    if(SIBOS_CFG_TERMINAL_TESTS_DS18B20)
        list(APPEND test_sources "src/device_tests/ds18b20_test.c")
    endif()
    if(SIBOS_CFG_TERMINAL_TESTS_SD_CARD)
        list(APPEND test_sources "src/device_tests/sd_card_test.c")
    endif()
    if(SIBOS_CFG_TERMINAL_TESTS_PZEM004T)
        list(APPEND test_sources "src/device_tests/pzem004t_test.c")
    endif()
    if(SIBOS_CFG_TERMINAL_TESTS_PZEM017)
        list(APPEND test_sources "src/device_tests/pzem017_test.c")
    endif()
endif()

list(APPEND sources ${test_sources})

idf_component_register(
    SRCS ${sources}
    INCLUDE_DIRS "include"
    REQUIRES common sensors storage control sys_mon freertos esp_timer log esp_hw_support
    PRIV_REQUIRES ds18b20 onewire_bus esp_driver_rmt telemetry wifi_manager lwip ui fatfs
)
