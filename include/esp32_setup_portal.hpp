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

    /** Address shown in the "Device Address" box (app derives it from its key). */
    void setDeviceAddress(const char *address) { deviceAddress_ = address; }

    esp_err_t run(const setup_portal_config_t &cfg)
    {
        setup_portal_config_t c = cfg;
        if (!c.device_address) {
            c.device_address = deviceAddress_;
        }
        return setup_portal_run(&c);
    }

    /** Convenience: default config + optional device address + timeout. */
    esp_err_t run(uint32_t timeoutMs = SETUP_PORTAL_DEFAULT_TIMEOUT_MS,
                  const char *deviceAddress = nullptr,
                  setup_portal_storage_t *storage = nullptr)
    {
        setup_portal_config_t cfg;
        setup_portal_config_init(&cfg);
        cfg.timeout_ms = timeoutMs;
        cfg.device_address = deviceAddress ? deviceAddress : deviceAddress_;
        if (storage) {
            cfg.storage = storage;
        }
        return setup_portal_run(&cfg);
    }

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    /** Saved networks in connect order (passwords included — never print them). */
    int networks(setup_portal_wifi_cred_t *out, int max, setup_portal_storage_t *storage = nullptr) const
    {
        return setup_portal_get_networks(storage, out, max);
    }

    /** Web3E-style ordered connect (3 cycles x 30 s by default). */
    bool connectSaved(setup_portal_storage_t *storage = nullptr, uint32_t perNetworkTimeoutMs = 30000,
                      int cycles = 3)
    {
        return setup_portal_connect_saved(storage, perNetworkTimeoutMs, cycles) == ESP_OK;
    }
#endif

    /**
     * Stored option byte (bit i = option i). Returns true when a stored byte
     * exists (*valid); false = nothing stored yet, use the firmware defaults.
     */
    bool options(uint8_t *bits, bool *valid, setup_portal_storage_t *storage = nullptr) const
    {
        return setup_portal_get_options(storage, bits, valid) == ESP_OK && valid && *valid;
    }

    /** Effective state of option i: stored bit, or defaultChecked when nothing stored. */
    bool optionBit(unsigned i, bool defaultChecked = false, setup_portal_storage_t *storage = nullptr) const
    {
        uint8_t bits = 0;
        bool valid = false;
        if (setup_portal_get_options(storage, &bits, &valid) != ESP_OK || !valid) {
            return defaultChecked;
        }
        return (bits & setup_portal_option_mask(i)) != 0;
    }

    bool setOptions(uint8_t bits, setup_portal_storage_t *storage = nullptr)
    {
        return setup_portal_set_options(storage, bits) == ESP_OK;
    }

private:
    const char *deviceAddress_ = nullptr; /* not copied: caller keeps it alive */
};
