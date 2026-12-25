#include "project_config.h"

#include <stddef.h>

#if SIBOS_CFG_TERMINAL_COMMAND_ENABLE

#include "terminal_command_internal.h"

#include <dirent.h>
#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>
#include <unistd.h>

#include "esp_log.h"
#include "esp_timer.h"

#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
#include "sd_card.h"
#include "storage_manager.h"
#include "telemetry_logger.h"
#include "esp_vfs_fat.h"

static const char *TAG = "terminal_storage";

#define SD_DIAG_DIRECTORY_ENTRY_LIMIT 64U
#define SD_DIAG_READ_PROBE_BYTES      32U

static void sd_diag_escape_name(const char *name, char *output, size_t output_size)
{
    if (output == NULL || output_size == 0U) return;
    output[0] = '\0';
    if (name == NULL) return;

    size_t used = 0U;
    const unsigned char *cursor = (const unsigned char *)name;
    for (; *cursor != 0U && used + 5U < output_size; ++cursor) {
        if (*cursor >= 0x20U && *cursor <= 0x7eU &&
            *cursor != '\\' && *cursor != '"') {
            output[used++] = (char)*cursor;
            output[used] = '\0';
        } else {
            const int written = snprintf(output + used, output_size - used,
                                         "\\x%02X", (unsigned)*cursor);
            if (written < 0 || (size_t)written >= output_size - used) break;
            used += (size_t)written;
        }
    }
    if (*cursor != 0U && output_size >= 4U) {
        const size_t marker = (used < output_size - 4U) ? used : output_size - 4U;
        memcpy(output + marker, "...", 4U);
    }
}

static void sd_diag_list_directory(const char *relative_directory)
{
    char full_path[STORAGE_MANAGER_SD_PATH_MAX + 16U] = {0};
    const int path_length = snprintf(full_path, sizeof(full_path),
        "%s/%s", STORAGE_MANAGER_SD_MOUNT_POINT, relative_directory);
    if (path_length < 0 || (size_t)path_length >= sizeof(full_path)) {
        ESP_LOGE(TAG, "SD diag directory path too long: '%s'", relative_directory);
        return;
    }

    errno = 0;
    const int64_t open_started_us = esp_timer_get_time();
    DIR *directory = opendir(full_path);
    const int open_errno = (directory == NULL) ? errno : 0;
    const int64_t open_elapsed_us = esp_timer_get_time() - open_started_us;
    if (directory == NULL) {
        ESP_LOGW(TAG,
                 "SD diag directory: path='%s' opendir=FAIL duration=%lld us errno=%d (%s)",
                 relative_directory, (long long)open_elapsed_us, open_errno,
                 strerror(open_errno));
        terminal_console_printf("  %s: opendir failed (errno=%d)\n",
                       relative_directory, open_errno);
        return;
    }

    size_t entry_count = 0U;
    size_t stat_failures = 0U;
    bool truncated = false;
    int readdir_errno = 0;
    const int64_t scan_started_us = esp_timer_get_time();

    while (entry_count < SD_DIAG_DIRECTORY_ENTRY_LIMIT) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        const int current_errno = errno;
        if (entry == NULL) {
            readdir_errno = current_errno;
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 ||
            strcmp(entry->d_name, "..") == 0) {
            continue;
        }
        ++entry_count;

        char escaped_name[128] = {0};
        sd_diag_escape_name(entry->d_name, escaped_name, sizeof(escaped_name));

        char entry_path[STORAGE_MANAGER_SD_PATH_MAX +
                        STORAGE_MANAGER_ENTRY_NAME_MAX + 32U] = {0};
        const int entry_length = snprintf(entry_path, sizeof(entry_path),
                                          "%s/%s", full_path, entry->d_name);
        if (entry_length < 0 || (size_t)entry_length >= sizeof(entry_path)) {
            ++stat_failures;
            ESP_LOGW(TAG,
                     "SD diag entry: directory='%s' index=%u name=\"%s\" path-too-long",
                     relative_directory, (unsigned)entry_count, escaped_name);
            continue;
        }

        struct stat info = {0};
        errno = 0;
        const int stat_result = stat(entry_path, &info);
        const int stat_errno = (stat_result == 0) ? 0 : errno;
        if (stat_result == 0) {
            ESP_LOGI(TAG,
                     "SD diag entry: directory='%s' index=%u name=\"%s\" type=%s size=%llu",
                     relative_directory, (unsigned)entry_count, escaped_name,
                     S_ISDIR(info.st_mode) ? "directory" : "file",
                     (unsigned long long)(S_ISDIR(info.st_mode) ? 0 : info.st_size));
        } else {
            ++stat_failures;
            ESP_LOGW(TAG,
                     "SD diag entry: directory='%s' index=%u name=\"%s\" stat=FAIL errno=%d (%s)",
                     relative_directory, (unsigned)entry_count, escaped_name,
                     stat_errno, strerror(stat_errno));
        }
    }

    if (entry_count == SD_DIAG_DIRECTORY_ENTRY_LIMIT && readdir_errno == 0) {
        errno = 0;
        struct dirent *extra = readdir(directory);
        const int extra_errno = errno;
        if (extra != NULL) {
            truncated = true;
        } else {
            readdir_errno = extra_errno;
        }
    }

    const int64_t scan_elapsed_us = esp_timer_get_time() - scan_started_us;
    errno = 0;
    const int close_result = closedir(directory);
    const int close_errno = (close_result == 0) ? 0 : errno;

    ESP_LOGI(TAG,
             "SD diag directory summary: path='%s' opendir=%lld us scan=%lld us "
             "entries=%u stat_failures=%u truncated=%s readdir_errno=%d "
             "closedir=%d close_errno=%d",
             relative_directory, (long long)open_elapsed_us,
             (long long)scan_elapsed_us, (unsigned)entry_count,
             (unsigned)stat_failures, truncated ? "yes" : "no",
             readdir_errno, close_result, close_errno);
    terminal_console_printf("  %s: %u entries, %u stat failures, %s%s\n",
                   relative_directory, (unsigned)entry_count,
                   (unsigned)stat_failures,
                   truncated ? "truncated" : "complete",
                   readdir_errno != 0 ? " (readdir error)" : "");
}

