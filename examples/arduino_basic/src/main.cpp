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

    setup_portal_field_t fields[4];
    fields[0] = *setup_portal_field_diag_consent();
    setup_portal_fields_mqtt(&fields[1], true);

    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "Arduino Basic";
    cfg.device_address = "0xAbcDef0123456789AbcDef0123456789AbcDef01";
    cfg.timeout_ms = SETUP_PORTAL_DEFAULT_TIMEOUT_MS;
    cfg.fields = fields;
    cfg.field_count = 4;
    cfg.restart_on_done = false;

    Serial.println("starting portal");
    portal.run(cfg);
    Serial.println("portal finished");
}

void loop()
{
    portal.clearBootCountIfStable();
    delay(1000);
}
