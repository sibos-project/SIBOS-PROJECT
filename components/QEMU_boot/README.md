# QEMU LovyanGFX framebuffer adapter

This directory provides the QEMU-side LovyanGFX drawing instance used by the
standalone splash test.

- `include/qemu_lgfx.hpp` exposes the global `LGFX_Sprite qemu` instance.
- `src/qemu_lgfx.cpp` attaches that sprite to the framebuffer supplied by
  `esp_lcd_qemu_rgb` and presents completed frames through the QEMU panel.
- `CMakeLists.txt` activates the adapter only for the standalone virtual
  splash-test profile. In other profiles it registers no source or QEMU
  dependencies.

The sprite does not allocate or own the QEMU framebuffer. Its color depth is
selected to match the framebuffer's native format: ARGB8888 for the high-color
preset and non-byte-swapped RGB565 otherwise.

Because `qemu` is a real LovyanGFX `LGFX_Sprite`, it supports the library's
standard drawing API and font declarations. This adapter deliberately does
not initialize a physical panel, SPI bus, touch controller, or backlight.
