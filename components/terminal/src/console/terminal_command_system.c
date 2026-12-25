#include "project_config.h"

#include <stddef.h>

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include "terminal_command_internal.h"

#include <stdint.h>
#include <strings.h>

#include "control_manager.h"
#include "device_data.h"
#include "sys_mon.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static void print_memory_size(const char *label, uint64_t bytes)
{
    if (bytes >= (1024ULL * 1024ULL)) {
        terminal_console_printf("  %-20s %10.2f MiB (%llu bytes)\n", label,
                       (double)bytes / (1024.0 * 1024.0),
                       (unsigned long long)bytes);
    } else {
        terminal_console_printf("  %-20s %10.2f KiB (%llu bytes)\n", label,
                       (double)bytes / 1024.0,
                       (unsigned long long)bytes);
    }
}

static void print_heap_stats(const char *name, const sys_mon_heap_stats_t *heap)
{
    if (heap == NULL || !heap->valid) {
        terminal_console_printf("  %-20s unavailable\n", name);
        return;
    }
    terminal_console_printf("  %s\n", name);
    print_memory_size("total", heap->total_bytes);
    print_memory_size("free", heap->free_bytes);
    print_memory_size("minimum free", heap->minimum_free_bytes);
    print_memory_size("largest free block", heap->largest_free_block_bytes);
}

static void print_task_stack_stats(const char *name,
                                   const sys_mon_task_stack_stats_t *stack)
{
    if (stack == NULL || !stack->valid) {
        terminal_console_printf("  %-20s not sampled yet\n", name);
        return;
    }
    terminal_console_printf("  %-20s peak used=%lu/%lu bytes; minimum free=%lu bytes\n",
                   name, (unsigned long)stack->peak_used_bytes,
                   (unsigned long)stack->total_bytes,
                   (unsigned long)stack->minimum_free_bytes);
}

void terminal_command_execute_memory_diagnostic(void)
{
    /* Reuse the Core-0 monitor's latest resource snapshot. It refreshes once
     * per polling cycle; avoid a second concurrent LittleFS statistics query. */
    device_data_snapshot_t latest = {0};
    const esp_err_t err = device_data_get_snapshot(&latest, pdMS_TO_TICKS(250));
    const sys_mon_snapshot_t *snapshot = &latest.system;
    if (err != ESP_OK) {
        terminal_console_printf("System resource snapshot failed: %s\n", esp_err_to_name(err));
        return;
    }

    terminal_console_printf("\nSystem resources (read-only), uptime %lu s\n",
                   (unsigned long)snapshot->uptime_seconds);
    print_heap_stats("Internal SRAM", &snapshot->internal_sram);
    print_heap_stats("PSRAM", &snapshot->psram);
    print_heap_stats("Internal DMA SRAM", &snapshot->internal_dma);

    terminal_console_printf("\nPersistent storage\n");
    if (snapshot->nvs.valid) {
        terminal_console_printf("  NVS entries: used=%lu free=%lu available=%lu total=%lu namespaces=%lu\n",
                       (unsigned long)snapshot->nvs.used_entries,
                       (unsigned long)snapshot->nvs.free_entries,
                       (unsigned long)snapshot->nvs.available_entries,
                       (unsigned long)snapshot->nvs.total_entries,
                       (unsigned long)snapshot->nvs.namespace_count);
        print_memory_size("NVS partition", snapshot->nvs.partition_size_bytes);
    } else {
        terminal_console_printf("  NVS statistics unavailable\n");
    }
    if (!snapshot->sd.enabled) {
        terminal_console_printf("  SD card: disabled in this build\n");
    } else if (!snapshot->sd.mounted) {
        terminal_console_printf("  SD card: enabled, not mounted\n");
    } else if (!snapshot->sd.valid) {
        terminal_console_printf("  SD card: mounted; capacity cache unavailable\n");
    } else {
        terminal_console_printf("  SD card: mounted\n");
        print_memory_size("SD total", snapshot->sd.total_bytes);
        print_memory_size("SD free", snapshot->sd.free_bytes);
    }
    if (!snapshot->littlefs.partition_present) {
        terminal_console_printf("  LittleFS: partition not present\n");
    } else if (!snapshot->littlefs.mounted || !snapshot->littlefs.valid) {
        terminal_console_printf("  LittleFS: partition present; stats unavailable/unmounted\n");
        print_memory_size("LittleFS partition", snapshot->littlefs.partition_size_bytes);
    } else {
        terminal_console_printf("  LittleFS: mounted\n");
        print_memory_size("LittleFS total", snapshot->littlefs.total_bytes);
        print_memory_size("LittleFS used", snapshot->littlefs.used_bytes);
        print_memory_size("LittleFS free", snapshot->littlefs.free_bytes);
    }

    terminal_console_printf("\nTask stack high-water marks (historical minimum free)\n");
    print_task_stack_stats("Core 0", &snapshot->task_stacks.core0_stack);
    print_task_stack_stats("Core 1", &snapshot->task_stacks.core1_stack);
    print_task_stack_stats("HTTP server", &snapshot->task_stacks.httpd_stack);
    print_task_stack_stats("Terminal USB", &snapshot->task_stacks.terminal_usb_stack);
    print_task_stack_stats("Terminal web", &snapshot->task_stacks.terminal_web_stack);
    print_task_stack_stats("Control switch", &snapshot->task_stacks.control_switch_stack);
    print_task_stack_stats("Control buzzer", &snapshot->task_stacks.control_buzzer_stack);
    terminal_console_printf("\nValues are sampled watermarks; 'not sampled yet' means no sample is recorded.\n\n");
}


bool terminal_command_handle_system(char **tokens, size_t token_count)
{
    if (tokens == NULL || token_count == 0U) return false;
    if (strcasecmp(tokens[0], "mem") == 0) {
        if (token_count != 1U) terminal_console_printf("Usage: mem\n");
        else terminal_command_execute_memory_diagnostic();
        return true;
    }
    if (strcasecmp(tokens[0], "buzzer") == 0) {
        if (token_count != 2U || strcasecmp(tokens[1], "test") != 0) {
            terminal_console_printf("Usage: buzzer test\n");
            return true;
        }
        const esp_err_t error = control_manager_test_buzzer();
        if (error == ESP_OK) {
            terminal_console_printf("Buzzer test requested. Check the control_manager log for pin, active level and duration.\n");
        } else {
            terminal_console_printf("Buzzer test unavailable: %s\n", esp_err_to_name(error));
            terminal_console_printf("Check that Board control initialized successfully.\n");
        }
        return true;
    }
    return false;
}

#else
bool terminal_command_handle_system(char **tokens, size_t token_count)
{
    (void)tokens;
    (void)token_count;
    return false;
}
void terminal_command_execute_memory_diagnostic(void) {}
#endif /* SIBOS_CFG_TERMINAL_COMMAND_ENABLE */