static void sd_diag_probe_file(const char *relative_directory,
                               const char *filename)
{
    char full_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = {0};
    const int path_length = snprintf(full_path, sizeof(full_path),
        "%s/%s/%s", STORAGE_MANAGER_SD_MOUNT_POINT,
        relative_directory, filename);
    if (path_length < 0 || (size_t)path_length >= sizeof(full_path)) {
        ESP_LOGE(TAG, "SD diag file path too long: directory='%s' file='%s'",
                 relative_directory, filename);
        return;
    }

    struct stat info = {0};
    errno = 0;
    int64_t stage_started_us = esp_timer_get_time();
    const int stat_result = stat(full_path, &info);
    const int stat_errno = (stat_result == 0) ? 0 : errno;
    const int64_t stat_elapsed_us = esp_timer_get_time() - stage_started_us;

    errno = 0;
    stage_started_us = esp_timer_get_time();
    const int descriptor = open(full_path, O_RDONLY);
    const int open_errno = (descriptor < 0) ? errno : 0;
    const int64_t open_elapsed_us = esp_timer_get_time() - stage_started_us;

    ssize_t bytes_read = -1;
    int read_errno = 0;
    int64_t read_elapsed_us = 0;
    if (descriptor >= 0) {
        uint8_t probe[SD_DIAG_READ_PROBE_BYTES] = {0};
        errno = 0;
        stage_started_us = esp_timer_get_time();
        bytes_read = read(descriptor, probe, sizeof(probe));
        read_errno = (bytes_read < 0) ? errno : 0;
        read_elapsed_us = esp_timer_get_time() - stage_started_us;

        errno = 0;
        const int close_result = close(descriptor);
        const int close_errno = (close_result == 0) ? 0 : errno;
        ESP_LOGI(TAG,
                 "SD diag file: %s/%s stat=%lld us rc=%d errno=%d "
                 "size=%lld open_ro=%lld us fd=%d errno=%d "
                 "read=%lld us bytes=%ld errno=%d close=%d close_errno=%d",
                 relative_directory, filename, (long long)stat_elapsed_us,
                 stat_result, stat_errno,
                 (long long)(stat_result == 0 ? info.st_size : -1),
                 (long long)open_elapsed_us, descriptor, open_errno,
                 (long long)read_elapsed_us, (long)bytes_read, read_errno,
                 close_result, close_errno);
        terminal_console_printf("  %s/%s: size=%lld stat=%lld ms open=%lld ms read=%ld bytes (%lld ms)\n",
                       relative_directory, filename,
                       (long long)(stat_result == 0 ? info.st_size : -1),
                       (long long)(stat_elapsed_us / 1000LL),
                       (long long)(open_elapsed_us / 1000LL),
                       (long)bytes_read, (long long)(read_elapsed_us / 1000LL));
    } else {
        ESP_LOGW(TAG,
                 "SD diag file: %s/%s stat=%lld us rc=%d errno=%d "
                 "size=%lld open_ro=FAIL duration=%lld us errno=%d (%s)",
                 relative_directory, filename, (long long)stat_elapsed_us,
                 stat_result, stat_errno,
                 (long long)(stat_result == 0 ? info.st_size : -1),
                 (long long)open_elapsed_us, open_errno, strerror(open_errno));
        terminal_console_printf("  %s/%s: stat=%d open failed errno=%d\n",
                       relative_directory, filename, stat_result, open_errno);
    }
}

