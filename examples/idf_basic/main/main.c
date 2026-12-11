#include <stdio.h>
#include <string.h>

#include "esp32_setup_portal.h"
#include "esp_log.h"
#include "nvs_flash.h"

static const char *TAG = "idf_basic";

void app_main(void)
{
    ESP_ERROR_CHECK(nvs_flash_init());
    ESP_ERROR_CHECK(setup_portal_boot_begin());

    if (!setup_portal_should_open()) {
        ESP_LOGI(TAG, "No portal request — demo forces portal once");
        ESP_ERROR_CHECK(setup_portal_request_next_boot(SETUP_PORTAL_REASON_REVOKE));
    }

    setup_portal_field_t fields[3];
    size_t nfields = 0;
#if SETUP_PORTAL_ENABLE_MQTT_FIELDS
    setup_portal_fields_mqtt(&fields[nfields], true);
    nfields += 3;
#endif

    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "IDF Basic";
    cfg.device_address = "0xAbcDef0123456789AbcDef0123456789AbcDef01";
    cfg.timeout_ms = SETUP_PORTAL_DEFAULT_TIMEOUT_MS;
    cfg.fields = nfields ? fields : NULL;
    cfg.field_count = nfields;

    /* Firmware-supplied option checkboxes: bit i of one stored byte = options[i]. */
    static const setup_portal_option_t options[] = {
        {"Send anonymous diagnostics (connection and crash reports) to help improve this firmware", true},
        {"Example option 2 (unticked by default)", false},
    };
    cfg.options = options;
    cfg.option_count = sizeof(options) / sizeof(options[0]);
    cfg.restart_on_done = false; /* demo: return instead of reboot */
#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    cfg.subtitle = "Offline Wi-Fi reconfiguration";
#endif

    ESP_LOGI(TAG, "Starting setup portal (scan=%d mqtt=%d dhcp114=%d)", SETUP_PORTAL_ENABLE_WIFI_SCAN,
             SETUP_PORTAL_ENABLE_MQTT_FIELDS, SETUP_PORTAL_DHCP_CAPTIVE_URI);
    ESP_ERROR_CHECK(setup_portal_run(&cfg));
    ESP_LOGI(TAG, "Portal finished");

    uint8_t bits = 0;
    bool valid = false;
    (void)setup_portal_get_options(cfg.storage, &bits, &valid);
    ESP_LOGI(TAG, "options byte=0x%02X stored=%d", bits, valid ? 1 : 0);

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    setup_portal_wifi_cred_t nets[SETUP_PORTAL_MAX_NETWORKS];
    int n = setup_portal_get_networks(NULL, nets, SETUP_PORTAL_MAX_NETWORKS);
    for (int i = 0; i < n; ++i) {
        ESP_LOGI(TAG, "saved network %d: %s", i + 1, nets[i].ssid); /* SSID only */
    }
    memset(nets, 0, sizeof(nets));
#endif
}
