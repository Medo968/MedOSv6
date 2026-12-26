/**
 * MedOS v6 — Host-Side AOT Native Module Loader (IRAM)
 * ====================================================
 * Loads pre-compiled native ESP32 code blobs ("MNA1") uploaded wirelessly
 * via POST /api/exec_native into executable IRAM (MALLOC_CAP_EXEC), passes
 * the Ring 0 C API jump table, executes entry(&api), and frees IRAM on exit.
 *
 * Zero VM overhead -> 85-100% of native C/C++ speed for hot modules!
 */

#include "native_loader.h"
#include "kernel.h"
#include "driver/gpio.h"
#include "esp_heap_caps.h"
#include "esp_log.h"
#include <string.h>

static const char *TAG = "MedOS/Native";

static uint32_t crc32_calc(const uint8_t *data, size_t len) {
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; i++) {
        crc ^= data[i];
        for (int b = 0; b < 8; b++) {
            uint32_t mask = -(crc & 1u);
            crc = (crc >> 1) ^ (0xEDB88320u & mask);
        }
    }
    return ~crc;
}

/* ─── Ring 0 ABI thunks exposed to native modules ─── */
static int32_t api_pin_mode(int pin, int mode) {
    gpio_mode_t m = (mode != 0) ? GPIO_MODE_OUTPUT : GPIO_MODE_INPUT;
    syscall_args_t sc = { .id = SYSCALL_PIN_MODE, .arg0 = (uint32_t)pin, .arg1 = (uint32_t)m };
    return medos_syscall(&sc);
}

static int32_t api_pin_write(int pin, int level) {
    syscall_args_t sc = { .id = SYSCALL_PIN_WRITE, .arg0 = (uint32_t)pin, .arg1 = (uint32_t)level };
    return medos_syscall(&sc);
}

static int32_t api_pin_read(int pin) {
    syscall_args_t sc = { .id = SYSCALL_PIN_READ, .arg0 = (uint32_t)pin };
    return medos_syscall(&sc);
}

static int32_t api_pwm_set(int channel, int duty, int pin) {
    syscall_args_t sc = {
        .id = SYSCALL_PWM_SET,
        .arg0 = (uint32_t)channel,
        .arg1 = (uint32_t)duty,
        .arg2 = (uint32_t)pin,
    };
    return medos_syscall(&sc);
}

static void api_delay_ms(uint32_t ms) {
    syscall_args_t sc = { .id = SYSCALL_DELAY_MS, .arg0 = ms };
    medos_syscall(&sc);
}

static uint32_t api_millis(void) {
    syscall_args_t sc = { .id = SYSCALL_MILLIS };
    return (uint32_t)medos_syscall(&sc);
}

static uint32_t api_mem_free(void) {
    return medos_mem_free();
}

static int32_t api_fs_read(const char *path, char *buf, size_t max_len) {
    syscall_args_t sc = { .id = SYSCALL_FS_READ, .data_in = path, .data_out = buf, .data_len = max_len };
    return medos_syscall(&sc);
}

static int32_t api_fs_write(const char *path, const char *data, size_t len) {
    syscall_args_t sc = { .id = SYSCALL_FS_WRITE, .data_in = path, .data_out = (void *)data, .data_len = len };
    return medos_syscall(&sc);
}

static void api_log(const char *msg) {
    if (!msg) return;
    syscall_args_t sc = { .id = SYSCALL_LOG, .data_in = msg };
    medos_syscall(&sc);
}

static bool api_should_stop(void) {
    return medos_ring2_should_stop();
}

void medos_native_get_api(medos_native_api_t *out_api) {
    if (!out_api) return;
    out_api->version     = MEDOS_NATIVE_VERSION;
    out_api->pin_mode    = api_pin_mode;
    out_api->pin_write   = api_pin_write;
    out_api->pin_read    = api_pin_read;
    out_api->pwm_set     = api_pwm_set;
    out_api->delay_ms    = api_delay_ms;
    out_api->millis      = api_millis;
    out_api->mem_free    = api_mem_free;
    out_api->fs_read     = api_fs_read;
    out_api->fs_write    = api_fs_write;
    out_api->log         = api_log;
    out_api->should_stop = api_should_stop;
}

