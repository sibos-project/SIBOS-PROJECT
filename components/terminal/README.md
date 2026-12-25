# Terminal Console and Device Diagnostics

<div align="center">

![Status](https://img.shields.io/badge/Status-Runtime%20tested-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-actual_test%20%2B%20virtual_test%20%2B%20board%20smoke%20passed-success?style=for-the-badge)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Documentation-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

This ESP-IDF component provides the runtime USB Serial/JTAG and authenticated web command console, shared log capture, and optional per-device connectivity/measurement diagnostics. The command parser and log ring are part of the normal firmware; the individual device-test modules are selected through Kconfig. It reuses the public sensor drivers rather than creating a second implementation of each hardware protocol.

## Source layout

```text
terminal/
├── include/
│   ├── console/       # Public USB Serial/JTAG + web command API and log capture
│   └── device_tests/  # Optional per-device test APIs
├── src/
│   ├── console/
│   │   ├── terminal_command.c          # USB/web workers, output capture, Core-1 mailbox
│   │   ├── terminal_command_internal.h # Private formatter, request and routing contract
│   │   ├── terminal_command_ui.c       # LVGL page, popup, theme and language commands
│   │   ├── terminal_command_network.c  # Wi-Fi, DNS/socket and weather commands
│   │   ├── terminal_command_devices.c  # Device status checks and snapshot measurements
│   │   ├── terminal_command_storage.c  # SD-card diagnostics and formatting commands
│   │   ├── terminal_command_system.c   # Heap/task diagnostics and buzzer test
│   │   └── terminal_log.c              # Bounded application log ring
│   └── device_tests/ # Kconfig-selected peripheral tests
└── Kconfig
```

The USB/web command transport, output capture and Core-1 request/response
mailbox stay in `terminal_command.c`; these are shared synchronization paths and
are intentionally not duplicated by the feature modules. The small private
`terminal_command_internal.h` contract supplies the common formatter, Core-1
request API and one dispatcher entry point per command group. Each command module
owns its parsing and implementation, while `process_command()` remains a simple
router. The bounded log ring is separate in `terminal_log.c`.

Per-device test sources are added only when `CONFIG_TERMINAL_TESTS_ENABLE` and
their individual selection options are on. The USB command implementation is
controlled by `CONFIG_TERMINAL_COMMAND_ENABLE`.

## Test modules

| Device | Header | Test source |
|---|---|---|
| INA226 | `device_tests/ina226_test.h` | `device_tests/ina226_test.c` |
| DS3231 | `device_tests/ds3231_test.h` | `device_tests/ds3231_test.c` |
| DS18B20 | `device_tests/ds18b20_test.h` | `device_tests/ds18b20_test.c` |
| SPI3 SD card | `device_tests/sd_card_test.h` | `device_tests/sd_card_test.c` |
| PZEM-004T | `device_tests/pzem004t_test.h` | `device_tests/pzem004t_test.c` |
| PZEM-017 | `device_tests/pzem017_test.h` | `device_tests/pzem017_test.c` |

Each device exposes a start/poll/stop/state interface. The DS18B20 test owns the 1-Wire RMT bus on BOARD_DALLAS_SENSE while terminal-test mode is active, applies the same 10-bit resolution as the normal device monitor, and publishes readings through the shared device snapshot. The aggregate API can start, poll, or stop all selected devices.

## Enable the suite

Under **Terminal console and device diagnostics** in menuconfig:

- Enable **Build standalone terminal device tests** — `CONFIG_TERMINAL_TESTS_ENABLE`.
- Select one or more device tests.
- Enable **Run selected terminal tests on Core 0 at startup** — `CONFIG_TERMINAL_TESTS_AUTO_START` — to have Core 0 own the test lifecycle.
- Enable **USB Serial/JTAG device commands** — `CONFIG_TERMINAL_COMMAND_ENABLE` — when the primary USB Serial/JTAG console is configured to receive input.

## Driver ownership rule

Do not run the standalone terminal tests and the normal `device_monitor` against the same physical devices simultaneously. Enabling the terminal test suite is designed to disable the regular monitor path.

Driver operations are serialized by the shared terminal test mutex. Call the APIs from task context, never from an ISR. The device-data snapshot is the shared latest-value path; its queue API is single-consumer, not broadcast.

## USB command console

The USB Serial/JTAG command console reads the most recently published snapshot and can route supported read requests through Core 0 or Core 1. It does not initiate a second sensor measurement for each `data` command.

The public console API is `include/console/terminal_command.h`; bounded log capture is `include/console/terminal_log.h`. The same allow-listed command parser is available from the authenticated browser Terminal. In addition to the device commands, it exposes `wifi status`, `net socket`, `net resolve HOST`, and `net diag HOST`. When Open-Meteo telemetry is enabled, use `weather status`, `weather apply LAT LON TIMEZONE`, `weather refresh`, `weather wait SECONDS`, and `weather diag`. The Weather commands call the telemetry service directly (the same service used by the HTTP button handlers); `apply` queues work and does not wait for the HTTPS request. `weather wait` waits up to 30 seconds without blocking the weather worker.

`weather apply` updates the firmware weather service for the current boot only; it does not write NVS or update the browser's localStorage form value. Use the browser's Apply Location button if you also want its saved form value synchronized.
`net socket` is a short allocation/close probe, not a remote connection test. `net resolve HOST` tests DNS independently. `net diag HOST` runs both after printing STA/AP state. `weather diag` also resolves `api.open-meteo.com`, probes TCP socket allocation, and prints the existing current/minimum/largest heap measurements and task-stack watermarks. All commands run in the existing isolated terminal worker, not in the HTTPD request handler; the existing one-command-at-a-time and authenticated-role restrictions remain in force.

See [project tests](../../tests/README.md) for the optional graphics suite, and [application tasks](../../main/README.md) for full cross-core ownership.

## LVGL Terminal page

The LVGL sidebar includes a Terminal page with a live view of the same bounded
ESP-IDF log history exposed by the authenticated web Terminal. It displays
recent INFO, WARN and ERROR records using an embedded DejaVu Sans Mono font.
The page polls only while visible, pauses when another page is selected, and
provides Clear and Pause/Resume controls.

Use the USB Serial/JTAG console commands:

- `ui page 10` — open the LVGL Terminal page on Core 1.
- `ui log test` — emit one INFO, one WARN and one ERROR record to verify capture.
- `ui page 1` — return to the Home page.

The Terminal UI follows new output while already at the bottom; scrolling upward
keeps the current review position. Its display history is bounded, as is the
underlying shared application log ring.

## Validation

- [ ] Verify each selected device independently.
- [ ] Verify behavior when one or more peripherals are disconnected.
- [ ] Confirm the regular device monitor is not running concurrently.
- [ ] Confirm commands are received on the primary USB Serial/JTAG console.
- [ ] Confirm the snapshot is available before requesting measurement output.

## Related documentation

- [Parent test index](../README.md)
- [Board sensor drivers](../sensors/README.md)
- [Board wiring notes](../sensors/BOARD_DEVICES.md)
- [Application tasks](../../main/README.md)


For Firmware-page navigation diagnostics, use ui page 9 to open the Firmware page from the USB Serial/JTAG console, and ui page status to report the active page number and display resolution. The `ui page` numbers are 1-based and follow the LVGL sidebar order: Home, Weather, Charging, Main Battery, Discharging, MCU Battery, File Lists, Web Users, Firmware, Terminal. Use `ui page status` to report the current page and display resolution; no page-name or `ota` alias is accepted.
