/**
 * MedOS v6 — Kernel Implementation
 * ==================================
 * Thread-safe allocator, single 1KB terminal ring buffer, flat-SPIFFS fixes,
 * cooperative script stop, and lazy peripheral initialization in syscalls.
 */

#include "kernel.h"
#include "wifi_sta_ap.h"
#include "terminal.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_heap_caps.h"
#include "esp_spiffs.h"
#include "esp_flash.h"
#include "esp_timer.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "freertos/semphr.h"
#include <string.h>
#include <stdio.h>
#include <stdlib.h>
#include <dirent.h>

#include "driver/i2c.h"
#include "driver/spi_master.h"
#include "driver/gpio.h"
#include "driver/ledc.h"
#include "driver/uart.h"
#include "esp_private/esp_clk.h"

static const char *TAG = "MedOS/Kernel";
static medos_kernel_t s_kernel = {0};
static const ring2_runtime_ops_t *s_runtime_ops[4] = { NULL };

static SemaphoreHandle_t s_mem_mutex  = NULL;
static SemaphoreHandle_t s_term_mutex = NULL;

/* Single shared 1KB terminal buffer (replaces two 4KB buffers in v4) */
static char   s_term_buf[MEDOS_TERM_BUF_SIZE];
static size_t s_term_len = 0;

/* Cooperative stop flag for running scripts */
static volatile bool s_stop_requested = false;

/* Lazy peripheral initialization state */
static bool s_ledc_timer_ready = false;
static uint8_t s_ledc_ch_mask  = 0;
static uint8_t s_i2c_ready_mask = 0;
static uint8_t s_uart_ready_mask = 0;

/* ─── Kernel Init ─── */
esp_err_t medos_kernel_init(void) {
    ESP_LOGI(TAG, "MedOS v%s booting...", MEDOS_VERSION_STR);
    memset(&s_kernel, 0, sizeof(s_kernel));

    s_mem_mutex  = xSemaphoreCreateMutex();
    s_term_mutex = xSemaphoreCreateMutex();
    if (!s_mem_mutex || !s_term_mutex) {
        ESP_LOGE(TAG, "Failed to create kernel mutexes");
        return ESP_ERR_NO_MEM;
    }

    esp_err_t err = medos_fs_mount();
    if (err != ESP_OK) {
        ESP_LOGE(TAG, "FS mount failed: %s", esp_err_to_name(err));
        return err;
    }

    char cnt_buf[16] = {0};
    size_t cnt_len = 0;
    if (medos_fs_exists("/boot.cnt")) {
        medos_fs_read("/boot.cnt", cnt_buf, sizeof(cnt_buf), &cnt_len);
        s_kernel.boot_count = (uint32_t)atoi(cnt_buf);
    }
    s_kernel.boot_count++;
    snprintf(cnt_buf, sizeof(cnt_buf), "%lu", (unsigned long)s_kernel.boot_count);
    medos_fs_write("/boot.cnt", cnt_buf, strlen(cnt_buf));

    ESP_LOGI(TAG, "Boot #%lu", (unsigned long)s_kernel.boot_count);

    /* Single authoritative Wi-Fi init (AP+STA, non-blocking).
     * Override defaults at build time with -DMEDOS_AP_SSID / -DMEDOS_AP_PASS. */
#ifndef MEDOS_AP_SSID
#define MEDOS_AP_SSID "medo_esp"
#endif
#ifndef MEDOS_AP_PASS
#define MEDOS_AP_PASS "12345678"
#endif
    wifi_init_dual(MEDOS_AP_SSID, MEDOS_AP_PASS, NULL, NULL);
    terminal_init();

    s_kernel.active_runtime = RING2_RUNTIME_NONE;
    s_kernel.initialized = true;
    ESP_LOGI(TAG, "Kernel init OK. Free heap: %lu B", (unsigned long)medos_mem_free());
    return ESP_OK;
}

void medos_kernel_tick(void) {
    if (!s_kernel.initialized) return;
    s_kernel.uptime_ms = (uint32_t)(esp_timer_get_time() / 1000ULL);
}

void medos_kernel_shutdown(void) {
    ESP_LOGI(TAG, "Kernel shutdown");
    medos_ring2_stop();
    medos_fs_unmount();
    s_kernel.initialized = false;
}

