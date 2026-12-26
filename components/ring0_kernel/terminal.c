#include "terminal.h"
#include "kernel.h"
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
    terminal_print("AP: medo_esp / 12345678 @ 192.168.4.1\n");
    terminal_print("STA: %s (%s)\n", ip, wifi_sta_connected() ? "connected" : "disconnected");
}
