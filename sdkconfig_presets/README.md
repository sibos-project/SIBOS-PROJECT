# ESP-IDF Configuration Presets

<div align="center">

![Status](https://img.shields.io/badge/Status-Active-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-6%20profiles%20passed-success?style=for-the-badge)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)
![Presets](https://img.shields.io/badge/Presets-6-blue?style=for-the-badge)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Configuration%20Docs-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

This directory stores the tracked default configuration baselines used by the project's physical and virtual build variants. The generated root `sdkconfig` and `sdkconfig.defaults` files are local build/configuration state and are ignored by the repository.

## Preset index

| Preset file | Intended backend | SIBOS application config | Purpose |
|---|---|---|
| `sdkconfig.defaults.actual_first` | LovyanGFX / physical panel | Kconfig | Initial or baseline physical configuration |
| `sdkconfig.defaults.actual_last` | LovyanGFX / physical panel | Kconfig | Later/optimized physical configuration |
| `sdkconfig.defaults.actual_test` | LovyanGFX / physical panel | C macros | Physical test configuration |
| `sdkconfig.defaults.virtual_first` | QEMU | Kconfig | Initial or baseline virtual configuration |
| `sdkconfig.defaults.virtual_last` | QEMU | Kconfig | Later/optimized virtual configuration |
| `sdkconfig.defaults.virtual_test` | QEMU | C macros | Virtual test configuration |

All six presets target ESP32-S3 and use the shared 16 MiB OTA/LittleFS partition map. `actual_test` and `virtual_test` use the central C-macro table for SIBOS application-level settings; `actual_last` and `virtual_last` use Kconfig but intentionally mirror the corresponding test profile's application behavior. The first presets are the before-optimization baselines: they retain the complete current application and its icons/assets, use LVGL's built-in Montserrat for ordinary UI text, and use legacy single-buffer/full-frame rendering. The first presets enable the board’s octal PSRAM and use the shared PSRAM-backed LVGL object allocator so the complete current UI fits without consuming a large static internal-RAM pool. Their legacy display path also keeps one full-frame, non-DMA draw buffer in PSRAM (with an internal-RAM fallback); it does not become partial or double/triple buffered. The physical `actual_first` preset explicitly selects ILI9341 gamma Profile A (the original LovyanGFX baseline). The last and test presets use custom Inter typography and optimized buffering; the physical last/test profiles select Profile C. The font-family selector changes only the shared `UI_FONT_*` text wrappers: Material Symbols, terminal monospace, custom SVG artwork, and other interface assets remain enabled in every profile. ESP-IDF settings, the actual-versus-virtual display backend, and buffering choices remain in each preset's Kconfig defaults in every case. When a native splash-only macro is enabled, root CMake selects a separate generated sdkconfig and appends the standalone_splash defaults; this disables LWIP only for the reduced no-network splash build. The `*_first` presets also restore the original LovyanGFX splash-font set (Font4 title, Font2 subtitle/status, Font0 firmware version), while `*_last` and `*_test` keep the newer FreeSansBold subtitle. All virtual presets disable ESP-IDF flash-header auto-detection because the QEMU `merge-bin` image step requires an explicit flash size; they retain the explicit 16 MiB setting.

## Configuration ownership

- Keep reusable defaults in the tracked `sdkconfig.defaults.<preset>` files.
- Keep generated `sdkconfig` files local; do not overwrite one preset with another by copying stale generated state.
- For `actual_test` and `virtual_test`, edit SIBOS application settings in `components/common/include/project_config.h` and build-graph switches in `project_build_config.h`. Keep the paired `actual_last` and `virtual_last` Kconfig values behaviorally aligned with those macros; diagnostic-only modes should remain off in the release presets.
- Keep ESP-IDF, target, display backend, and buffering options in the preset's Kconfig defaults for all presets.
- When adding or renaming a preset, update this index and the build workflow that selects it.

## Before building

1. Confirm the ESP-IDF version and target board.
2. Select the intended preset explicitly.
3. Review component-specific Kconfig options, especially Wi-Fi, display, and external devices.
4. Keep the build directory associated with the matching preset.
5. Record the actual build result before changing a Build badge. All six profiles (`actual_first`, `actual_last`, `actual_test`, `virtual_first`, `virtual_last`, and `virtual_test`) built successfully in the current verification pass. This confirms compilation for both the initial and optimized/test configurations; it does not replace physical runtime validation.

## Related documentation

- [Main application](../main/README.md)
- [Display configuration](../components/display/graphics/README.md)
- [Wi-Fi configuration](../components/wifi_manager/README.md)
- [Sensor configuration](../components/sensors/README.md)
