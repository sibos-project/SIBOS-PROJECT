#pragma once

#include "device_data.h"
#include "esp_err.h"
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Starts the low-priority SD writer when STORAGE_TELEMETRY_ENABLE is selected. */
esp_err_t telemetry_logger_start(void);
/* Queue the latest immutable device snapshot; never performs SD I/O here. */
esp_err_t telemetry_logger_submit(const device_data_snapshot_t *snapshot);
/* Pause the writer between batches and close its persistent CSV handles. */
esp_err_t telemetry_logger_pause(uint32_t timeout_ms);
/* Resume a previously paused writer after SD filesystem maintenance. */
void telemetry_logger_resume(void);
void telemetry_logger_stop(void);

#ifdef __cplusplus
}
#endif
