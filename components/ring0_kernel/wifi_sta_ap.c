/**
 * MedOS v6 — Single Authoritative Wi-Fi Manager (AP+STA)
 * =======================================================
 * Fixes the v4 double-init boot-loop crash.
 * Event-driven, non-blocking STA reconnect, optional NVS credentials.
 */

#include "wifi_sta_ap.h"
#include "esp_wifi.h"
#include "esp_event.h"
#include "esp_log.h"
#include "esp_netif.h"
#include "nvs_flash.h"
#include "nvs.h"
#include <string.h>
#include <stdio.h>

static const char *TAG = "MedOS/WiFi";
static char s_sta_ip[16] = "0.0.0.0";
static bool s_sta_connected = false;
static bool s_wifi_initialized = false;
static uint8_t s_retry_count = 0;

static void wifi_event_handler(void *arg, esp_event_base_t base, int32_t id, void *data) {
    if (base == WIFI_EVENT) {
        if (id == WIFI_EVENT_AP_STACONNECTED) {
            wifi_event_ap_staconnected_t *e = (wifi_event_ap_staconnected_t *)data;
            ESP_LOGI(TAG, "AP client connected (AID=%d)", e->aid);
        } else if (id == WIFI_EVENT_STA_START) {
            esp_wifi_connect();
        } else if (id == WIFI_EVENT_STA_DISCONNECTED) {
            s_sta_connected = false;
            strcpy(s_sta_ip, "0.0.0.0");
            if (s_retry_count < 5) {
                s_retry_count++;
                esp_wifi_connect();
            }
        }
    } else if (base == IP_EVENT && id == IP_EVENT_STA_GOT_IP) {
        ip_event_got_ip_t *e = (ip_event_got_ip_t *)data;
        snprintf(s_sta_ip, sizeof(s_sta_ip), IPSTR, IP2STR(&e->ip_info.ip));
        s_sta_connected = true;
        s_retry_count = 0;
        ESP_LOGI(TAG, "STA got IP: %s", s_sta_ip);
    }
}

void wifi_init_dual(const char *ap_ssid, const char *ap_pass,
                    const char *sta_ssid, const char *sta_pass) {
    if (s_wifi_initialized) return;

    esp_err_t nvs_err = nvs_flash_init();
    if (nvs_err == ESP_ERR_NVS_NO_FREE_PAGES || nvs_err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        nvs_err = nvs_flash_init();
    }
    ESP_ERROR_CHECK(nvs_err);
    ESP_ERROR_CHECK(esp_netif_init());
    ESP_ERROR_CHECK(esp_event_loop_create_default());

    esp_netif_create_default_wifi_ap();
    esp_netif_create_default_wifi_sta();

    wifi_init_config_t cfg = WIFI_INIT_CONFIG_DEFAULT();
    ESP_ERROR_CHECK(esp_wifi_init(&cfg));

    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        WIFI_EVENT, ESP_EVENT_ANY_ID, &wifi_event_handler, NULL, NULL));
    ESP_ERROR_CHECK(esp_event_handler_instance_register(
        IP_EVENT, IP_EVENT_STA_GOT_IP, &wifi_event_handler, NULL, NULL));

    /* Load optional STA credentials from NVS */
    char nvs_ssid[33] = {0};
    char nvs_pass[65] = {0};
    nvs_handle_t nvs;
    if (nvs_open("wifi", NVS_READONLY, &nvs) == ESP_OK) {
        size_t slen = sizeof(nvs_ssid);
        size_t plen = sizeof(nvs_pass);
        nvs_get_str(nvs, "ssid", nvs_ssid, &slen);
        nvs_get_str(nvs, "pass", nvs_pass, &plen);
        nvs_close(nvs);
    }

    const char *use_sta_ssid = (nvs_ssid[0]) ? nvs_ssid : sta_ssid;
    const char *use_sta_pass = (nvs_ssid[0]) ? nvs_pass : sta_pass;
    bool has_sta = (use_sta_ssid && use_sta_ssid[0] != '\0');

    ESP_ERROR_CHECK(esp_wifi_set_mode(has_sta ? WIFI_MODE_APSTA : WIFI_MODE_AP));

    wifi_config_t ap_cfg = { 0 };
    strncpy((char *)ap_cfg.ap.ssid, ap_ssid, sizeof(ap_cfg.ap.ssid) - 1);
    ap_cfg.ap.ssid_len = (uint8_t)strlen((const char *)ap_cfg.ap.ssid);
    strncpy((char *)ap_cfg.ap.password, ap_pass, sizeof(ap_cfg.ap.password) - 1);
    ap_cfg.ap.channel = 6;
    ap_cfg.ap.max_connection = 4;
    ap_cfg.ap.authmode = (ap_pass && strlen(ap_pass) >= 8) ? WIFI_AUTH_WPA2_PSK : WIFI_AUTH_OPEN;
    ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_AP, &ap_cfg));

    if (has_sta) {
        wifi_config_t sta_cfg = { 0 };
        strncpy((char *)sta_cfg.sta.ssid, use_sta_ssid, sizeof(sta_cfg.sta.ssid) - 1);
        if (use_sta_pass) {
            strncpy((char *)sta_cfg.sta.password, use_sta_pass, sizeof(sta_cfg.sta.password) - 1);
        }
        ESP_ERROR_CHECK(esp_wifi_set_config(WIFI_IF_STA, &sta_cfg));
    }

    ESP_ERROR_CHECK(esp_wifi_start());
    s_wifi_initialized = true;

    ESP_LOGI(TAG, "AP started: %s @ 192.168.4.1", ap_ssid);
    if (has_sta) {
        ESP_LOGI(TAG, "STA connecting to: %s", use_sta_ssid);
    }
}

void wifi_get_ip(char *ip_buffer, size_t len) {
    if (!ip_buffer || len == 0) return;
    strncpy(ip_buffer, s_sta_ip, len - 1);
    ip_buffer[len - 1] = '\0';
}

bool wifi_sta_connected(void) {
    return s_sta_connected;
}

esp_err_t wifi_set_sta_credentials(const char *ssid, const char *pass) {
    if (!ssid || !ssid[0]) return ESP_ERR_INVALID_ARG;
    nvs_handle_t nvs;
    esp_err_t err = nvs_open("wifi", NVS_READWRITE, &nvs);
    if (err != ESP_OK) return err;
    nvs_set_str(nvs, "ssid", ssid);
    nvs_set_str(nvs, "pass", pass ? pass : "");
    nvs_commit(nvs);
    nvs_close(nvs);
    return ESP_OK;
}
