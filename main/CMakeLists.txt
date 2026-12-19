include("${CMAKE_CURRENT_LIST_DIR}/../components/common/cmake/project_config.cmake")
sibos_config_get(LGFX_SPLASH_BOOT_TEST_MODE SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)

set(sources
    main.cpp
)

set(requires)
set(include_dirs "include")

if(SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)
    # Standalone native splash test: the graphics component selects the
    # LovyanGFX or QEMU-only renderer; no application services are included.
    # Only configuration headers are shared; the common runtime is not needed.
    list(APPEND include_dirs
        "${CMAKE_CURRENT_LIST_DIR}/../components/common/include"
    )
    list(APPEND requires
        graphics
        esp_app_format
        esp_common
        log
    )
    # Keep LWIP's Kconfig visible to ESP-IDF, then disable its implementation
    # through the standalone-splash sdkconfig defaults. This also prevents
    # MbedTLS from compiling its BSD-socket adapter in either splash backend.
    list(APPEND requires lwip)
else()
    list(APPEND requires
        common
    )
    list(APPEND sources
        core0_task.c
        core1_task.cpp
    )

    list(APPEND requires
        control
        sensors
        storage
        telemetry
        wifi_manager
        web_server
        rendering
        terminal
        ui
        graphics
        app_update
        esp_timer
    )
endif()

list(TRANSFORM sources PREPEND "src/")

idf_component_register(
    SRCS ${sources}
    INCLUDE_DIRS ${include_dirs}
    REQUIRES ${requires}
)
