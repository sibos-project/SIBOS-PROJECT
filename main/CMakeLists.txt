include("${CMAKE_CURRENT_LIST_DIR}/../components/common/cmake/project_config.cmake")
sibos_config_get(LGFX_SPLASH_BOOT_TEST_MODE SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)

set(sources
    main.cpp
)

set(requires
    common
)

if(SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)
    # Standalone physical splash test: no Core 0/1 application tasks or
    # optional services are pulled into the build graph.
    list(APPEND requires
        graphics
        esp_app_format
        log
    )
else()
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
    INCLUDE_DIRS "include"
    REQUIRES ${requires}
)