static void sd_diag_inspect_directory(const char *path)
{
    struct stat info = {0};
    errno = 0;
    const int stat_result = stat(path, &info);
    const int stat_errno = (stat_result == 0) ? 0 : errno;
    ESP_LOGI(TAG,
             "SD path inspection: path='%s' stat=%d errno=%d (%s) type=%s size=%lld",
             path, stat_result, stat_errno, strerror(stat_errno),
             stat_result == 0 ? (S_ISDIR(info.st_mode) ? "directory" : "file") : "missing",
             (long long)(stat_result == 0 && !S_ISDIR(info.st_mode) ? info.st_size : 0));
    if (stat_result != 0 || !S_ISDIR(info.st_mode)) return;

    errno = 0;
    DIR *directory = opendir(path);
    const int open_errno = (directory == NULL) ? errno : 0;
    if (directory == NULL) {
        ESP_LOGE(TAG, "SD path inspection: opendir failed path='%s' errno=%d (%s)",
                 path, open_errno, strerror(open_errno));
        return;
    }

    unsigned entries = 0U;
    int read_errno = 0;
    while (entries < 24U) {
        errno = 0;
        struct dirent *entry = readdir(directory);
        if (entry == NULL) {
            read_errno = errno;
            break;
        }
        if (strcmp(entry->d_name, ".") == 0 || strcmp(entry->d_name, "..") == 0) continue;
        ++entries;
        ESP_LOGI(TAG, "SD path entry: parent='%s' name='%s' type_hint=%u",
                 path, entry->d_name, (unsigned)entry->d_type);
    }
    errno = 0;
    const int close_result = closedir(directory);
    const int close_errno = close_result == 0 ? 0 : errno;
    ESP_LOGI(TAG,
             "SD path listing: path='%s' entries=%u read_errno=%d closedir=%d close_errno=%d",
             path, entries, read_errno, close_result, close_errno);
}