esp_err_t medos_native_exec_blob(const uint8_t *blob, size_t blob_len, int32_t *out_ret) {
    if (!blob || blob_len < sizeof(medos_native_hdr_t)) {
        return ESP_ERR_INVALID_ARG;
    }

    medos_native_hdr_t hdr;
    memcpy(&hdr, blob, sizeof(hdr));

    if (hdr.magic != MEDOS_NATIVE_MAGIC) {
        ESP_LOGE(TAG, "bad magic: 0x%08lx", (unsigned long)hdr.magic);
        return ESP_ERR_INVALID_ARG;
    }
    if (hdr.version != MEDOS_NATIVE_VERSION) {
        ESP_LOGE(TAG, "unsupported version: %u", hdr.version);
        return ESP_ERR_NOT_SUPPORTED;
    }
    if (hdr.code_size == 0 || hdr.code_size > MEDOS_NATIVE_MAX_SIZE) {
        ESP_LOGE(TAG, "invalid code_size: %lu", (unsigned long)hdr.code_size);
        return ESP_ERR_INVALID_SIZE;
    }
    if (hdr.entry_offset >= hdr.code_size || (hdr.entry_offset & 3u) != 0) {
        ESP_LOGE(TAG, "unaligned or out-of-range entry_offset: %lu", (unsigned long)hdr.entry_offset);
        return ESP_ERR_INVALID_ARG;
    }
    if (blob_len < sizeof(medos_native_hdr_t) + hdr.code_size) {
        ESP_LOGE(TAG, "truncated blob");
        return ESP_ERR_INVALID_SIZE;
    }

    const uint8_t *code_src = blob + sizeof(medos_native_hdr_t);
    uint32_t calc_crc = crc32_calc(code_src, hdr.code_size);
    if (calc_crc != hdr.crc32) {
        ESP_LOGE(TAG, "CRC mismatch: got 0x%08lx expected 0x%08lx",
                 (unsigned long)calc_crc, (unsigned long)hdr.crc32);
        return ESP_ERR_INVALID_CRC;
    }

    /* Word-aligned executable IRAM allocation (32-bit aligned for Xtensa) */
    size_t alloc_sz = (hdr.code_size + 3u) & ~3u;
    uint32_t *iram = (uint32_t *)heap_caps_malloc(alloc_sz, MALLOC_CAP_EXEC | MALLOC_CAP_32BIT);
    if (!iram) {
        ESP_LOGE(TAG, "IRAM alloc failed (%u bytes)", (unsigned)alloc_sz);
        return ESP_ERR_NO_MEM;
    }

    /* Copy using 32-bit word stores (required for Xtensa IRAM!) */
    size_t words = hdr.code_size / 4u;
    for (size_t i = 0; i < words; i++) {
        uint32_t w;
        memcpy(&w, code_src + (i * 4u), 4u);
        iram[i] = w;
    }
    size_t tail = hdr.code_size & 3u;
    if (tail > 0) {
        uint32_t w = 0;
        memcpy(&w, code_src + (words * 4u), tail);
        iram[words] = w;
    }

    medos_native_api_t api;
    medos_native_get_api(&api);

    medos_native_entry_t entry = (medos_native_entry_t)((uint8_t *)iram + hdr.entry_offset);
    ESP_LOGI(TAG, "executing native module (%lu B, entry+%lu)",
             (unsigned long)hdr.code_size, (unsigned long)hdr.entry_offset);

    int32_t ret = entry(&api);
    if (out_ret) *out_ret = ret;

    heap_caps_free(iram);
    return ESP_OK;
}
