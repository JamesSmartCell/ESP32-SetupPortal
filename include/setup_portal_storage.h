#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "setup_portal_config.h"
#include "setup_portal_wifistore.h"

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

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
    /**
     * Multi-network list (Web3E WifiStore semantics, saved order preserved).
     * load_networks: fill up to max entries (passwords included, for STA use
     * only — the portal never renders them); *count = 0 when nothing saved or
     * the store is invalid. save_networks: replace the whole list (0 = clear).
     */
    esp_err_t (*load_networks)(void *ctx, setup_portal_wifi_cred_t *out, int max, int *count);
    esp_err_t (*save_networks)(void *ctx, const setup_portal_wifi_cred_t *in, int count);
#endif

    /**
     * Firmware-supplied option checkboxes, one byte (bit i = option i).
     * load_options: *bits = stored byte; *valid = false when nothing is stored
     * yet (caller uses the firmware defaults). Both optional (NULL = unsupported).
     */
    esp_err_t (*load_options)(void *ctx, uint8_t *bits, bool *valid);
    esp_err_t (*save_options)(void *ctx, uint8_t bits);
} setup_portal_storage_t;

/** Default NVS implementation (namespace "setup_portal"). */
setup_portal_storage_t *setup_portal_storage_nvs_get(void);

/** Override NVS namespace (default "setup_portal"). Call before first use. */
void setup_portal_storage_nvs_set_namespace(const char *ns);

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
/*
 * NVS backend multi-network list: the exact WifiStore byte image (see
 * setup_portal_wifistore.h) is stored as blob key "wifistore" in the NVS
 * namespace above. If no blob exists yet but single-network keys "ssid" /
 * "wpass" do, they are returned as a one-entry list (migration).
 */

#if defined(ARDUINO) || defined(ARDUINO_ARCH_ESP32)
#ifndef SETUP_PORTAL_WEB3E_EEPROM_SIZE
/* Must equal Web3E WEB3E_EEPROM_SIZE: arduino-esp32 3.x EEPROM.begin() with a
 * smaller size truncates the NVS blob (destroying RpcPairStore at 828+). */
#define SETUP_PORTAL_WEB3E_EEPROM_SIZE 2048
#endif
/**
 * Arduino-only backend for Web3E 1.48 devices (garage door): multi-network
 * list read/written in place at EEPROM bytes 33..827 through the Arduino
 * EEPROM library, exactly as Web3E WifiStore / ProvisioningWifiStore do.
 * Never touches KeyID (0-32) or RpcPairStore (828..1348). Single-network load_wifi /
 * get_wifi_password map to the first saved entry. Custom fields / bools
 * (MQTT) are delegated to the NVS backend. Option checkboxes: one byte at
 * EEPROM 1349 (after KeyID 0-32, WifiStore 33-827 and Web3E RpcPairStore
 * 828-1348), valid only when the WifiStore region is valid.
 */
setup_portal_storage_t *setup_portal_storage_web3e_eeprom_get(void);
#endif
#endif /* SETUP_PORTAL_ENABLE_MULTI_NETWORK */

#ifdef __cplusplus
}
#endif
