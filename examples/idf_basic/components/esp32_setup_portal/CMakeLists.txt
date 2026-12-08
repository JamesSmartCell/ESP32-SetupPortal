# Local component wrapper so REQUIRES is stable regardless of clone folder name.
# components/esp32_setup_portal -> idf_basic -> examples -> repo root
set(SETUP_PORTAL_ROOT "${CMAKE_CURRENT_LIST_DIR}/../../../..")

idf_component_register(
    SRCS
        "${SETUP_PORTAL_ROOT}/src/setup_portal_util.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_boot_logic.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_timeout.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_storage_nvs.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_wifistore.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_options.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_boot.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal.c"
        "${SETUP_PORTAL_ROOT}/src/setup_portal_arduino_hooks.c"
    INCLUDE_DIRS
        "${SETUP_PORTAL_ROOT}/include"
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
