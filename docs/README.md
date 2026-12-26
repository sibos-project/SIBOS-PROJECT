# Project Documentation

<div align="center">

![Status](https://img.shields.io/badge/Status-Documentation%20Hub-blue?style=for-the-badge)

[![GitHub](https://img.shields.io/badge/GitHub-Repository-181717?style=for-the-badge&logo=github)](https://github.com/nurfaiz-nuh/SIBOS-PROJECT)

</div>

This directory contains cross-cutting technical notes that do not belong to a single firmware component. Project overview and getting-started guidance belong in the repository-root `README.md`; implementation details belong in the README beside the owning module.

## Technical notes

- [Open-Meteo weather telemetry](open_meteo_weather_telemetry.md) — API request shape, cached weather data, and telemetry integration.

## Documentation conventions

- Keep the root project `README.md` as the project-level entry point.
- Give each substantial module its own `README.md`.
- Use relative links for relationships inside this repository.
- Keep technical claims aligned with the actual source, Kconfig, CMake, and hardware configuration.
- Mark unfinished or unverified work honestly. Do not use a passing-build badge until the corresponding build has actually passed.
- Keep generated files, credentials, private keys, and machine-specific configuration out of documentation and source control.
