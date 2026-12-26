#include "builtins.h"
#include "kernel.h"
#include "esp_log.h"

static const char *TAG = "Ring1/Builtins";

void builtins_register_all(void) {
    ESP_LOGI(TAG, "Registering builtins...");
    // Builtins are loaded from /ring1/*.medo files
}