idf_component_register(
    SRCS "web_ide.c" "mcp_server.c"
    INCLUDE_DIRS "."
    REQUIRES ring0_kernel ring2_medo esp_common mbedtls
    PRIV_REQUIRES esp_wifi esp_event nvs_flash esp_http_server lwip app_update
)
