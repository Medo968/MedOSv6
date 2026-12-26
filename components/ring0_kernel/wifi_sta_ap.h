#pragma once
#include <stddef.h>
#include <stdbool.h>
#include "esp_err.h"

void wifi_init_dual(const char *ap_ssid, const char *ap_pass,
                    const char *sta_ssid, const char *sta_pass);
void wifi_get_ip(char *ip_buffer, size_t len);
bool wifi_sta_connected(void);
esp_err_t wifi_set_sta_credentials(const char *ssid, const char *pass);
