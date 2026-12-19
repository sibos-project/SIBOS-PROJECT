include("${CMAKE_CURRENT_LIST_DIR}/../common/cmake/project_config.cmake")
sibos_config_get(LGFX_SPLASH_BOOT_TEST_MODE SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)

if(CONFIG_DISPLAY_PORT_BACKEND_QEMU)
    # Shared by the standalone splash and the regular QEMU display-only path.
    # Its public header exposes LGFX_Sprite and the ESP-LCD panel handle.
    idf_component_register(
        SRCS
            "src/qemu_lgfx.cpp"
        INCLUDE_DIRS
            "include"
        REQUIRES
            common
            esp_common
            esp_lcd
            LGFX_copy
        PRIV_REQUIRES
            esp_lcd_qemu_rgb
            log
    )
else()
    # Physical display builds keep the small disabled adapter stub and do not
    # pull the QEMU framebuffer implementation or its dependencies.
    idf_component_register(
        SRCS "src/qemu_lgfx_disabled.c"
        INCLUDE_DIRS "include"
    )
endif()
