# ESP-IDF component: ESP32-SetupPortal
# Also discoverable as a PlatformIO / Arduino library via library.json.

idf_component_register(
    SRCS
        "src/setup_portal_util.c"
        "src/setup_portal_boot_logic.c"
        "src/setup_portal_timeout.c"
        "src/setup_portal_storage_nvs.c"
        "src/setup_portal_wifistore.c"
        "src/setup_portal_options.c"
        "src/setup_portal_boot.c"
        "src/setup_portal.c"
        "src/setup_portal_arduino_hooks.c"
    INCLUDE_DIRS
        "include"
    REQUIRES
        nvs_flash
        esp_wifi
        esp_http_server
        esp_timer
        esp_event
        esp_netif
        lwip
        freertos
        log
        esp_system
)