const medos_kernel_t *medos_kernel_state(void) {
    return &s_kernel;
}

/* ─── Thread-safe Shared Terminal Ring Buffer ─── */
void medos_terminal_append(const char *text) {
    if (!text || !text[0]) return;
    size_t len = strlen(text);
    if (s_term_mutex && xSemaphoreTake(s_term_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        size_t avail = sizeof(s_term_buf) - s_term_len - 1;
        if (len > avail) {
            /* Drop oldest bytes to keep most recent output */
            size_t drop = len - avail;
            if (drop >= s_term_len) {
                s_term_len = 0;
            } else {
                memmove(s_term_buf, s_term_buf + drop, s_term_len - drop);
                s_term_len -= drop;
            }
            avail = sizeof(s_term_buf) - s_term_len - 1;
        }
        size_t copy = len < avail ? len : avail;
        memcpy(s_term_buf + s_term_len, text, copy);
        s_term_len += copy;
        s_term_buf[s_term_len] = '\0';
        xSemaphoreGive(s_term_mutex);
    }
}

size_t medos_terminal_drain(char *out, size_t max_len) {
    if (!out || max_len == 0) return 0;
    size_t copied = 0;
    if (s_term_mutex && xSemaphoreTake(s_term_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        if (s_term_len > 0) {
            copied = s_term_len < (max_len - 1) ? s_term_len : (max_len - 1);
            memcpy(out, s_term_buf, copied);
            if (copied < s_term_len) {
                memmove(s_term_buf, s_term_buf + copied, s_term_len - copied);
                s_term_len -= copied;
                s_term_buf[s_term_len] = '\0';
            } else {
                s_term_len = 0;
                s_term_buf[0] = '\0';
            }
        }
        xSemaphoreGive(s_term_mutex);
    }
    out[copied] = '\0';
    return copied;
}

void medos_terminal_clear(void) {
    if (s_term_mutex && xSemaphoreTake(s_term_mutex, pdMS_TO_TICKS(50)) == pdTRUE) {
        s_term_len = 0;
        s_term_buf[0] = '\0';
        xSemaphoreGive(s_term_mutex);
    }
}

void medos_log_output(const char *text) {
    if (!text) return;
    ESP_LOGI("Ring2", "%s", text);
    medos_terminal_append(text);
    medos_terminal_append("\n");
}

/* ─── Cooperative Stop ─── */
void medos_ring2_request_stop(void) { s_stop_requested = true; }
void medos_ring2_clear_stop(void)   { s_stop_requested = false; }
bool medos_ring2_should_stop(void)  { return s_stop_requested; }

/* ─── Thread-safe Memory Manager ─── */
void *medos_malloc(size_t size, const char *tag) {
    if (size == 0) return NULL;
    void *ptr = heap_caps_malloc(size, MALLOC_CAP_8BIT);
    if (!ptr) {
        ESP_LOGE(TAG, "OOM: %zu B (tag=%s, free=%lu)",
                 size, tag ? tag : "?", (unsigned long)medos_mem_free());
        return NULL;
    }
    if (s_mem_mutex && xSemaphoreTake(s_mem_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        if (s_kernel.alloc_count < MEDOS_MAX_ALLOCS) {
            for (int i = 0; i < MEDOS_MAX_ALLOCS; i++) {
                if (!s_kernel.alloc_table[i]) {
                    s_kernel.alloc_table[i] = ptr;
                    s_kernel.alloc_sizes[i] = (uint32_t)size;
                    s_kernel.heap_used += (uint32_t)size;
                    s_kernel.alloc_count++;
                    xSemaphoreGive(s_mem_mutex);
                    return ptr;
                }
            }
        }
        xSemaphoreGive(s_mem_mutex);
        ESP_LOGW(TAG, "Alloc table full (%d), untracked alloc tag=%s",
                 MEDOS_MAX_ALLOCS, tag ? tag : "?");
    }
    return ptr;
}

void medos_free(void *ptr) {
    if (!ptr) return;
    if (s_mem_mutex && xSemaphoreTake(s_mem_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (int i = 0; i < MEDOS_MAX_ALLOCS; i++) {
            if (s_kernel.alloc_table[i] == ptr) {
                s_kernel.heap_used -= s_kernel.alloc_sizes[i];
                s_kernel.alloc_count--;
                s_kernel.alloc_table[i] = NULL;
                s_kernel.alloc_sizes[i] = 0;
                break;
            }
        }
        xSemaphoreGive(s_mem_mutex);
    }
    heap_caps_free(ptr);
}

void *medos_realloc(void *ptr, size_t new_size) {
    void *new_ptr = heap_caps_realloc(ptr, new_size, MALLOC_CAP_8BIT);
    if (!new_ptr) return NULL;
    if (s_mem_mutex && xSemaphoreTake(s_mem_mutex, pdMS_TO_TICKS(100)) == pdTRUE) {
        for (int i = 0; i < MEDOS_MAX_ALLOCS; i++) {
            if (s_kernel.alloc_table[i] == ptr) {
                s_kernel.heap_used -= s_kernel.alloc_sizes[i];
                s_kernel.heap_used += (uint32_t)new_size;
                s_kernel.alloc_sizes[i] = (uint32_t)new_size;
                s_kernel.alloc_table[i] = new_ptr;
                break;
            }
        }
        xSemaphoreGive(s_mem_mutex);
    }
    return new_ptr;
}

uint32_t medos_mem_used(void) { return s_kernel.heap_used; }
uint32_t medos_mem_free(void) { return (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT); }

/* ─── File System (SPIFFS flat-FS safe) ─── */
esp_err_t medos_fs_mount(void) {
    esp_vfs_spiffs_conf_t cfg = {
        .base_path = MEDOS_FS_MOUNT_POINT,
        .partition_label = MEDOS_FS_LABEL,
        .max_files = MEDOS_MAX_FILES,
        .format_if_mount_failed = true,
    };
    esp_err_t err = esp_vfs_spiffs_register(&cfg);
    if (err != ESP_OK) return err;
    size_t total = 0, used = 0;
    esp_spiffs_info(MEDOS_FS_LABEL, &total, &used);
    ESP_LOGI(TAG, "SPIFFS mounted: %zu/%zu B used", used, total);
    return ESP_OK;
}

esp_err_t medos_fs_unmount(void) {
    return esp_vfs_spiffs_unregister(MEDOS_FS_LABEL);
}

esp_err_t medos_fs_read(const char *path, char *buf, size_t buf_len, size_t *out_len) {
    if (!path || !buf || buf_len == 0) return ESP_ERR_INVALID_ARG;
    FILE *f = fopen(path, "rb");
    if (!f) return ESP_ERR_NOT_FOUND;
    size_t n = fread(buf, 1, buf_len - 1, f);
    buf[n] = '\0';
    if (out_len) *out_len = n;
    fclose(f);
    return ESP_OK;
}

esp_err_t medos_fs_write(const char *path, const char *buf, size_t len) {
    if (!path || (!buf && len > 0)) return ESP_ERR_INVALID_ARG;
    FILE *f = fopen(path, "wb");
    if (!f) return ESP_FAIL;
    size_t written = (len > 0) ? fwrite(buf, 1, len, f) : 0;
    fclose(f);
    return (written == len) ? ESP_OK : ESP_FAIL;
}

esp_err_t medos_fs_delete(const char *path) {
    if (!path) return ESP_ERR_INVALID_ARG;
    return remove(path) == 0 ? ESP_OK : ESP_FAIL;
}

bool medos_fs_exists(const char *path) {
    if (!path) return false;
    FILE *f = fopen(path, "rb");
    if (f) { fclose(f); return true; }
    return false;
}

int32_t medos_fs_size(const char *path) {
    if (!path) return -1;
    FILE *f = fopen(path, "rb");
    if (!f) return -1;
    fseek(f, 0, SEEK_END);
    int32_t sz = (int32_t)ftell(f);
    fclose(f);
    return sz;
}

esp_err_t medos_fs_list_json(char *out_json, size_t out_len) {
    if (!out_json || out_len < 4) return ESP_ERR_INVALID_ARG;
    size_t pos = 0;
    out_json[pos++] = '[';
    DIR *d = opendir(MEDOS_FS_MOUNT_POINT);
    if (!d) {
        out_json[pos++] = ']';
        out_json[pos] = '\0';
        return ESP_OK;
    }
    struct dirent *entry;
    bool first = true;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_type != DT_REG) continue;
        char full_path[MEDOS_MAX_PATH + 32];
        snprintf(full_path, sizeof(full_path), "/%.158s", entry->d_name);
        int32_t sz = medos_fs_size(full_path);
        int avail = (int)(out_len - pos - 2);
        if (avail <= 0) break;
        int n = snprintf(out_json + pos, (size_t)avail,
                         "%s{\"path\":\"%s\",\"size\":%ld}",
                         first ? "" : ",", full_path, (long)sz);
        if (n < 0 || n >= avail) break;
        pos += (size_t)n;
        first = false;
    }
    closedir(d);
    out_json[pos++] = ']';
    out_json[pos] = '\0';
    return ESP_OK;
}

/* ─── Ring 2 Lifecycle ─── */
void medos_ring2_register(ring2_runtime_t rt, const ring2_runtime_ops_t *ops) {
    if (rt >= 0 && rt < 4 && ops) {
        s_runtime_ops[rt] = ops;
        ESP_LOGI(TAG, "Registered runtime: %s", ops->name);
    }
}

esp_err_t medos_ring2_start(ring2_runtime_t rt) {
    if (s_kernel.active_runtime != RING2_RUNTIME_NONE) medos_ring2_stop();
    if (rt < 0 || rt >= 4 || !s_runtime_ops[rt] || !s_runtime_ops[rt]->init)
        return ESP_ERR_NOT_SUPPORTED;
    esp_err_t err = s_runtime_ops[rt]->init();
    if (err == ESP_OK) {
        s_kernel.active_runtime = rt;
        ESP_LOGI(TAG, "Started runtime: %s", s_runtime_ops[rt]->name);
    }
    return err;
}

esp_err_t medos_ring2_stop(void) {
    medos_ring2_request_stop();
    if (s_kernel.active_runtime == RING2_RUNTIME_NONE) return ESP_OK;
    int rt = s_kernel.active_runtime;
    if (s_runtime_ops[rt] && s_runtime_ops[rt]->deinit) s_runtime_ops[rt]->deinit();
    s_kernel.active_runtime = RING2_RUNTIME_NONE;
    return ESP_OK;
}

esp_err_t medos_ring2_switch(ring2_runtime_t rt) {
    medos_ring2_stop();
    return medos_ring2_start(rt);
}

esp_err_t medos_ring2_exec(const char *code, char *out_buf, size_t out_len) {
    if (s_kernel.active_runtime == RING2_RUNTIME_NONE) {
        if (out_buf && out_len) snprintf(out_buf, out_len, "[error] No runtime active");
        return ESP_ERR_INVALID_STATE;
    }
    int rt = s_kernel.active_runtime;
    if (!s_runtime_ops[rt] || !s_runtime_ops[rt]->exec) {
        if (out_buf && out_len) snprintf(out_buf, out_len, "[error] No exec function");
        return ESP_ERR_NOT_SUPPORTED;
    }
    medos_ring2_clear_stop();
    return s_runtime_ops[rt]->exec(code, out_buf, out_len);
}

esp_err_t medos_ring2_exec_main(void) {
    ring2_runtime_t rt = s_kernel.active_runtime;
    if (rt == RING2_RUNTIME_NONE || rt >= 4) return ESP_ERR_INVALID_STATE;
    const char *ext = s_runtime_ops[rt]->ext;
    char path[64];
    snprintf(path, sizeof(path), "/main%s", ext);
    if (!medos_fs_exists(path)) return ESP_ERR_NOT_FOUND;

    int32_t sz = medos_fs_size(path);
    if (sz <= 0 || sz > MEDOS_MAX_FILE_SIZE) return ESP_ERR_INVALID_SIZE;

    char *code = (char *)medos_malloc((size_t)sz + 1, "exec_main");
    if (!code) return ESP_ERR_NO_MEM;
    size_t len = 0;
    esp_err_t err = medos_fs_read(path, code, (size_t)sz + 1, &len);
    if (err != ESP_OK) { medos_free(code); return err; }

    char out[256];
    err = medos_ring2_exec(code, out, sizeof(out));
    if (out[0]) medos_log_output(out);
    medos_free(code);
    return err;
}

const char *medos_ring2_name(ring2_runtime_t rt) {
    if (rt < 0 || rt >= 4 || !s_runtime_ops[rt]) return "Unknown";
    return s_runtime_ops[rt]->name;
}

/* Flat-FS aware Ring 1 listing */
esp_err_t medos_load_ring1(void) {
    DIR *d = opendir(MEDOS_FS_MOUNT_POINT);
    if (!d) return ESP_OK;
    struct dirent *entry;
    int count = 0;
    while ((entry = readdir(d)) != NULL) {
        if (entry->d_type == DT_REG && strncmp(entry->d_name, "ring1_", 6) == 0) {
            count++;
            ESP_LOGI(TAG, "Ring1 driver found: /%s", entry->d_name);
        }
    }
    closedir(d);
    ESP_LOGI(TAG, "Ring1 scan done (%d driver files)", count);
    return ESP_OK;
}

/* ─── Lazy Peripheral Helpers ─── */
static esp_err_t ensure_ledc_channel(ledc_channel_t ch, int gpio_num) {
    if (!s_ledc_timer_ready) {
        ledc_timer_config_t timer_cfg = {
            .speed_mode       = LEDC_LOW_SPEED_MODE,
            .duty_resolution  = LEDC_TIMER_8_BIT,
            .timer_num        = LEDC_TIMER_0,
            .freq_hz          = 5000,
            .clk_cfg          = LEDC_AUTO_CLK,
        };
        esp_err_t err = ledc_timer_config(&timer_cfg);
        if (err != ESP_OK) return err;
        s_ledc_timer_ready = true;
    }
    if ((uint8_t)ch < 8 && !(s_ledc_ch_mask & (1U << ch))) {
        ledc_channel_config_t ch_cfg = {
            .speed_mode = LEDC_LOW_SPEED_MODE,
            .channel    = ch,
            .timer_sel  = LEDC_TIMER_0,
            .intr_type  = LEDC_INTR_DISABLE,
            .gpio_num   = gpio_num,
            .duty       = 0,
            .hpoint     = 0,
        };
        esp_err_t err = ledc_channel_config(&ch_cfg);
        if (err != ESP_OK) return err;
        s_ledc_ch_mask |= (1U << ch);
    }
    return ESP_OK;
}

static esp_err_t ensure_i2c_port(i2c_port_t port) {
    if (port < 0 || port >= I2C_NUM_MAX) return ESP_ERR_INVALID_ARG;
    if (!(s_i2c_ready_mask & (1U << port))) {
        i2c_config_t conf = {
            .mode = I2C_MODE_MASTER,
            .sda_io_num = (port == I2C_NUM_0) ? 21 : 33,
            .scl_io_num = (port == I2C_NUM_0) ? 22 : 32,
            .sda_pullup_en = GPIO_PULLUP_ENABLE,
            .scl_pullup_en = GPIO_PULLUP_ENABLE,
            .master.clk_speed = 100000,
        };
        esp_err_t err = i2c_param_config(port, &conf);
        if (err != ESP_OK) return err;
        err = i2c_driver_install(port, conf.mode, 0, 0, 0);
        if (err != ESP_OK) return err;
        s_i2c_ready_mask |= (1U << port);
    }
    return ESP_OK;
}

static esp_err_t ensure_uart_port(uart_port_t port) {
    if (port < 0 || port >= UART_NUM_MAX) return ESP_ERR_INVALID_ARG;
    if (!(s_uart_ready_mask & (1U << port))) {
        if (!uart_is_driver_installed(port)) {
            uart_config_t cfg = {
                .baud_rate = 115200,
                .data_bits = UART_DATA_8_BITS,
                .parity    = UART_PARITY_DISABLE,
                .stop_bits = UART_STOP_BITS_1,
                .flow_ctrl = UART_HW_FLOWCTRL_DISABLE,
            };
            uart_param_config(port, &cfg);
            esp_err_t err = uart_driver_install(port, 512, 0, 0, NULL, 0);
            if (err != ESP_OK) return err;
        }
        s_uart_ready_mask |= (1U << port);
    }
    return ESP_OK;
}

/* ═══ SYSCALL GATE ═══ */
int32_t medos_syscall(syscall_args_t *args) {
    if (!args) return -1;

    switch (args->id) {

        /* ── GPIO ── */
        case SYSCALL_PIN_MODE: {
            gpio_config_t cfg = {
                .pin_bit_mask = (1ULL << args->arg0),
                .mode = (gpio_mode_t)args->arg1,
                .pull_up_en = GPIO_PULLUP_DISABLE,
                .pull_down_en = GPIO_PULLDOWN_DISABLE,
                .intr_type = GPIO_INTR_DISABLE,
            };
            return gpio_config(&cfg) == ESP_OK ? 0 : -1;
        }
        case SYSCALL_PIN_WRITE:
            return gpio_set_level((gpio_num_t)args->arg0, args->arg1) == ESP_OK ? 0 : -1;
        case SYSCALL_PIN_READ:
            return gpio_get_level((gpio_num_t)args->arg0);

        /* ── PWM (lazy init) ── */
        case SYSCALL_PWM_SET: {
            ledc_channel_t ch = (ledc_channel_t)args->arg0;
            uint32_t duty = args->arg1;
            int gpio = (args->arg2 > 0) ? (int)args->arg2 : (int)ch;
            if (ensure_ledc_channel(ch, gpio) != ESP_OK) return -1;
            ledc_set_duty(LEDC_LOW_SPEED_MODE, ch, duty);
            ledc_update_duty(LEDC_LOW_SPEED_MODE, ch);
            return 0;
        }

        /* ── Time (interruptible by cooperative stop) ── */
        case SYSCALL_DELAY_MS: {
            uint32_t rem = args->arg0;
            while (rem > 0 && !s_stop_requested) {
                uint32_t step = rem > 25 ? 25 : rem;
                vTaskDelay(pdMS_TO_TICKS(step));
                rem -= step;
            }
            return 0;
        }
        case SYSCALL_MILLIS:
            return (int32_t)(esp_timer_get_time() / 1000ULL);

        /* ── Memory / CPU info ── */
        case SYSCALL_MEM_INFO: {
            if (args->data_out && args->data_len >= 8) {
                uint32_t *out = (uint32_t *)args->data_out;
                out[0] = medos_mem_used();
                out[1] = medos_mem_free();
            }
            return 0;
        }
        case SYSCALL_CPU_INFO: {
            if (args->data_out && args->data_len >= 8) {
                uint32_t *out = (uint32_t *)args->data_out;
                out[0] = esp_clk_cpu_freq() / 1000000U;
                out[1] = portNUM_PROCESSORS;
            }
            return 0;
        }
        case SYSCALL_SYS_INFO: {
            if (args->data_out && args->data_len >= sizeof(medos_sys_info_t)) {
                medos_sys_info_t *info = (medos_sys_info_t *)args->data_out;
                memset(info, 0, sizeof(*info));
                info->cpu_mhz           = esp_clk_cpu_freq() / 1000000U;
                info->cores             = portNUM_PROCESSORS;
                info->uptime_ms         = (uint32_t)(esp_timer_get_time() / 1000ULL);
                info->ram_used          = medos_mem_used();
                info->ram_free          = medos_mem_free();
                info->ram_total         = info->ram_used + info->ram_free;
                info->ram_min_free      = esp_get_minimum_free_heap_size();
                info->ram_largest_block = (uint32_t)heap_caps_get_largest_free_block(MALLOC_CAP_DEFAULT);
                info->dram_free         = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
                info->dram_total        = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_8BIT | MALLOC_CAP_INTERNAL);
                info->dram_used         = (info->dram_total > info->dram_free) ? (info->dram_total - info->dram_free) : 0;
                info->sram_free         = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_INTERNAL);
                info->sram_total        = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_INTERNAL);
                info->sram_used         = (info->sram_total > info->sram_free) ? (info->sram_total - info->sram_free) : 0;
                info->psram_free        = (uint32_t)heap_caps_get_free_size(MALLOC_CAP_SPIRAM);
                info->psram_total       = (uint32_t)heap_caps_get_total_size(MALLOC_CAP_SPIRAM);
                size_t fs_total = 0, fs_used = 0;
                if (esp_spiffs_info(MEDOS_FS_LABEL, &fs_total, &fs_used) == ESP_OK) {
                    info->storage_total = (uint32_t)fs_total;
                    info->storage_used  = (uint32_t)fs_used;
                    info->storage_free  = (fs_total > fs_used) ? (uint32_t)(fs_total - fs_used) : 0;
                }
                uint32_t flash_sz = 0;
                if (esp_flash_get_size(NULL, &flash_sz) == ESP_OK) {
                    info->flash_size = flash_sz;
                }
                return 0;
            }
            return -1;
        }

        /* ── File System ── */
        case SYSCALL_FS_READ: {
            if (!args->data_in || !args->data_out) return -1;
            size_t out_len = 0;
            esp_err_t err = medos_fs_read((const char *)args->data_in, (char *)args->data_out, args->data_len, &out_len);
            return err == ESP_OK ? (int32_t)out_len : -1;
        }
        case SYSCALL_FS_WRITE: {
            if (!args->data_in || !args->data_out) return -1;
            esp_err_t err = medos_fs_write((const char *)args->data_in, (const char *)args->data_out, args->data_len);
            return err == ESP_OK ? 0 : -1;
        }

        /* ── UART (lazy init) ── */
        case SYSCALL_UART_WRITE: {
            if (!args->data_in) return -1;
            if (ensure_uart_port((uart_port_t)args->arg0) != ESP_OK) return -1;
            return uart_write_bytes((uart_port_t)args->arg0, args->data_in, args->data_len);
        }
        case SYSCALL_UART_READ: {
            if (!args->data_out) return -1;
            if (ensure_uart_port((uart_port_t)args->arg0) != ESP_OK) return -1;
            return uart_read_bytes((uart_port_t)args->arg0, args->data_out, args->data_len, pdMS_TO_TICKS(args->arg1));
        }

        /* ── I2C (lazy init) ── */
        case SYSCALL_I2C_WRITE: {
            if (!args->data_in) return -1;
            i2c_port_t port = (i2c_port_t)args->arg1;
            if (ensure_i2c_port(port) != ESP_OK) return -1;
            i2c_cmd_handle_t cmd = i2c_cmd_link_create();
            i2c_master_start(cmd);
            i2c_master_write_byte(cmd, (args->arg0 << 1) | I2C_MASTER_WRITE, true);
            i2c_master_write(cmd, (const uint8_t *)args->data_in, args->data_len, true);
            i2c_master_stop(cmd);
            esp_err_t err = i2c_master_cmd_begin(port, cmd, pdMS_TO_TICKS(1000));
            i2c_cmd_link_delete(cmd);
            return err == ESP_OK ? 0 : -1;
        }
        case SYSCALL_I2C_READ: {
            if (!args->data_out) return -1;
            i2c_port_t port = (i2c_port_t)args->arg1;
            if (ensure_i2c_port(port) != ESP_OK) return -1;
            i2c_cmd_handle_t cmd = i2c_cmd_link_create();
            i2c_master_start(cmd);
            i2c_master_write_byte(cmd, (args->arg0 << 1) | I2C_MASTER_READ, true);
            i2c_master_read(cmd, (uint8_t *)args->data_out, args->arg2, I2C_MASTER_LAST_NACK);
            i2c_master_stop(cmd);
            esp_err_t err = i2c_master_cmd_begin(port, cmd, pdMS_TO_TICKS(1000));
            i2c_cmd_link_delete(cmd);
            return err == ESP_OK ? (int32_t)args->arg2 : -1;
        }

        /* ── SPI ── */
        case SYSCALL_SPI_TRANSFER: {
            if (!args->data_in || !args->data_out) return -1;
            spi_transaction_t trans = {
                .length = args->data_len * 8,
                .tx_buffer = args->data_in,
                .rx_buffer = args->data_out,
            };
            esp_err_t err = spi_device_polling_transmit((spi_device_handle_t)args->arg1, &trans);
            return err == ESP_OK ? (int32_t)args->data_len : -1;
        }

        /* ── Log (prints to serial AND Web IDE terminal) ── */
        case SYSCALL_LOG:
            if (args->data_in) medos_log_output((const char *)args->data_in);
            return 0;

        default:
            ESP_LOGW(TAG, "Unknown syscall: 0x%02X", (unsigned)args->id);
            return -1;
    }
}
