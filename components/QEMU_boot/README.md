# QEMU LovyanGFX framebuffer adapter

This directory provides the shared QEMU-side LovyanGFX drawing instance used by
the standalone splash test and the regular QEMU display driver.

- `include/qemu_lgfx.hpp` exposes the global `LGFX_Sprite qemu` instance.
- `src/qemu_lgfx.cpp` attaches that sprite to the framebuffer supplied by
  `esp_lcd_qemu_rgb` and presents completed frames through the QEMU panel.
- `CMakeLists.txt` activates the adapter for QEMU display builds. Physical
  display builds retain a disabled stub and do not include the QEMU
  framebuffer implementation or its dependencies.

The sprite does not allocate or own the QEMU framebuffer. Its color depth is
selected to match the framebuffer's native format: ARGB8888 for the high-color
preset and non-byte-swapped RGB565 otherwise.

Because `qemu` is a real LovyanGFX `LGFX_Sprite`, it supports the library's
standard drawing API and font declarations. This adapter deliberately does
not initialize a physical panel, SPI bus, touch controller, or backlight.
