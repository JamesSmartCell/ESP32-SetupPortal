#pragma once

/**
 * ESP32-SetupPortal — SoftAP captive setup portal (ESP-IDF 5.x / Arduino-ESP32 3.x).
 *
 * Uses ESP-IDF APIs (esp_wifi, esp_http_server, nvs, esp_timer, esp_random) so the
 * same sources build as an IDF component and as a PlatformIO Arduino library.
 *
 * Feature flags: see setup_portal_config.h (Kconfig CONFIG_SETUP_PORTAL_* or -D).
 * Optional helpers (MQTT) are compiled out when their flag is off —
 * calling them is a compile error. There is no lost-Wi-Fi watchdog.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "esp_err.h"
#include "setup_portal_boot_logic.h"
#include "setup_portal_config.h"
#include "setup_portal_options.h"
#include "setup_portal_storage.h"

#ifdef __cplusplus
extern "C" {
#endif

#define SETUP_PORTAL_DEFAULT_TIMEOUT_MS (5u * 60u * 1000u)
#define SETUP_PORTAL_DEFAULT_AP_PREFIX  "ESP32-Setup"
#define SETUP_PORTAL_MAX_FIELDS         12
#define SETUP_PORTAL_FIELD_ID_MAX       24
#define SETUP_PORTAL_FIELD_LABEL_MAX    160
#define SETUP_PORTAL_VALUE_MAX          64

typedef enum {
    SETUP_PORTAL_FIELD_TEXT = 0,
    SETUP_PORTAL_FIELD_PASSWORD = 1,
    SETUP_PORTAL_FIELD_CHECKBOX = 2,
} setup_portal_field_type_t;

typedef struct {
    const char *id;    /* form name / storage key, e.g. "diag", "mhost" */
    const char *label; /* UI label (HTML-escaped when rendered) */
    setup_portal_field_type_t type;
    bool visible;          /* false = omit from page (e.g. MQTT set at build time) */
    bool default_checked;  /* checkbox default when unset in storage */
    const char *placeholder;
} setup_portal_field_t;

typedef struct {
    const char *ap_ssid_prefix;   /* default SETUP_PORTAL_DEFAULT_AP_PREFIX */
    const char *ap_password;      /* NULL/"" = open AP */
    const char *app_name;         /* page title */
    const char *device_address;   /* optional 0x… shown on page */
    uint32_t timeout_ms;          /* default 5 min; 0 = no timeout (revoke) */
    setup_portal_storage_t *storage; /* NULL = default NVS */
    const setup_portal_field_t *fields;
    size_t field_count;
    bool restart_on_done;         /* default true */
    /* Multi-network page only (SETUP_PORTAL_ENABLE_MULTI_NETWORK); ignored otherwise. */
    const char *subtitle;         /* NULL = "Offline Wi-Fi reconfiguration" */
    setup_portal_reason_t reason; /* banner; NONE = use setup_portal_get_reason() */
    /**
     * Firmware-supplied option checkboxes (max SETUP_PORTAL_MAX_OPTIONS = 8),
     * rendered under "Options" on both the single- and multi-network pages and
     * saved as one byte on Done (bit i = options[i]). NULL / 0 = no options.
     */
    const setup_portal_option_t *options;
    size_t option_count;
} setup_portal_config_t;

/** Fill cfg with library defaults (5 min timeout, default NVS, open AP). */
void setup_portal_config_init(setup_portal_config_t *cfg);

/* ---- Boot / revoke (NVS namespace "setup_boot") ---- */

esp_err_t setup_portal_boot_begin(void);
bool setup_portal_should_open(void);
setup_portal_reason_t setup_portal_get_reason(void);
esp_err_t setup_portal_request_next_boot(setup_portal_reason_t reason);
esp_err_t setup_portal_clear_stay(void);
void setup_portal_clear_boot_count_if_stable(void);
uint8_t setup_portal_get_boot_count(void);

#if SETUP_PORTAL_ENABLE_MQTT_FIELDS
/**
 * Optional MQTT host / user / password fields for gateway-style apps.
 * Pass visible=false when credentials were baked in at build time.
 * Absent when SETUP_PORTAL_ENABLE_MQTT_FIELDS=0.
 */
void setup_portal_fields_mqtt(setup_portal_field_t out[3], bool visible);
#endif

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK
/**
 * Read the saved multi-network list back (saved order = connect order).
 * storage NULL = default NVS. Returns count (0..max). Passwords are included
 * for STA use; never log or render them.
 */
int setup_portal_get_networks(setup_portal_storage_t *storage, setup_portal_wifi_cred_t *out, int max);

/** Replace the saved list (e.g. app-side migration / factory reset). */
esp_err_t setup_portal_set_networks(setup_portal_storage_t *storage, const setup_portal_wifi_cred_t *in,
                                    int count);

/**
 * Station connect, Web3E WiFiConnection::setupWifi order: for each of
 * `cycles` passes, try every saved network in saved order, waiting up to
 * per_network_timeout_ms for an IP (1 s between networks, 2 s between
 * cycles). Web3E used 3 cycles x 30000 ms. Unlike Web3E it does not reboot on
 * failure — the caller decides. Requires esp_netif + Wi-Fi driver initialised
 * and started in STA or APSTA mode (Arduino: WiFi.mode(WIFI_STA) first).
 * Returns ESP_OK when connected (left connected), ESP_ERR_NOT_FOUND when no
 * networks are saved, ESP_ERR_TIMEOUT otherwise.
 */
esp_err_t setup_portal_connect_saved(setup_portal_storage_t *storage, uint32_t per_network_timeout_ms,
                                     int cycles);
#endif

/**
 * Run the SoftAP + captive portal until:
 * - user presses Done (credentials saved), or
 * - idle timeout expires AND saved Wi-Fi obtains an IP (then stay flag cleared).
 *
 * On timeout without a working saved network the portal stays open (re-arms).
 * Blocking. Returns ESP_OK when the portal session should end.
 */
esp_err_t setup_portal_run(const setup_portal_config_t *cfg);

/**
 * Option checkboxes (see setup_portal_options.h). storage NULL = default NVS.
 *
 * get_options: *bits = stored byte (bit i = option i), *valid = false when
 * nothing has been stored yet (Web3E EEPROM backend: WifiStore region invalid;
 * NVS backend: key "opts" absent). Apply firmware defaults when !*valid, e.g.
 * setup_portal_options_resolve(options, count, bits, valid).
 * set_options: store the byte (app-side migration / factory reset).
 */
esp_err_t setup_portal_get_options(setup_portal_storage_t *storage, uint8_t *bits, bool *valid);
esp_err_t setup_portal_set_options(setup_portal_storage_t *storage, uint8_t bits);

#ifdef __cplusplus
}
#endif
