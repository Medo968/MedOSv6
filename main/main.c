/**
 * MedOS v6 — Main Entry Point
 * Three-Ring Architecture (Low-RAM, Dual-OTA, AP+STA)
 */

#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "esp_log.h"
#include "kernel.h"
#include "web_ide.h"
#include "medo_interpreter.h"
#include "medomax_interpreter.h"

static const char *TAG = "MedOS/Main";

/* Register Ring 2 runtimes (both Medo DSL and Medo Max always enabled) */
static const ring2_runtime_ops_t medo_ops = {
    .init   = medo_interpreter_init,
    .exec   = medo_interpreter_exec,
    .deinit = medo_interpreter_deinit,
    .name   = "Medo DSL",
    .ext    = ".medo",
};

static const ring2_runtime_ops_t medomax_ops = {
    .init   = medomax_interpreter_init,
    .exec   = medomax_interpreter_exec,
    .deinit = medomax_interpreter_deinit,
    .name   = "Medo Max",
    .ext    = ".mmx",
};

void app_main(void) {
    ESP_LOGI(TAG, "MedOS v%s booting (AP+STA, dual-OTA, low-RAM)...", MEDOS_VERSION_STR);

    /* ── Ring 0: Kernel (owns NVS, SPIFFS, Wi-Fi AP+STA, terminal) ── */
    ESP_ERROR_CHECK(medos_kernel_init());

    /* ── Register Ring 2 runtimes ── */
    medos_ring2_register(RING2_RUNTIME_MEDO, &medo_ops);
    medos_ring2_register(RING2_RUNTIME_MEDO_MAX, &medomax_ops);

    /* ── Web IDE HTTP server (reuses Ring 0 Wi-Fi — no double init) ── */
    ESP_ERROR_CHECK(web_ide_start());

    /* ── Load Ring 1 builtins metadata ── */
    medos_load_ring1();

    /* ── Start default runtime ── */
    esp_err_t err = medos_ring2_start(RING2_RUNTIME_MEDO);
    if (err == ESP_OK) {
        medos_ring2_exec_main();
    } else {
        ESP_LOGW(TAG, "Medo DSL start failed, trying Medo Max...");
        if (medos_ring2_start(RING2_RUNTIME_MEDO_MAX) == ESP_OK) {
            medos_ring2_exec_main();
        }
    }

    ESP_LOGI(TAG, "MedOS v%s ready. Free heap: %lu B", MEDOS_VERSION_STR, (unsigned long)medos_mem_free());
    ESP_LOGI(TAG, "AP: medo_esp / 12345678  IDE: http://192.168.4.1");

    while (1) {
        medos_kernel_tick();
        vTaskDelay(pdMS_TO_TICKS(250));
    }
}