static bool sd_diag_write_probe(const char *base_path, const char *label)
{
    char directory_path[STORAGE_MANAGER_SD_PATH_MAX + 48U] = {0};
    char file_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = {0};
    const unsigned nonce = (unsigned)((uint64_t)esp_timer_get_time() & 0x00ffffffU);
    const int directory_length = snprintf(directory_path, sizeof(directory_path),
        "%s/.sibos_sd_probe_%s_%06x", base_path, label, nonce);
    if (directory_length < 0 || (size_t)directory_length >= sizeof(directory_path)) {
        ESP_LOGE(TAG, "SD write probe path too long (base='%s')", base_path);
        return false;
    }

    errno = 0;
    const int mkdir_result = mkdir(directory_path, 0775);
    const int mkdir_errno = mkdir_result == 0 ? 0 : errno;
    ESP_LOGI(TAG,
             "SD write probe mkdir: path='%s' result=%d errno=%d (%s)",
             directory_path, mkdir_result, mkdir_errno, strerror(mkdir_errno));
    if (mkdir_result != 0) return false;

    (void)snprintf(file_path, sizeof(file_path), "%s/probe.bin", directory_path);
    const int descriptor = open(file_path, O_CREAT | O_EXCL | O_RDWR, 0666);
    const int open_errno = descriptor < 0 ? errno : 0;
    ESP_LOGI(TAG, "SD write probe open: path='%s' fd=%d errno=%d (%s)",
             file_path, descriptor, open_errno, strerror(open_errno));

    static const uint8_t payload[] = {
        'S','I','B','O','S','-','S','D','-','W','R','I','T','E','-','P','R','O','B','E',
        0x00, 0x5a, 0xa5, 0xff
    };
    bool success = descriptor >= 0;
    if (success) {
        errno = 0;
        const ssize_t written = write(descriptor, payload, sizeof(payload));
        const int write_errno = written == (ssize_t)sizeof(payload) ? 0 : errno;
        ESP_LOGI(TAG, "SD write probe write: expected=%u written=%ld errno=%d (%s)",
                 (unsigned)sizeof(payload), (long)written, write_errno, strerror(write_errno));
        success = written == (ssize_t)sizeof(payload);

        errno = 0;
        const int sync_result = fsync(descriptor);
        const int sync_errno = sync_result == 0 ? 0 : errno;
        ESP_LOGI(TAG, "SD write probe fsync: result=%d errno=%d (%s)",
                 sync_result, sync_errno, strerror(sync_errno));
        success = success && sync_result == 0;

        errno = 0;
        const off_t seek_result = lseek(descriptor, 0, SEEK_SET);
        const int seek_errno = seek_result < 0 ? errno : 0;
        uint8_t readback[sizeof(payload)] = {0};
        const ssize_t read_count = seek_result < 0 ? -1 : read(descriptor, readback, sizeof(readback));
        const int read_errno = read_count == (ssize_t)sizeof(readback) ? 0 : errno;
        const bool read_match = read_count == (ssize_t)sizeof(readback) &&
                                memcmp(payload, readback, sizeof(payload)) == 0;
        ESP_LOGI(TAG,
                 "SD write probe readback: seek=%lld seek_errno=%d read=%ld read_errno=%d match=%s",
                 (long long)seek_result, seek_errno, (long)read_count, read_errno,
                 read_match ? "yes" : "no");
        success = success && read_match;

        errno = 0;
        const int close_result = close(descriptor);
        const int close_errno = close_result == 0 ? 0 : errno;
        ESP_LOGI(TAG, "SD write probe close: result=%d errno=%d (%s)",
                 close_result, close_errno, strerror(close_errno));
        success = success && close_result == 0;
    }

    if (descriptor >= 0) {
        errno = 0;
        const int unlink_result = unlink(file_path);
        const int unlink_errno = unlink_result == 0 ? 0 : errno;
        ESP_LOGI(TAG, "SD write probe unlink: result=%d errno=%d (%s)",
                 unlink_result, unlink_errno, strerror(unlink_errno));
        success = success && unlink_result == 0;
    }
    errno = 0;
    const int rmdir_result = rmdir(directory_path);
    const int rmdir_errno = rmdir_result == 0 ? 0 : errno;
    ESP_LOGI(TAG, "SD write probe rmdir: result=%d errno=%d (%s)",
             rmdir_result, rmdir_errno, strerror(rmdir_errno));
    success = success && rmdir_result == 0;

    terminal_console_printf("SD write probe (%s): %s\n", label, success ? "PASS" : "FAIL");
    return success;
}

