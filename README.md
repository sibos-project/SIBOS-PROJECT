# SIBOS — Solar Energy Monitor

SIBOS is an ESP32-S3-based solar and power monitoring project. It combines an on-device LVGL interface with an embedded browser dashboard, sensor acquisition, local storage, and network services.

The firmware is developed with **ESP-IDF 6.1** and supports both a physical ESP32-S3 display backend and a virtual QEMU display backend.

[![ESP-IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue?logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)
[![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?logo=espressif)](https://www.espressif.com/en/products/socs/esp32-s3)

## Features

- **On-device interface:** ten LVGL pages for Home, Weather, Charging, Main Battery, Discharging, MCU Battery, File Lists, Web Users, Firmware, and Terminal.
- **Browser dashboard:** an embedded responsive website for telemetry, weather, user sessions, file management, firmware operations, and privileged device controls.
- **Dual-core application:** Core 0 owns device services and monitoring; Core 1 owns display initialization and all LVGL operations.
- **Sensor integration:** INA226 power monitoring, DS3231 RTC, DS18B20 temperature sensing, and ESP32-S3 die-temperature monitoring in the active physical profiles.
- **Network access:** Wi-Fi AP+STA operation with a recovery SoftAP, saved station networks, and automatic reconnect handling.
- **Local storage:** SPI SD-card/FATFS support and an internal LittleFS partition for device files and telemetry.
- **Weather data:** Open-Meteo forecast integration. The board needs upstream internet access to refresh forecasts; connected dashboard clients can read the board's cached result.
- **Firmware update layout:** two OTA application slots are defined in the partition table.

The PZEM-004T and PZEM-017 drivers are present in the source tree, but they are disabled in the current physical profiles and are not verified by the standard profile builds. See the [sensor documentation](components/sensors/README.md) before connecting or enabling either meter.

## Hardware target

The current physical development target is an ESP32-S3 board with the following display and peripheral setup:

| Subsystem | Current implementation |
|---|---|
| MCU | ESP32-S3 |
| Display | 320 × 240 ILI9341 using LovyanGFX |
| Touch | XPT2046 through the LovyanGFX display port |
| Current / power | INA226 |
| Real-time clock | DS3231 |
| External temperature | DS18B20 |
| Storage | SPI SD card and internal LittleFS |
| Optional meter interfaces | PZEM-004T (TTL UART) and PZEM-017 (RS485); not enabled in the current physical profiles |

Board wiring and GPIO assignments are maintained centrally in [board_config.h](components/common/include/board_config.h). Use that file and the [board device notes](components/sensors/BOARD_DEVICES.md) as the wiring references; do not copy pin numbers from old notes or example sketches.

## Getting started

### Prerequisites

- An ESP-IDF **v6.1** installation with the ESP32-S3 toolchain and Python environment.
- Git and the host tools required by ESP-IDF.
- For the virtual display workflow: an ESP-IDF QEMU installation and a working graphical environment. The repository's WSL/QEMU launcher has additional host-side requirements documented in [tools/README.md](tools/README.md).

Clone the repository and activate your ESP-IDF v6.1 environment. Replace the example export path with the location of your ESP-IDF installation:

```bash
git clone https://github.com/nurfaiz-nuh/SIBOS-PROJECT.git
cd SIBOS-PROJECT

. /path/to/esp-idf/export.sh
```

Build the optimized physical-board profile:

```bash
idf.py --preset actual_last build
```

Build and launch the virtual QEMU profile:

```bash
idf.py --preset virtual_last build
idf.py --preset virtual_last qemu -g
```

The virtual profiles use the QEMU display backend and simulated networking; they do not exercise the physical Wi-Fi radio, sensors, SD card, touch controller, or panel.

### Build presets

The project provides six named presets. Select one explicitly so each configuration uses its own build directory and defaults.

| Preset | Backend | Configuration style | Intended use |
|---|---|---|---|
| `actual_first` | Physical ESP32-S3 | Kconfig | Initial, pre-optimization baseline |
| `actual_last` | Physical ESP32-S3 | Kconfig | Optimized physical configuration |
| `actual_test` | Physical ESP32-S3 | C-macro application settings | Physical test configuration |
| `virtual_first` | QEMU | Kconfig | Initial, pre-optimization virtual baseline |
| `virtual_last` | QEMU | Kconfig | Optimized virtual configuration |
| `virtual_test` | QEMU | C-macro application settings | Virtual test configuration |

The `*_first` presets preserve the earlier rendering and typography baseline. The `*_last` presets use the optimized configuration. The `*_test` presets use the central application macro configuration for test-oriented work. ESP-IDF, target, and display-backend settings remain in the preset Kconfig defaults.

See [sdkconfig_presets/README.md](sdkconfig_presets/README.md) for the configuration ownership rules and the full differences between profiles.

## System architecture

The application separates device/network services from LVGL execution. Sensor drivers are polled by the Core-0 service path and publish measurements through shared device data. The Core-1 UI consumes those snapshots; it does not perform direct I²C or UART sensor transactions.

```mermaid
flowchart TB
    subgraph Board["ESP32-S3 firmware"]
        Sensors["Sensors and peripherals"]
        Core0["Core 0<br/>Device monitor, Wi-Fi, HTTP, terminal"]
        Snapshot[("Shared device-data snapshot")]
        Core1["Core 1<br/>LVGL application and display"]
        Storage["SD / LittleFS storage"]
        Web["Embedded HTTP server"]
        Sensors --> Core0
        Core0 --> Snapshot
        Core0 --> Storage
        Core0 --> Web
        Snapshot --> Core1
    end
    Browser["Browser dashboard"] <--> Web
    Panel["ILI9341 / QEMU display"] <--> Core1
```

**Thread-ownership rule:** LVGL object creation, updates, timers, and event handlers belong on the LVGL-owning Core 1 task. Sensor and peripheral access belongs to the device-monitor/manager path. Follow the [application task guide](main/README.md) and the [LVGL UI guide](components/display/ui/README.md) when extending the firmware.

## Accessing the dashboard

In a normal physical profile, the Wi-Fi manager starts in AP+STA mode and keeps a recovery SoftAP available while attempting a saved station network. The device's current station IP can be opened from a browser on the same reachable network:

```text
http://<device-ip>/
```

On first use, the browser asks you to provision the local Owner account. The dashboard's account roles and endpoint permissions are described in the [web-server documentation](components/web_server/README.md). Weather refreshes require the board's station connection to have upstream internet access.

### Security limitation

**The current dashboard is served over plain HTTP, not HTTPS.** Passwords, session cookies, and API traffic are not encrypted in transit. Keep the service on a trusted local network; do not expose it directly to the public internet or use it over untrusted Wi-Fi. The Wi-Fi manager also does not itself encrypt saved Wi-Fi credentials in NVS. Production deployment requires a deliberate transport-security and flash/NVS-protection configuration.

## Documentation

| Guide | Contents |
|---|---|
| [Application tasks](main/README.md) | Startup sequence, Core-0/Core-1 responsibilities, and task ownership |
| [Firmware components](components/README.md) | Component index and implementation ownership |
| [LVGL display subsystem](components/display/README.md) | Physical and virtual display architecture |
| [LVGL application UI](components/display/ui/README.md) | Screens, widgets, theme, language, and UI ownership |
| [Graphics/display port](components/display/graphics/README.md) | LovyanGFX, QEMU, LVGL buffers, and display backends |
| [Sensors and board devices](components/sensors/README.md) | Sensor drivers, active hardware profile, and verification status |
| [Board wiring notes](components/sensors/BOARD_DEVICES.md) | Peripheral wiring prerequisites and driver setup |
| [Wi-Fi manager](components/wifi_manager/README.md) | AP+STA operation, saved networks, and reconnect behavior |
| [Web server](components/web_server/README.md) | HTTP API, authentication, dashboard routes, and security |
| [Storage manager](components/storage/README.md) | SD card, LittleFS, shared I/O, and telemetry file operations |
| [Battery algorithm](components/algorithm/README.md) | State-of-charge estimation and battery profiles |
| [Terminal](components/terminal/README.md) | USB Serial/JTAG and browser command console |
| [Test suites](tests/README.md) | Optional graphics and device test suites |
| [Build presets](sdkconfig_presets/README.md) | All six configurations and their ownership |
| [Website source](website/README.md) | Embedded browser assets, preview workflow, and page/API behavior |
| [Weather telemetry note](docs/open_meteo_weather_telemetry.md) | Open-Meteo request and response integration |
| [Developer tools](tools/README.md) | QEMU mouse bridge and host-side utilities |
| [Diagnostics](diagnostics/README.md) | Standalone diagnostic firmware projects |
| [Third-party notices](components/THIRD_PARTY.md) | Vendored libraries and upstream provenance |

## Current verification scope

All six documented firmware presets compiled successfully in the latest recorded verification pass. A successful build confirms compilation; it does not mean every optional test suite or hardware interface has passed end-to-end validation.

In particular:

- The optional graphics test launcher and standalone terminal device-test suite were not run in that build pass.
- PZEM-004T and PZEM-017 are disabled in the current physical profiles and remain unverified.
- Physical display, touch, sensor accuracy, Wi-Fi recovery, storage reliability, and OTA behavior still require the relevant hardware/runtime checks described by their module guides.

## Licensing and third-party software

Third-party source trees and their upstream origins are documented in [components/THIRD_PARTY.md](components/THIRD_PARTY.md). Website font and icon attribution is recorded in [website/README.md](website/README.md).

There is currently no repository-root `LICENSE` file. Project-level reuse and redistribution terms should be selected and added before presenting the repository as an openly licensed release. Third-party components may have separate license obligations.

