cmake_minimum_required(VERSION 3.22)

# Keep the developer test suites as independent ESP-IDF components. Their
# source lists and dependencies follow the selected Kconfig or macro source.
set(EXTRA_COMPONENT_DIRS
    # LVGL display components are grouped here for a single display subsystem.
    "${CMAKE_CURRENT_LIST_DIR}/components/display/graphics"
    "${CMAKE_CURRENT_LIST_DIR}/components/display/ui"
    "${CMAKE_CURRENT_LIST_DIR}/tests/rendering"
    "${CMAKE_CURRENT_LIST_DIR}/tests/terminal"
)

# The preset selects only the SIBOS application-configuration source.
# ESP-IDF, target, display backend, and physical/virtual choices remain Kconfig.
set(SIBOS_CONFIG_SOURCE "KCONFIG" CACHE STRING
    "SIBOS application configuration source: KCONFIG or MACROS")
set_property(CACHE SIBOS_CONFIG_SOURCE PROPERTY STRINGS KCONFIG MACROS)
string(TOUPPER "${SIBOS_CONFIG_SOURCE}" SIBOS_CONFIG_SOURCE_NORMALIZED)

if(SIBOS_CONFIG_SOURCE_NORMALIZED STREQUAL "KCONFIG")
    set(SIBOS_CONFIG_SOURCE_VALUE 0)
elseif(SIBOS_CONFIG_SOURCE_NORMALIZED STREQUAL "MACROS")
    set(SIBOS_CONFIG_SOURCE_VALUE 1)
else()
    message(FATAL_ERROR
        "Invalid SIBOS_CONFIG_SOURCE='${SIBOS_CONFIG_SOURCE}'. "
        "Use KCONFIG or MACROS.")
endif()

# Load project-owned config helpers before component CMakeLists are evaluated.
set(SIBOS_PROJECT_ROOT "${CMAKE_CURRENT_LIST_DIR}")
include("${SIBOS_PROJECT_ROOT}/components/common/cmake/project_config.cmake")

# ESP-IDF builds every discovered component by default. The standalone
# native splash test needs only main and its transitive dependencies, so
# trim the build graph before project.cmake processes the component list.
sibos_config_get(LGFX_SPLASH_BOOT_TEST_MODE SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)
if(SIBOS_CFG_LGFX_SPLASH_BOOT_TEST_MODE)
    # Keep standalone splash Kconfig state separate from the full app.
    # The normal virtual_test profile needs LWIP for Wi-Fi/HTTP services,
    # whereas the reduced splash-only graph intentionally disables it.
    set(SDKCONFIG "${CMAKE_BINARY_DIR}/sdkconfig.splash")
    list(APPEND SDKCONFIG_DEFAULTS
        "${SIBOS_PROJECT_ROOT}/sdkconfig_presets/sdkconfig.defaults.standalone_splash")
    set(KCONFIG_DEFCONFIG "${SDKCONFIG_DEFAULTS}")
    # Keep the standalone component search isolated from the full application.
    # In particular, do not discover LVGL_copy/UI/test components: their
    # optional dependency manifests reference Kconfig symbols that are not
    # loaded when LVGL is intentionally absent from this build.
    set(COMPONENTS main)
    set(COMPONENT_DIRS
        "$ENV{IDF_PATH}/components"
        "${SIBOS_PROJECT_ROOT}/main"
        "${SIBOS_PROJECT_ROOT}/components/display/graphics"
        "${SIBOS_PROJECT_ROOT}/managed_components"
    )
    # Both renderers use LovyanGFX: the physical preset uses its panel
    # implementation, while QEMU uses LGFX_Sprite as a framebuffer renderer.
    list(APPEND COMPONENT_DIRS
        "${SIBOS_PROJECT_ROOT}/components/common"
        "${SIBOS_PROJECT_ROOT}/components/LGFX_copy"
        "${SIBOS_PROJECT_ROOT}/components/QEMU_boot"
    )
    set(EXTRA_COMPONENT_DIRS
        "${SIBOS_PROJECT_ROOT}/components/display/graphics"
    )
    message(STATUS "[SIBOS] Standalone native splash mode: discovering main, graphics, common, LovyanGFX, ESP-IDF, and managed dependencies")
endif()

set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
    "${SIBOS_PROJECT_ROOT}/components/common/include/project_build_config.h")

include($ENV{IDF_PATH}/tools/cmake/project.cmake)

# Export the preset choice into ESP-IDF's script-mode requirements scan and
# compiler definitions. The header consumes this same value in C/C++.
idf_build_set_property(SIBOS_CONFIG_SOURCE "${SIBOS_CONFIG_SOURCE_NORMALIZED}")
idf_build_set_property(
    COMPILE_DEFINITIONS "SIBOS_CONFIG_SOURCE=${SIBOS_CONFIG_SOURCE_VALUE}" APPEND)

message(STATUS "[SIBOS] Preset application configuration source: ${SIBOS_CONFIG_SOURCE_NORMALIZED}")
project(lvgl_wifi)