static void execute_sd_format(void)
{
    if (!sd_card_is_mounted()) {
        terminal_console_printf("SD Card: NOT MOUNTED; refusing to format.\n");
        return;
    }

    /* Stop the writer only at a batch boundary and close all persistent CSV handles. */
    const esp_err_t pause_error = telemetry_logger_pause(5000U);
    if (pause_error != ESP_OK) {
        telemetry_logger_resume();
        terminal_console_printf("SD format aborted: telemetry writer pause failed (%s).\n",
                       esp_err_to_name(pause_error));
        return;
    }

    const esp_err_t lock_error = storage_manager_sd_io_lock(pdMS_TO_TICKS(10000));
    if (lock_error != ESP_OK) {
        telemetry_logger_resume();
        terminal_console_printf("SD format could not acquire I/O lock: %s\n",
                       esp_err_to_name(lock_error));
        return;
    }

    sdmmc_card_t *card = sd_card_get_handle();
    if (card == NULL) {
        storage_manager_sd_io_unlock();
        telemetry_logger_resume();
        terminal_console_printf("SD format refused: card handle is unavailable.\n");
        return;
    }

    ESP_LOGW(TAG,
             "Formatting FAT filesystem on the mounted SD card at %s; "
             "all existing card files will be erased",
             STORAGE_MANAGER_SD_MOUNT_POINT);
    terminal_console_printf("Formatting SD-card FAT filesystem; all existing card files will be erased.\n");
    const int64_t started_us = esp_timer_get_time();
    const esp_err_t format_error = esp_vfs_fat_sdcard_format(
        STORAGE_MANAGER_SD_MOUNT_POINT, card);
    const int64_t elapsed_us = esp_timer_get_time() - started_us;
    ESP_LOGI(TAG, "SD FAT format result=%s duration=%lld.%03lld ms",
             esp_err_to_name(format_error), (long long)(elapsed_us / 1000LL),
             (long long)(elapsed_us % 1000LL));

    uint64_t total_bytes = 0U;
    uint64_t free_bytes = 0U;
    esp_err_t info_error = ESP_ERR_INVALID_STATE;
    if (format_error == ESP_OK) {
        info_error = esp_vfs_fat_info(STORAGE_MANAGER_SD_MOUNT_POINT,
                                      &total_bytes, &free_bytes);
        storage_manager_sd_stats_invalidate();
    }
    storage_manager_sd_io_unlock();
    telemetry_logger_resume();

    terminal_console_printf("SD FAT format: %s\n", esp_err_to_name(format_error));
    if (format_error == ESP_OK) {
        ESP_LOGI(TAG, "SD FAT after format: total=%llu free=%llu info=%s",
                 (unsigned long long)total_bytes, (unsigned long long)free_bytes,
                 esp_err_to_name(info_error));
        terminal_console_printf("Filesystem: %s, total=%llu bytes, free=%llu bytes\n",
                       esp_err_to_name(info_error),
                       (unsigned long long)total_bytes,
                       (unsigned long long)free_bytes);
    }
}

static bool sd_diag_append_path(char *path, size_t path_size, const char *component)
{
    if (path == NULL || path_size == 0U || component == NULL || component[0] == '\0') {
        return false;
    }
    size_t used = strlen(path);
    if (used == 0U || used + 1U >= path_size) return false;
    if (path[used - 1U] != '/') path[used++] = '/';
    path[used] = '\0';
    const size_t remaining = path_size - used;
    const size_t added = strlcpy(path + used, component, remaining);
    return added < remaining;
}

