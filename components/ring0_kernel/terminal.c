#include "terminal.h"
#include "kernel.h"
#include "ext_ram.h"
#include "medo_interpreter.h"
#include "esp_log.h"
#include "esp_system.h"
#include "wifi_sta_ap.h"
#include <string.h>
#include <stdio.h>
#include <stdarg.h>
#include <stdlib.h>

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

static const char *TAG = "MedOS/Terminal";

void terminal_init(void) {
    ESP_LOGI(TAG, "Terminal ready (shared 1KB ring buffer).");
}

void terminal_print(const char *fmt, ...) {
    char tmp[256];
    va_list args;
    va_start(args, fmt);
    vsnprintf(tmp, sizeof(tmp), fmt, args);
    va_end(args);
    medos_terminal_append(tmp);
}

void terminal_process_cmd(const char *cmd) {
    if (!cmd) return;
    char *cmd_copy = strdup(cmd);
    if (!cmd_copy) return;

    char *tokens[16];
    int argc = 0;
    char *tok = strtok(cmd_copy, " ");
    while (tok && argc < 16) { tokens[argc++] = tok; tok = strtok(NULL, " "); }

    if (argc == 0) { free(cmd_copy); return; }

    if (strcmp(tokens[0], "nano") == 0 || strcmp(tokens[0], "code") == 0) {
        if (argc < 2) terminal_print("Usage: %s <file>\n", tokens[0]);
        else terminal_edit_file(tokens[1]);
    } else if (strcmp(tokens[0], "cat") == 0) {
        if (argc < 2) terminal_print("Usage: cat <file>\n");
        else terminal_cat_file(tokens[1]);
    } else if (strcmp(tokens[0], "ls") == 0) {
        terminal_list_files();
    } else if (strcmp(tokens[0], "rm") == 0) {
        if (argc < 2) terminal_print("Usage: rm <file>\n");
        else terminal_remove_file(tokens[1]);
    } else if (strcmp(tokens[0], "mv") == 0) {
        if (argc < 3) terminal_print("Usage: mv <old> <new>\n");
        else terminal_move_file(tokens[1], tokens[2]);
    } else if (strcmp(tokens[0], "run") == 0) {
        if (argc < 2) terminal_print("Usage: run <file>\n");
        else terminal_run_file(tokens[1]);
    } else if (strcmp(tokens[0], "stop") == 0) {
        terminal_stop_runtime();
    } else if (strcmp(tokens[0], "clear") == 0) {
        terminal_clear();
    } else if (strcmp(tokens[0], "reboot") == 0) {
        terminal_reboot();
    } else if (strcmp(tokens[0], "free") == 0) {
        medos_sys_info_t info; memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        medos_syscall(&sc);
        terminal_print("Heap : %lu/%lu B used (free %lu, min %lu, maxblk %lu)\n",
                       (unsigned long)info.ram_used, (unsigned long)info.ram_total,
                       (unsigned long)info.ram_free, (unsigned long)info.ram_min_free,
                       (unsigned long)info.ram_largest_block);
        terminal_print("DRAM : %lu/%lu B used (free %lu)\n",
                       (unsigned long)info.dram_used, (unsigned long)info.dram_total,
                       (unsigned long)info.dram_free);
        terminal_print("SRAM : %lu/%lu B used (free %lu)\n",
                       (unsigned long)info.sram_used, (unsigned long)info.sram_total,
                       (unsigned long)info.sram_free);
        terminal_print("PSRAM: %lu/%lu B free | ext_ram: %s:%lu\n",
                       (unsigned long)info.psram_free, (unsigned long)info.psram_total,
                       ext_ram_mode_name(), (unsigned long)ext_ram_total_bytes());
    } else if (strcmp(tokens[0], "uptime") == 0) {
        medos_sys_info_t info; memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        medos_syscall(&sc);
        uint32_t s = info.uptime_ms / 1000u;
        terminal_print("up %lu:%02lu:%02lu (%lu ms)\n",
                       (unsigned long)(s / 3600u), (unsigned long)((s % 3600u) / 60u),
                       (unsigned long)(s % 60u), (unsigned long)info.uptime_ms);
    } else if (strcmp(tokens[0], "df") == 0) {
        medos_sys_info_t info; memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        medos_syscall(&sc);
        terminal_print("SPIFFS: %lu/%lu B used (free %lu B)\n",
                       (unsigned long)info.storage_used, (unsigned long)info.storage_total,
                       (unsigned long)info.storage_free);
        terminal_print("Flash : %lu B (%lu MB)\n",
                       (unsigned long)info.flash_size, (unsigned long)(info.flash_size / (1024u * 1024u)));
    } else if (strcmp(tokens[0], "sysinfo") == 0) {
        medos_sys_info_t info; memset(&info, 0, sizeof(info));
        syscall_args_t sc = { .id = SYSCALL_SYS_INFO, .data_out = &info, .data_len = sizeof(info) };
        medos_syscall(&sc);
        terminal_print("MedOS v%s | %lu cores @ %lu MHz | up %lu s\n",
                       MEDOS_VERSION_STR, (unsigned long)info.cores,
                       (unsigned long)info.cpu_mhz, (unsigned long)(info.uptime_ms / 1000u));
        terminal_print("DRAM free: %lu B | SRAM free: %lu B | SPIFFS free: %lu B\n",
                       (unsigned long)info.dram_free, (unsigned long)info.sram_free,
                       (unsigned long)info.storage_free);
        terminal_print("ext_ram  : %s (%lu B) | Flash: %lu B\n",
                       ext_ram_mode_name(), (unsigned long)ext_ram_total_bytes(),
                       (unsigned long)info.flash_size);
    } else if (strcmp(tokens[0], "wifi") == 0) {
        if (argc >= 3) {
            if (wifi_set_sta_credentials(tokens[1], tokens[2]) == ESP_OK)
                terminal_print("Saved STA Wi-Fi '%s'. Reboot to connect.\n", tokens[1]);
            else
                terminal_print("Failed to save Wi-Fi credentials.\n");
        } else {
            terminal_show_wifi();
        }
    } else {
        terminal_print("Unknown command: %s\n", tokens[0]);
    }
    free(cmd_copy);
}

