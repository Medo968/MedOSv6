idf_component_register(
    SRCS "kernel.c" "wifi_sta_ap.c" "terminal.c" "native_loader.c" "medo_mesh.c" "ext_ram.c" "mcp_registry.c" "robotics_core.c" "robotics_hw.c"
    INCLUDE_DIRS "."
    REQUIRES spi_flash nvs_flash esp_timer spiffs esp_wifi esp_event esp_netif lwip ring2_medo
    PRIV_REQUIRES driver esp_driver_gpio esp_driver_ledc esp_driver_uart esp_driver_pcnt esp_hw_support
)