static void execute_sd_write_diagnostic(void)
{
    if (!sd_card_is_mounted()) {
        terminal_console_printf("SD Card: NOT MOUNTED; diagnostic will not mount it.\n");
        return;
    }
    const esp_err_t lock_error = storage_manager_sd_io_lock(pdMS_TO_TICKS(10000));
    if (lock_error != ESP_OK) {
        terminal_console_printf("SD write diagnostic could not acquire I/O lock: %s\n",
                       esp_err_to_name(lock_error));
        return;
    }

    time_t now = time(NULL);
    struct tm local_time = {0};
    if (now <= 0 || localtime_r(&now, &local_time) == NULL) {
        memset(&local_time, 0, sizeof(local_time));
        local_time.tm_year = 126;
        local_time.tm_mon = 11;
        local_time.tm_mday = 22;
    }
    char year[16], month[16], day[16];
    const unsigned year_number = (unsigned)(local_time.tm_year + 1900);
    const unsigned month_number = (unsigned)(local_time.tm_mon + 1);
    const unsigned day_number = (unsigned)local_time.tm_mday;
    (void)snprintf(year, sizeof(year), "%04u", year_number);
    (void)snprintf(month, sizeof(month), "%02u", month_number);
    (void)snprintf(day, sizeof(day), "%02u", day_number);

    char sibos_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = STORAGE_MANAGER_SD_MOUNT_POINT;
    char telemetry_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = STORAGE_MANAGER_SD_MOUNT_POINT;
    char year_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = STORAGE_MANAGER_SD_MOUNT_POINT;
    char month_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = STORAGE_MANAGER_SD_MOUNT_POINT;
    char day_path[STORAGE_MANAGER_SD_PATH_MAX + 64U] = STORAGE_MANAGER_SD_MOUNT_POINT;
    if (!sd_diag_append_path(sibos_path, sizeof(sibos_path), "SIBOS") ||
        !sd_diag_append_path(telemetry_path, sizeof(telemetry_path), "SIBOS") ||
        !sd_diag_append_path(telemetry_path, sizeof(telemetry_path), "Telemetry") ||
        !sd_diag_append_path(year_path, sizeof(year_path), "SIBOS") ||
        !sd_diag_append_path(year_path, sizeof(year_path), "Telemetry") ||
        !sd_diag_append_path(year_path, sizeof(year_path), year) ||
        !sd_diag_append_path(month_path, sizeof(month_path), "SIBOS") ||
        !sd_diag_append_path(month_path, sizeof(month_path), "Telemetry") ||
        !sd_diag_append_path(month_path, sizeof(month_path), year) ||
        !sd_diag_append_path(month_path, sizeof(month_path), month) ||
        !sd_diag_append_path(day_path, sizeof(day_path), "SIBOS") ||
        !sd_diag_append_path(day_path, sizeof(day_path), "Telemetry") ||
        !sd_diag_append_path(day_path, sizeof(day_path), year) ||
        !sd_diag_append_path(day_path, sizeof(day_path), month) ||
        !sd_diag_append_path(day_path, sizeof(day_path), day)) {
        storage_manager_sd_io_unlock();
        terminal_console_printf("SD write diagnostic: telemetry path construction failed.\n");
        return;
    }

    uint64_t total_bytes = 0U;
    uint64_t free_bytes = 0U;
    const esp_err_t info_error = esp_vfs_fat_info(STORAGE_MANAGER_SD_MOUNT_POINT,
                                                   &total_bytes, &free_bytes);
    ESP_LOGI(TAG, "SD capacity probe: result=%s total=%llu free=%llu",
             esp_err_to_name(info_error), (unsigned long long)total_bytes,
             (unsigned long long)free_bytes);
    ESP_LOGW(TAG, "Starting SD write diagnostic: creates temporary probe files/directories and the current telemetry date directory; removes only its own probe artifacts");
    terminal_console_printf("SD diagnostic: inspect current telemetry path and test create/write/read/delete.\n");
    terminal_console_printf("FAT info: %s total=%llu free=%llu bytes\n",
                   esp_err_to_name(info_error), (unsigned long long)total_bytes,
                   (unsigned long long)free_bytes);
    sd_diag_inspect_directory(STORAGE_MANAGER_SD_MOUNT_POINT);
    sd_diag_inspect_directory(sibos_path);
    sd_diag_inspect_directory(telemetry_path);
    sd_diag_inspect_directory(year_path);
    sd_diag_inspect_directory(month_path);
    sd_diag_inspect_directory(day_path);

    const bool root_write_ok = sd_diag_write_probe(STORAGE_MANAGER_SD_MOUNT_POINT, "root");
    const char *const directory_chain[] = {
        sibos_path, telemetry_path, year_path, month_path, day_path
    };
    const char *const directory_labels[] = {
        "SIBOS", "Telemetry", year, month, day
    };
    bool directory_chain_ok = true;
    for (size_t index = 0U;
         index < sizeof(directory_chain) / sizeof(directory_chain[0]); ++index) {
        errno = 0;
        const int mkdir_result = mkdir(directory_chain[index], 0775);
        const int mkdir_errno = mkdir_result == 0 ? 0 : errno;
        bool directory_ready = mkdir_result == 0;
        if (mkdir_result != 0 && mkdir_errno == EEXIST) {
            struct stat directory_info = {0};
            directory_ready = stat(directory_chain[index], &directory_info) == 0 &&
                              S_ISDIR(directory_info.st_mode);
        }
        ESP_LOGI(TAG,
                 "SD path create step: component=%s path='%s' mkdir=%d errno=%d (%s) ready=%s",
                 directory_labels[index], directory_chain[index], mkdir_result,
                 mkdir_errno, strerror(mkdir_errno), directory_ready ? "yes" : "no");
        if (!directory_ready) {
            directory_chain_ok = false;
            break;
        }
    }

    bool month_write_ok = false;
    if (directory_chain_ok) {
        month_write_ok = sd_diag_write_probe(month_path, "month");
    }
    if (directory_chain_ok) storage_manager_sd_stats_invalidate();

    storage_manager_sd_io_unlock();
    terminal_console_printf("SD write summary: root=%s directory-chain=%s month=%s\n",
                   root_write_ok ? "PASS" : "FAIL",
                   directory_chain_ok ? "PASS" : "FAIL",
                   month_write_ok ? "PASS" : "FAIL");
}

