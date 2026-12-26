# Sensors and Board Device Drivers

<div align="center">

![Status](https://img.shields.io/badge/Status-Active-success?style=for-the-badge)
![Build](https://img.shields.io/badge/Build-6%20profiles%20passed-success?style=for-the-badge)
![ESP--IDF](https://img.shields.io/badge/ESP--IDF-v6.1-blue?style=for-the-badge&logo=espressif)
![Target](https://img.shields.io/badge/Target-ESP32--S3-orange?style=for-the-badge&logo=espressif)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)
[![ESP-IDF Docs](https://img.shields.io/badge/ESP--IDF-Documentation-E7352C?style=for-the-badge&logo=espressif)](https://docs.espressif.com/projects/esp-idf/en/v6.1/esp32s3/)

</div>

This ESP-IDF component owns the board's sensors, measurement peripherals, and
shared device-monitoring infrastructure.

It contains the INA226, DS3231, DS18B20, PZEM-004T and PZEM-017 drivers,
together with the I2C/1-Wire bus support and the cross-core device-data snapshot.
The SPI3 SD-card/FATFS driver is owned by `components/storage`; the device
monitor only reports its mounted state. The existing
`CONFIG_DEVICES_*` Kconfig symbols and `device_*.h` public headers are retained
to keep current application code and presets compatible.

## Current driver verification

All six application profiles (`actual_first`, `actual_last`, `actual_test`,
`virtual_first`, `virtual_last`, and `virtual_test`) build successfully. The
following distinction matters: the two PZEM sources are conditionally excluded
from these builds because both devices
are disabled in the current physical presets. A passing profile build therefore
does not verify either PZEM driver.

| Driver | Current physical profile | Verification state |
|---|---|---|
| INA226 | Enabled | Board startup/check smoke passed (`READY`); calibration accuracy under a controlled load remains to be checked. |
| DS3231 | Enabled, 1 Hz SQW | Board startup/check and time-snapshot smoke passed (`READY`). |
| DS18B20 | Enabled | Board startup/check smoke passed (`READY`); temperature accuracy has not been calibrated. |
| ESP32 die-temperature sensor | Enabled where supported | Included in the physical build; a dedicated accuracy/runtime check remains pending. |
| PZEM-004T V3.0 | **Disabled** | ![PZEM-004T NOT VERIFIED](https://img.shields.io/badge/PZEM--004T-NOT%20VERIFIED-lightgrey?style=flat-square) — source is not included in the current profile build; UART1 GPIO19/20 currently conflict with USB Serial/JTAG. |
| PZEM-017 | **Disabled** | ![PZEM-017 NOT VERIFIED](https://img.shields.io/badge/PZEM--017-NOT%20VERIFIED-lightgrey?style=flat-square) — source is not included in the current profile build; RS485 wiring and live Modbus readings still need hardware validation. |

The PZEM devices should remain individually marked **NOT VERIFIED** rather than
marking the entire sensors component unverified: the INA226, DS3231 and DS18B20
paths have already passed basic board startup checks.

See [BOARD_DEVICES.md](BOARD_DEVICES.md) for driver details, wiring prerequisites,
initialization examples, and snapshot usage.