void terminal_edit_file(const char *path) {
    terminal_print("Open '%s' in the editor panel.\n", path);
}

void terminal_cat_file(const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) { terminal_print("File not found: %s\n", path); return; }
    char chunk[256];
    size_t n;
    while ((n = fread(chunk, 1, sizeof(chunk) - 1, f)) > 0) {
        chunk[n] = '\0';
        medos_terminal_append(chunk);
    }
    medos_terminal_append("\n");
    fclose(f);
}

void terminal_list_files(void) {
    char json[512];
    if (medos_fs_list_json(json, sizeof(json)) == ESP_OK) {
        terminal_print("%s\n", json);
    }
}

void terminal_remove_file(const char *path) {
    if (medos_fs_delete(path) == ESP_OK) terminal_print("Deleted: %s\n", path);
    else terminal_print("Failed to delete: %s\n", path);
}

void terminal_move_file(const char *old_path, const char *new_path) {
    if (rename(old_path, new_path) == 0) {
        terminal_print("Moved: %s -> %s\n", old_path, new_path);
    } else {
        terminal_print("Failed to move: %s\n", old_path);
    }
}

void terminal_run_file(const char *path) {
    const char *ext = strrchr(path, '.');
    ring2_runtime_t rt = RING2_RUNTIME_NONE;
    if (ext) {
        if (strcmp(ext, ".medo") == 0) rt = RING2_RUNTIME_MEDO;
        else if (strcmp(ext, ".mmx") == 0) rt = RING2_RUNTIME_MEDO_MAX;
    }
    if (rt == RING2_RUNTIME_NONE) {
        terminal_print("Unsupported file type: %s\n", path);
        return;
    }

    char out[256];
    out[0] = '\0';

    /* Try compiled binary first: <path>.bin */
    char bin_path[MEDOS_MAX_PATH + 8];
    snprintf(bin_path, sizeof(bin_path), "%s.bin", path);
    if (rt == RING2_RUNTIME_MEDO && medos_fs_exists(bin_path)) {
        int32_t sz = medos_fs_size(bin_path);
        if (sz <= 0 || sz > MEDOS_MAX_FILE_SIZE) {
            terminal_print("Invalid binary size\n");
            return;
        }
        uint8_t *blob = (uint8_t *)medos_malloc((size_t)sz + 1, "run_compiled");
        if (!blob) { terminal_print("OOM\n"); return; }
        size_t blob_len = 0;
        if (medos_fs_read(bin_path, (char *)blob, (size_t)sz + 1, &blob_len) != ESP_OK) {
            terminal_print("Failed to read compiled binary\n");
            medos_free(blob);
            return;
        }
        medos_ring2_switch(rt);
        medo_interpreter_exec_compiled(blob, blob_len, out, sizeof(out));
        medos_free(blob);
        if (out[0]) terminal_print("%s\n", out);
        return;
    }

    /* Raw source path (Medo Max or fallback) */
    int32_t sz = medos_fs_size(path);
    if (sz <= 0 || sz > MEDOS_MAX_FILE_SIZE) {
        terminal_print("File not found or too large: %s\n", path);
        return;
    }
    char *code = (char *)medos_malloc((size_t)sz + 1, "run_src");
    if (!code) { terminal_print("OOM\n"); return; }
    size_t len = 0;
    if (medos_fs_read(path, code, (size_t)sz + 1, &len) != ESP_OK) {
        terminal_print("File read error: %s\n", path);
        medos_free(code);
        return;
    }
    medos_ring2_switch(rt);
    medos_ring2_exec(code, out, sizeof(out));
    medos_free(code);
    if (out[0]) terminal_print("%s\n", out);
}

void terminal_stop_runtime(void) {
    medos_ring2_stop();
    terminal_print("Runtime stopped\n");
}

void terminal_clear(void) {
    medos_terminal_clear();
}

void terminal_reboot(void) {
    terminal_print("Rebooting...\n");
    vTaskDelay(pdMS_TO_TICKS(300));
    esp_restart();
}

void terminal_show_wifi(void) {
    char ip[16];
    wifi_get_ip(ip, sizeof(ip));
#ifndef MEDOS_AP_SSID
#define MEDOS_AP_SSID "medo_esp"
#endif
    terminal_print("AP: %s @ 192.168.4.1\n", MEDOS_AP_SSID);
    terminal_print("STA: %s (%s)\n", ip, wifi_sta_connected() ? "connected" : "disconnected");
}
