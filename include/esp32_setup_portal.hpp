#pragma once

/**
 * Optional thin C++ wrapper around the C API (Arduino sketches).
 * Not required for ESP-IDF C projects.
 */

#include "esp32_setup_portal.h"

class Esp32SetupPortal {
public:
    bool begin() { return setup_portal_boot_begin() == ESP_OK; }

    bool shouldOpen() const { return setup_portal_should_open(); }

    setup_portal_reason_t reason() const { return setup_portal_get_reason(); }

    bool requestNextBoot(setup_portal_reason_t r = SETUP_PORTAL_REASON_REVOKE)
    {
        return setup_portal_request_next_boot(r) == ESP_OK;
    }

    void clearBootCountIfStable() { setup_portal_clear_boot_count_if_stable(); }

    esp_err_t run(const setup_portal_config_t &cfg) { return setup_portal_run(&cfg); }

    /** Convenience: default config + optional device address + timeout. */
    esp_err_t run(uint32_t timeoutMs = SETUP_PORTAL_DEFAULT_TIMEOUT_MS,
                  const char *deviceAddress = nullptr,
                  setup_portal_storage_t *storage = nullptr)
    {
        setup_portal_config_t cfg;
        setup_portal_config_init(&cfg);
        cfg.timeout_ms = timeoutMs;
        cfg.device_address = deviceAddress;
        if (storage) {
            cfg.storage = storage;
        }
        return setup_portal_run(&cfg);
    }
};
