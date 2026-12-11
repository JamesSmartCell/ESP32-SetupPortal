#include <Arduino.h>
#include <WiFi.h>

#include "esp32_setup_portal.hpp"

Esp32SetupPortal portal;

void setup()
{
    Serial.begin(115200);
    delay(500);
    Serial.println("arduino_basic: ESP32-SetupPortal");

    if (!portal.begin()) {
        Serial.println("portal boot begin failed");
        return;
    }

    if (!portal.shouldOpen()) {
        Serial.println("forcing portal for demo");
        portal.requestNextBoot(SETUP_PORTAL_REASON_REVOKE);
    }

    setup_portal_field_t fields[3];
    size_t nfields = 0;
#if SETUP_PORTAL_ENABLE_MQTT_FIELDS
    setup_portal_fields_mqtt(&fields[nfields], true);
    nfields += 3;
#endif

    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "Arduino Basic";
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
    cfg.restart_on_done = false;
#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    /* Web3E WifiStore-compatible backend: EEPROM 33..827 (KeyID 0-32 untouched).
     * Use setup_portal_storage_nvs_get() instead on devices without Web3E. */
    cfg.storage = setup_portal_storage_web3e_eeprom_get();
    cfg.subtitle = "Offline Wi-Fi reconfiguration (KeyID preserved)";
#endif

    Serial.printf("starting portal (scan=%d mqtt=%d dhcp114=%d multi=%d)\n", SETUP_PORTAL_ENABLE_WIFI_SCAN,
                  SETUP_PORTAL_ENABLE_MQTT_FIELDS, SETUP_PORTAL_DHCP_CAPTIVE_URI,
                  SETUP_PORTAL_ENABLE_MULTI_NETWORK);
    portal.run(cfg);
    Serial.println("portal finished");

    uint8_t bits = 0;
    bool valid = false;
    (void)portal.options(&bits, &valid, cfg.storage);
    Serial.printf("options byte=0x%02X stored=%d\n", bits, valid ? 1 : 0);

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    /* Read the list back (SSIDs only — never print passwords). */
    setup_portal_wifi_cred_t nets[SETUP_PORTAL_MAX_NETWORKS];
    int n = portal.networks(nets, SETUP_PORTAL_MAX_NETWORKS, cfg.storage);
    for (int i = 0; i < n; ++i) {
        Serial.printf("saved network %d: %s\n", i + 1, nets[i].ssid);
    }
    memset(nets, 0, sizeof(nets));
#endif
}

void loop()
{
    portal.clearBootCountIfStable();
    delay(1000);
}
