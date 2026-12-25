<!--
  Reusable module README template.
  Copy this file into the directory being documented, rename it to README.md,
  and replace every TODO / angle-bracket placeholder.
-->

<div align="center">

> **Before publishing:** replace the TODO badge values, verify every technical detail, and remove sections that do not apply.

## Overview

<Explain what this module is responsible for, why it exists, and what it deliberately does not do.>

## Features

- <Feature or responsibility 1>
- <Feature or responsibility 2>
- <Feature or responsibility 3>

## Directory Structure

```text
<MODULE_DIRECTORY>/
├── include/          # Public headers (if applicable)
├── src/              # Implementation (if applicable)
├── Kconfig           # Configuration options (if applicable)
├── CMakeLists.txt    # ESP-IDF component definition (if applicable)
└── README.md         # This document
```

<Update the tree to match the real directory. Omit folders and files that do not exist.>

## Dependencies

| Dependency                | Purpose                  | Required       |
| ------------------------- | ------------------------ | -------------- |
| <Dependency></dependency> | <Why it is needed></why> | Yes / Optional |
| <Dependency></dependency> | <Why it is needed></why> | Yes / Optional |

## Configuration

| Option              | Default         | Description              |
| ------------------- | --------------- | ------------------------ |
| `CONFIG_<OPTION>` | <Value></value> | <What it changes></what> |

Configuration entry point: <Kconfig menu, sdkconfig preset, header, or runtime setting>.

## Architecture and Data Flow

<Describe ownership, task/core, event flow, data source, and consumers.>

1. <First important step>
2. <Next step>
3. <Final step>

## Public API

| Symbol                   | Header         | Description         |
| ------------------------ | -------------- | ------------------- |
| `<function_or_type>()` | `<header.h>` | <Purpose></purpose> |

## Usage

```c
/* Replace this example with a minimal, compiling usage example. */
<USAGE_EXAMPLE>
```

## Hardware Requirements

| Device / Signal       | GPIO / Bus                | Requirement or caution                          |
| --------------------- | ------------------------- | ----------------------------------------------- |
| <Hardware></hardware> | <Assignment></assignment> | <Voltage, pull-up, wiring, or calibration note> |

Use `components/common/include/board_config.h` as the board pin-map source of truth. Do not duplicate pin numbers that belong there.

## Build and Validation

```bash
# Replace with the command and preset actually used for this module.
<BUILD_COMMAND>
```

- [ ] Compiles with the documented ESP-IDF version.
- [ ] Relevant Kconfig options have been checked.
- [ ] Runtime behavior has been tested.
- [ ] Hardware behavior has been tested (where applicable).
- [ ] Known failure and recovery paths have been checked.

## Known Limitations

- <Limitation, unsupported mode, or unverified assumption>

## TODO

- [ ] 
  <Follow-up task>
- [ ] 
  <Follow-up task>

## Related Documentation

- Parent directory README: `<RELATIVE_PATH_TO_PARENT_README>`
- Project root README: `<RELATIVE_PATH_TO_ROOT_README>`
- <Relevant official documentation or sibling module>

---

<div align="center">

---

## Badge quick reference

Use Shields.io badges as editable status labels. Keep them truthful.

| Purpose        | Example badge URL                                               |
| -------------- | --------------------------------------------------------------- |
| Stable         | `https://img.shields.io/badge/Status-Stable-brightgreen`      |
| In development | `https://img.shields.io/badge/Status-In%20Development-yellow` |
| Experimental   | `https://img.shields.io/badge/Status-Experimental-orange`     |
| Planned        | `https://img.shields.io/badge/Status-Planned-blue`            |
| Deprecated     | `https://img.shields.io/badge/Status-Deprecated-red`          |
| Build passing  | `https://img.shields.io/badge/Build-Passing-brightgreen`      |
| Build failing  | `https://img.shields.io/badge/Build-Failing-red`              |
| Not verified   | `https://img.shields.io/badge/Build-Not%20verified-lightgrey` |

The GitHub repository and ESP-IDF documentation badges above are clickable buttons. The CI badge is intentionally commented out until a real workflow path is known. Do not fabricate a workflow, release, coverage percentage, or test status.