static void execute_sd_read_only_diagnostic(void)
{
    if (!sd_card_is_mounted()) {
        terminal_console_printf("SD Card: NOT MOUNTED; card diag did not mount it.\n");
        return;
    }

    const esp_err_t lock_error =
        storage_manager_sd_io_lock(pdMS_TO_TICKS(10000));
    if (lock_error != ESP_OK) {
        terminal_console_printf("SD diagnostic could not acquire the I/O lock: %s\n",
                       esp_err_to_name(lock_error));
        return;
    }

    time_t now = time(NULL);
    struct tm local_time = {0};
    if (now <= 0 || localtime_r(&now, &local_time) == NULL ||
        local_time.tm_year < 120 || local_time.tm_mon < 0 ||
        local_time.tm_mon > 11 || local_time.tm_mday < 1 ||
        local_time.tm_mday > 31) {
        storage_manager_sd_io_unlock();
        terminal_console_printf("SD read-only diagnostic needs a valid synchronized date.\n");
        return;
    }

    char relative_day_directory[96] = {0};
    const int path_length = snprintf(relative_day_directory,
                                     sizeof(relative_day_directory),
                                     "SIBOS/Telemetry/%04u/%02u/%02u",
                                     (unsigned)(local_time.tm_year + 1900),
                                     (unsigned)(local_time.tm_mon + 1),
                                     (unsigned)local_time.tm_mday);
    if (path_length < 0 || (size_t)path_length >= sizeof(relative_day_directory)) {
        storage_manager_sd_io_unlock();
        terminal_console_printf("SD read-only diagnostic date path was too long.\n");
        return;
    }

    uint64_t total_bytes = 0U;
    uint64_t free_bytes = 0U;
    const esp_err_t info_error = esp_vfs_fat_info(
        STORAGE_MANAGER_SD_MOUNT_POINT, &total_bytes, &free_bytes);
    ESP_LOGW(TAG,
             "Starting READ-ONLY SD diagnostic for %s; no create/write/delete/format/repair operations",
             relative_day_directory);
    ESP_LOGI(TAG, "SD diag capacity: result=%s total=%llu free=%llu",
             esp_err_to_name(info_error), (unsigned long long)total_bytes,
             (unsigned long long)free_bytes);
    terminal_console_printf("READ-ONLY SD diagnostic: %s\n", relative_day_directory);
    terminal_console_printf("FAT info: %s total=%llu free=%llu bytes\n",
                   esp_err_to_name(info_error),
                   (unsigned long long)total_bytes,
                   (unsigned long long)free_bytes);
    terminal_console_printf("Current telemetry directory listing:\n");

    sd_diag_list_directory(relative_day_directory);
    static const char *const files[] = {
        "electrical.csv", "environment.csv", "system.csv"
    };
    for (size_t file_index = 0U;
         file_index < sizeof(files) / sizeof(files[0]); ++file_index) {
        sd_diag_probe_file(relative_day_directory, files[file_index]);
    }

    storage_manager_sd_io_unlock();
    ESP_LOGI(TAG, "Read-only SD directory/file diagnostic completed");
    terminal_console_printf("Read-only diagnostic completed. No card contents were changed.\n");
}

#endif /* SIBOS_CFG_DEVICES_ENABLE_SD_CARD */

bool terminal_command_handle_storage(char **tokens, size_t token_count)
{
    if (tokens == NULL || token_count < 2U || strcasecmp(tokens[0], "card") != 0) {
        return false;
    }

    const bool format = strcasecmp(tokens[1], "format") == 0;
    const bool test = strcasecmp(tokens[1], "test") == 0;
    const bool diag = strcasecmp(tokens[1], "diag") == 0;
    if (!format && !test && !diag) return false;
    if (token_count != 2U) {
        terminal_console_printf("Usage: card %s\n", tokens[1]);
        return true;
    }
#if SIBOS_CFG_DEVICES_ENABLE_SD_CARD
    if (format) execute_sd_format();
    else if (test) execute_sd_write_diagnostic();
    else if (diag) execute_sd_read_only_diagnostic();
#else
    (void)format;
    (void)test;
    (void)diag;
    terminal_console_printf("SD-card support is not included in this build.\n");
#endif
    return true;
}

#else
bool terminal_command_handle_storage(char **tokens, size_t token_count)
{
    (void)tokens;
    (void)token_count;
    return false;
}
#endif /* SIBOS_CFG_TERMINAL_COMMAND_ENABLE */
