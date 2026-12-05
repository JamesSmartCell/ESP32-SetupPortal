#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"

#ifdef __cplusplus
extern "C" {
#endif

/**
 * Pluggable credential / field storage.
 *
 * Garage door: adapt Web3E WifiStore (EEPROM 33-827) + leave KeyID 0-32 alone.
 * Zigbee gateway: use the default NVS backend in a dedicated namespace (never
 * touch the zb_storage partition).
 *
 * Password contract:
 * - load_wifi / load_field: set *has_secret when a saved secret exists; do not
 *   require returning the secret to the UI (portal never echoes secrets).
 * - save_wifi: if pass_provided is false, keep the existing password.
 * - save_field for password-type fields: empty value means keep existing.
 */
typedef struct setup_portal_storage {
    void *ctx;

    esp_err_t (*load_wifi)(void *ctx, char *ssid, size_t ssid_len, bool *has_password);
    esp_err_t (*save_wifi)(void *ctx, const char *ssid, const char *password, bool pass_provided);

    /** Optional: return the saved password for STA connect / timeout probe. */
    esp_err_t (*get_wifi_password)(void *ctx, char *password, size_t password_len);

    esp_err_t (*load_field)(void *ctx, const char *id, char *value, size_t value_len, bool *has_value);
    esp_err_t (*save_field)(void *ctx, const char *id, const char *value);

    /** Optional. Used by checkbox fields that store 0/1. */
    esp_err_t (*load_bool)(void *ctx, const char *id, bool *value, bool default_value);
    esp_err_t (*save_bool)(void *ctx, const char *id, bool value);
} setup_portal_storage_t;

/** Default NVS implementation (namespace "setup_portal"). */
setup_portal_storage_t *setup_portal_storage_nvs_get(void);

/** Override NVS namespace (default "setup_portal"). Call before first use. */
void setup_portal_storage_nvs_set_namespace(const char *ns);

#ifdef __cplusplus
}
#endif
