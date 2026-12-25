# LVGL Application UI

<div align="center">

![Status](https://img.shields.io/badge/Status-Active-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-actual_test%20%2B%20virtual_test%20passed-success?style=for-the-badge)
![LVGL](https://img.shields.io/badge/LVGL-9.6-blue?style=for-the-badge)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![LVGL Docs](https://img.shields.io/badge/LVGL-Documentation-26A69A?style=for-the-badge)](https://docs.lvgl.io/9.6/)

</div>

This ESP-IDF component owns the SIBOS application screens and reusable LVGL widgets. It is registered as `ui` through the root CMake `EXTRA_COMPONENT_DIRS` list.

## Responsibilities

- Creates the application UI through `lvgl_master_create()`.
- Owns the Dashboard, Weather, Charging, Main Battery, Discharging, MCU Battery, File Lists, Web Users, Firmware, and Terminal screens.
- Provides common navigation, status bar, top panel, Wi-Fi configuration, and layout widgets.
- Provides UI theme, language, and 12/24-hour time-format preferences.
- Provides RTC editor and temperature-source configuration panels.
- Consumes shared device data and sends device-owned operations through the corresponding manager/monitor APIs.

## Source layout

```text
ui/
├── include/
│   ├── lvgl_master.h            # Public UI lifecycle / navigation API
│   ├── lvgl_ui_types.h          # Shared screen and status types
│   ├── screens/                 # Public screen entry points
│   └── widgets/
│       ├── top_panel/           # Top panel, Wi-Fi form, RTC and temperature controls
│       ├── shell/                # Status bar, pull tab and navigation sidebar
│       ├── shared/               # Theme, language, fonts, time and component helpers
│       ├── charts/               # Shared chart drawing helpers
│       └── weather/              # Weather artwork / glyph interface
└── src/
    ├── lvgl_master.c            # UI lifecycle and page composition
    ├── lvgl_mem_psram_allocator.c
    ├── screens/                 # Screen implementations (including terminal_screen)
    └── widgets/                 # Mirrors the public widget feature folders
```

## Screen modules

| Screen | Header |
|---|---|
| Dashboard | `screens/dashboard_screen.h` |
| Main Battery / MCU Battery | `screens/battery_screen.h` |
| Charging | `screens/charging_screen.h` |
| Discharging | `screens/discharging_screen.h` |
| File Manager | `screens/file_manager_screen.h` |
| Logged Users / Web Users | `screens/logged_users_screen.h` |
| Firmware | `screens/firmware_screen.h` |
| Weather | `screens/weather_screen.h` |
| Terminal | `screens/terminal_screen.h` |

`screens/ui_hello.h` / `src/screens/ui_hello.cpp` is retained as a standalone hello-world/demo screen; it is not one of the ten sidebar pages. The active sidebar order is Home, Weather, Charging, Main Battery, Discharging, MCU Battery, File Lists, Web Users, Firmware, Terminal.

## Shared widgets and preferences

- `widgets/shell/` owns `navigation_sidebar`, `pull_tab`, and `status_bar` — the persistent application shell.
- `widgets/top_panel/` owns the top-panel composition, Wi-Fi credentials form, RTC editor, and temperature-source settings.
- `widgets/shared/` owns `ui_components`, `ui_fonts`, `ui_language`, `ui_theme`, and `ui_time_format` APIs used across screens and widgets.
- `widgets/charts/` and `widgets/weather/` hold chart-specific helpers and weather artwork respectively.

### UI typography profiles

The shared `widgets/shared/ui_fonts.h` wrappers select the ordinary UI text family. `actual_first` and `virtual_first` enable `CONFIG_LVGL_UI_USE_BUILTIN_MONTSERRAT` and use LVGL's built-in Montserrat as the before-optimization typography baseline. `actual_last`, `virtual_last`, `actual_test`, and `virtual_test` leave that option disabled and use the generated Inter family with Regular, Medium, Semibold, and Bold variants. Montserrat provides a single regular face, so weight variants share that face in the first profiles; sizes 7 and 9 px map to the nearest available built-in sizes. This selection does not disable Material Symbols, terminal monospace, custom SVGs, or other graphical assets.
- `screens/terminal_screen.*` is only the LVGL terminal page; the command/log service is in [`components/terminal`](../../terminal/README.md).

## Battery and weather glyph test

Set `SIBOS_MACRO_LVGL_UI_ICON_GLYPH_TEST_MODE` to `1` in
`components/common/include/project_config.h` for the physical ESP32-S3, or
set `SIBOS_MACRO_QEMU_LVGL_UI_ICON_GLYPH_TEST_MODE` to `1` for QEMU. The
selected `SIBOS_CFG_LVGL_UI_ICON_GLYPH_TEST_MODE` cycles the sidebar battery
fill, MCU battery font symbols, sidebar Material weather glyphs, and
Weather-page Twemoji artwork once per second. Both switches default to `0`.
The timer callbacks run on LVGL's Core-1 timer loop.

## Core ownership

All LVGL object creation, mutation, timers, and event handling must run on the LVGL-owning Core 1 task. Do not call LVGL APIs from Core 0, Wi-Fi event callbacks, sensor driver callbacks, or ISRs.

Sensor and peripheral reads belong to the Core-0 device-monitor path. The UI should consume the published `device_data_snapshot_t` or submit an operation through the manager's thread-safe API rather than performing I²C/UART transactions in an LVGL callback.

## Dependencies

The component CMake file declares `lvgl`, `sensors`, `storage`, `wifi_manager`, `web_server`, `heap`, `esp_hw_support`, and `nvs_flash`.

## Validation notes

- [ ] Verify each screen in the physical display backend.
- [ ] Verify theme and language switching on every supported window.
- [ ] Verify display behavior with both actual and virtual presets.
- [ ] Verify UI callbacks never take ownership of Core-0 peripherals.
- [ ] Verify layouts at the configured display resolution.

## Related documentation

- [Display subsystem](../README.md)
- [Graphics/display port](../graphics/README.md)
- [Main task architecture](../../../main/README.md)
- [Graphics tests](../../../tests/rendering/README.md)
