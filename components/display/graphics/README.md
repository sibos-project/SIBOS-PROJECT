# LVGL Graphics and Display Port

<div align="center">

![Status](https://img.shields.io/badge/Status-Active-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-actual_test%20%2B%20virtual_test%20passed-lightgrey?style=for-the-badge)
![LVGL](https://img.shields.io/badge/LVGL-9.6-blue?style=for-the-badge)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Documentation-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

This ESP-IDF component owns the LVGL display-port integration. It supports the physical LovyanGFX backend and the virtual QEMU RGB display backend.

## Backends

| Kconfig selection | Purpose |
|---|---|
| `CONFIG_DISPLAY_PORT_BACKEND_LGFX` | Physical ILI9341 display and XPT2046 touch through LovyanGFX |
| `CONFIG_DISPLAY_PORT_BACKEND_QEMU` | Virtual RGB panel for QEMU |
| `CONFIG_DISPLAY_PORT_BACKEND_NONE` | No active display backend |

## Splash typography

`CONFIG_DISPLAY_SPLASH_USE_ORIGINAL_FONTS` selects the original splash typography for the `*_first` baselines: `Font4` for the SIBOS title, `Font2` for the subtitle and status, and `Font0` for the firmware version. The `*_last` and `*_test` profiles retain the newer `FreeSansBold9pt7b` subtitle. The physical LovyanGFX renderer and both QEMU splash paths use the same selector so their splash typography stays aligned. In the full application, QEMU draws its boot splash in `src/qemu_disp_driver.cpp`; `src/qemu_splash_boot.cpp` is the separate standalone native splash-test path.

Backend and panel dimensions are selected under the **Display port** Kconfig menu. Physical signal assignments must come from `components/common/include/board_config.h`; do not add a second copy of the board pin map here.

## Responsibilities

- Initializes the LVGL display port and connects the selected hardware/software backend.
- Configures draw-buffer count, buffer lines, memory region, render mode, rotation, and touch support.
- Provides QEMU display and mouse-input support.
- Provides optional display performance profiling and color calibration.
- Integrates the ESP32-S3 LVGL software-rendering SIMD shim/assembly patch when the managed LVGL port is present and the target is ESP32-S3.
- Provides the LVGL/LovyanGFX configuration header and adapter implementation.
- Provides the shared SIBOS splash logo as a transparent 64×64 RGBA PNG source asset and a raw ARGB8888 pixel map pre-composited over the navy splash background. Anti-aliased edges are retained without an LVGL image-descriptor dependency.

## Standalone native splash test

The standalone splash test selects a renderer based on the display backend and excludes LVGL, the application UI, Wi-Fi, web server, sensors, storage, telemetry, and terminal services.

- Physical `actual_test`: set `SIBOS_MACRO_LGFX_SPLASH_BOOT_TEST_MODE` to `1`. This builds the native LovyanGFX panel and splash renderer.
- Virtual `virtual_test`: set `SIBOS_MACRO_QEMU_LGFX_SPLASH_BOOT_TEST_MODE` to `1`. This builds a QEMU RGB framebuffer renderer backed by LovyanGFX's `LGFX_Sprite`, without compiling LVGL or the application services.

Both options use the minimal `main.cpp` entry point. Leave the option for the inactive backend at `0`.

The virtual renderer attaches `LGFX_Sprite qemu` directly to the QEMU framebuffer. It can therefore use the same drawing calls and built-in fonts as the physical `LGFX lcd` renderer. The QEMU adapter selects native framebuffer color layouts (ARGB8888 or non-byte-swapped RGB565) and presents the completed frame through the QEMU panel driver. See `components/QEMU_boot/` for the small adapter.

## Source layout

```text
graphics/
├── assets/        # Original converted artwork (PNG)
├── include/       # Display port, buffer, profiler, and pixel-asset interfaces
├── src/           # Backend adapters, pixel data, and buffer initialization
├── Kconfig        # Display backend and rendering options
└── CMakeLists.txt
```

## Important configuration

- `DISPLAY_PORT_H_RES` and `DISPLAY_PORT_V_RES` define the display dimensions.
- `DISPLAY_PORT_COLOR_FORMAT` selects RGB565 or the high-color path.
- `DISPLAY_PORT_BUFFERING` selects legacy or optimized buffering. The legacy path remains one full-frame buffer with no DMA; it prefers non-DMA PSRAM and falls back to internal RAM. The optimized path uses the configured partial double/triple buffers and DMA-capable memory policy.
- The physical backend can enable per-channel RGB calibration.
- The Core-1 task currently supplies its runtime buffer count/line configuration to `display_port_init()`.

See `Kconfig` for the complete option list and defaults.

## Memory and task ownership

Display initialization and LVGL execution are performed by `core1_task` on Core 1. The optimized Core-1 path currently requests PSRAM and partial rendering. The `*_first` legacy baseline instead allocates one complete 320x240 frame in PSRAM (with internal-RAM fallback) and does not use DMA; this retains the older full-frame rendering behavior without reserving a large contiguous block of internal SRAM. Keep LVGL and display callbacks on the LVGL-owning task/core unless the port explicitly provides a thread-safe mechanism.

## Board-specific notes

The board pin map is maintained in `components/common/include/board_config.h`. The ILI9341 backlight is mapped to `BOARD_LCD_BL` (GPIO3) and is driven directly as an active-high output: HIGH enables the backlight and LOW disables it during display sleep. The DS18B20 data line is mapped separately to `BOARD_DALLAS_SENSE` (GPIO0).

## Validation

- [ ] Physical ILI9341 initialization and flush.
- [ ] XPT2046 touch coordinates and orientation.
- [ ] QEMU display startup and mouse input.
- [ ] RGB565/high-color paths.
- [ ] Legacy/optimized buffer modes.
- [ ] Core-1-only LVGL ownership.
- [ ] SIMD-enabled build for ESP32-S3.

## Related documentation

- [Display subsystem index](../README.md)
- [LVGL application UI](../ui/README.md)
- [Graphics tests](../../../tests/rendering/README.md)
- [Host-side QEMU tools](../../../tools/README.md)
