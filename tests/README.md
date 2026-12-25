# Project test suites

<div align="center">

![Status](https://img.shields.io/badge/Status-Optional%20test%20suites-blue?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-profiles%20built%3B%20graphics%20tests%20not%20run-lightgrey?style=for-the-badge)
![ESP--IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue?style=for-the-badge&logo=espressif)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Documentation-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

The default `actual_test` and `virtual_test` firmware profiles build successfully. The graphics-test source modules are included in both builds, but `GRAPHICS_TESTS_AUTO_START` is disabled, so the graphics launcher was not run during the board smoke test. The standalone per-device terminal test suite remains disabled (`TERMINAL_TESTS_ENABLE=0`); its hardware test checklist is still pending.

The optional graphics test suite is registered as a standalone ESP-IDF component. The USB Serial/JTAG and web terminal runtime, log capture, and optional per-device diagnostics belong to [`components/terminal`](../components/terminal/README.md); its device-test modules are selected independently in Kconfig.

Focused guide: [graphics tests](rendering/README.md).

## Graphics tests

Open the physical or virtual preset's configuration:

```bash
idf.py --preset actual_first menuconfig
# or
idf.py --preset virtual_first menuconfig
```

Under **Graphics test suite**:

- Enable **Build LVGL graphics tests**.
- Select the color-bar, light-grayscale, dark-grayscale, or cursor test modules.
- Enable **Open the graphics test menu on Core 1 at startup** to replace the
  normal application UI with the test launcher.

The launcher is started by `core1_task` after `display_port_init()`. Each test
receives that live `lv_display_t *` and queries its horizontal and vertical
resolution. There are no panel-size constants inside the test screens.

Panel dimensions are configured once under **Display port**:

- `CONFIG_DISPLAY_PORT_H_RES`
- `CONFIG_DISPLAY_PORT_V_RES`

The same values are passed to the display backend by `core1_task`, and the
graphics tests automatically follow the resulting LVGL display dimensions.

The launcher can also be started manually from Core 1 after the display has
been created:

```c
rendering_start(display);
```

Individual screen entry points are available in their own headers:

```c
color_test_start(display);
grayscale_test_start(display);
dark_grayscale_test_start(display);
cursor_test_start(display);
```

All LVGL calls must remain on the LVGL-owning Core 1 task. Do not call these
screen functions from Core 0 or from an ISR. The Back button returns to the
launcher; test-owned LVGL timers are deleted with their screens.

## Terminal device diagnostics

The USB/web command console and optional per-device test component live in
[`components/terminal`](../components/terminal/README.md). Enable **Build
standalone terminal device tests** under **Terminal console and device
diagnostics**. Each device has a separate source and public header:

| Device | Header | Source |
|---|---|---|
| INA226 | `device_tests/ina226_test.h` | `device_tests/ina226_test.c` |
| DS3231 | `device_tests/ds3231_test.h` | `device_tests/ds3231_test.c` |
| DS18B20 | `device_tests/ds18b20_test.h` | `device_tests/ds18b20_test.c` |
| SPI3 SD card | `device_tests/sd_card_test.h` | `device_tests/sd_card_test.c` |
| PZEM-004T | `device_tests/pzem004t_test.h` | `device_tests/pzem004t_test.c` |
| PZEM-017 | `device_tests/pzem017_test.h` | `device_tests/pzem017_test.c` |

Each device exposes the same four-function interface, with its own device
prefix:

```c
ina226_test_start();       // initialize / check connectivity
ina226_test_poll();        // read, log and publish measurements
ina226_test_stop();        // deinitialize
ina226_test_is_started(); // query test state
```

Replace `ina226` with `ds3231`, `ds18b20`, `sd_card`, `pzem004t` or
`pzem017` for the other devices. Include only the device header you need. You can therefore
test one device at a time, or call several device start functions from the
same task or from tasks pinned to different cores.

All terminal driver operations pass through one shared FreeRTOS mutex. Calls
from Core 0 and Core 1 are consequently safe to issue concurrently, but
initialization, reads and deinitialization are serialized while the mutex is
held. These functions must be called from task context, not from an ISR.
Avoid calling the regular `device_monitor` at the same time: it owns the same
physical driver instances.

The aggregate API in `components/terminal/include/device_tests/terminal_tests.h` is convenient when testing all
selected devices:

```c
terminal_tests_start_enabled();
terminal_tests_poll_enabled();
terminal_tests_stop_enabled();
```

The aggregate startup attempts every selected device even when one fails.
Each later aggregate poll retries initialization for devices that are still
unavailable; one disconnected sensor does not block the remaining tests.
Select devices individually with `TERMINAL_TESTS_INA226`,
`TERMINAL_TESTS_DS3231`, `TERMINAL_TESTS_DS18B20`,
`TERMINAL_TESTS_SD_CARD`, `TERMINAL_TESTS_PZEM004T` and
`TERMINAL_TESTS_PZEM017`.

Enable **Run selected terminal tests on Core 0 at startup** to make
`core0_task` start and poll the selected tests automatically. Enabling the
terminal test suite disables `DEVICES_MONITOR_ENABLE` so the monitor and
standalone tests cannot initialize the same peripheral simultaneously.

### Output and cross-core data

Each test writes connectivity, error and measurement information through
ESP-IDF logging (`ESP_LOGI/ESP_LOGW/ESP_LOGE`). INA226, DS3231, PZEM-004T
and PZEM-017 results are also published into the existing
`device_data_snapshot_t`. The SD-card test performs a non-formatting mount
and a small file write/read round-trip at
`/sdcard/.terminal_device_test.txt`; it reports that result in the log.

The application initializes `device_data` in Core 0 before starting its
automatic tests. To read the latest snapshot from either core, use
`device_data_get_snapshot(&snapshot, 0)`. The queue API
`device_data_receive()` is single-consumer; do not have both cores drain
that same queue. The graphics/UI task already consumes it on Core 1.

## Build selection

The root CMake file registers both test components, but their test-specific
sources are included only when their Kconfig options are enabled. The standard
QEMU presets leave the physical device drivers disabled; graphics tests can
still be enabled for the QEMU display backend.


### USB Serial/JTAG command console

When devices are enabled and USB Serial/JTAG is selected as the **primary
console**, the plain-text command console starts automatically on Core 0. It
opens the bidirectional USB Serial/JTAG VFS directly, so its responses are
not formatted or colorized like `ESP_LOGx()` messages.

The secondary USB Serial/JTAG console is output-only: it mirrors firmware
output but cannot receive commands. The `actual_first` preset selects USB
Serial/JTAG as the primary console for this reason. Use the USB Serial/JTAG
port (not a separate UART bridge port) in the ESP-IDF monitor or another
serial terminal.

Commands are case-insensitive:

| Command | Action |
|---|---|
| `ina check` | Show INA226 connectivity and recovery status |
| `rtc check` | Show DS3231 connectivity and recovery status |
| `dsb check` | Show DS18B20 1-Wire connectivity and latest temperature |
| `pzdc check` | Show PZEM-017 connectivity and recovery status |
| `pzac check` | Show PZEM-004T connectivity and recovery status |
| `card check` | Check the SD card by mounting at `/sdcard` without formatting |
| `card diag` | Inspect the current-date telemetry directory with read-only listing/stat/open/read checks; no card writes or repairs |
| `disp check` | Query Display/LVGL state on Core 1 |
| `ina data`, `rtc data`, `dsb data`, `pzdc data`, `pzac data` | Print the latest published measurements |
| `wifi status` | Show STA/AP state, SSID, assigned IP and disconnect information |
| `net socket` | Allocate and close one TCP socket; report the captured errno on failure |
| `net resolve HOST` | Resolve a hostname and list returned IPv4/IPv6 addresses |
| `net diag HOST` | Combine Wi-Fi state, DNS resolution and a TCP socket allocation probe |
| `weather status` | Show weather-worker state, configured location, last attempt/success ages and last error |
| `weather apply LAT LON TIMEZONE` | Apply a location through the telemetry service and queue a forecast request |
| `weather refresh` | Queue a forecast refresh through the telemetry service |
| `weather wait SECONDS` | Wait up to 30 seconds for a queued/in-progress fetch to finish |
| `weather diag` | Combine Wi-Fi, weather, Open-Meteo DNS/socket probes and system-resource snapshots |
| `ina data core1` | Request the same latest snapshot through Core 1 |
| `help` | Show the command list |

The `card diag` command is a targeted, read-only investigation of the current local-date directory under `SIBOS/Telemetry/YYYY/MM/DD`. It requires a valid synchronized date and holds the shared SD I/O lock while listing directory entries and measuring `stat`, read-only `open`, and a 32-byte `read` for the three CSV files. Entry names are escaped in the diagnostic log. It does not create, truncate, write, delete, format or repair anything. Run it from the USB Serial/JTAG command console and preserve the `terminal_storage` SD diagnostic log lines.

The measurement commands accept an optional `core0` or `core1` suffix.
Without one, requests are handled by Core 0. A `check` command never accepts
a core suffix: the physical devices are checked from Core 0, while Display is
checked from its Core 1 owner. `card data` is reserved, and `disp data` is
unsupported.

The `data` commands report the most recent `device_data_snapshot_t`; they do
not trigger a second sensor read. Selecting `core1` routes the request through
Core 1's task and returns the copied snapshot to the command console. The
normal Core 1 queue consumer remains unchanged. This makes `data core1` useful
for checking the cross-core request/response path without taking messages from
the UI queue.
