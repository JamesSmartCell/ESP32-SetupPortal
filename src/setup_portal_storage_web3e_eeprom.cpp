/**
 * Web3E 1.48 WifiStore-compatible storage backend over the Arduino EEPROM
 * library (garage door / NFT-Gated-ESP-Control).
 *
 * Arduino-only and only with SETUP_PORTAL_ENABLE_MULTI_NETWORK=1. Not listed in
 * the ESP-IDF CMake SRCS. Unused -> dropped by --gc-sections.
 *
 * Region: EEPROM bytes 33..827 (SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET +
 * SETUP_PORTAL_WIFISTORE_MAX_SIZE). KeyID bytes 0-32 and RpcPairStore
 * 828..1348 are never written.
 *
 * Option checkboxes: one byte at EEPROM SETUP_PORTAL_OPTIONS_EEPROM_OFFSET
 * (1349), the first byte after Web3E RpcPairStore's reserved region. It is
 * valid only when the WifiStore region is valid (both are written by the
 * portal's Done). A fresh Arduino EEPROM image is 0xFF-filled.
 */
#include "setup_portal_storage.h"
#include "setup_portal_options.h"

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK && (defined(ARDUINO) || defined(ARDUINO_ARCH_ESP32))

#include <EEPROM.h>
#include <string.h>

#include "esp_log.h"

static const char *TAG = "setup_web3e";

#define REGION_OFF  SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET
#define REGION_SIZE SETUP_PORTAL_WIFISTORE_MAX_SIZE

static_assert(SETUP_PORTAL_WEB3E_EEPROM_SIZE >= REGION_OFF + REGION_SIZE,
              "SETUP_PORTAL_WEB3E_EEPROM_SIZE too small for the WifiStore region");
static_assert(SETUP_PORTAL_OPTIONS_EEPROM_OFFSET == 1349, "options byte must follow RpcPairStore (828..1348)");
static_assert(SETUP_PORTAL_WEB3E_EEPROM_SIZE > SETUP_PORTAL_OPTIONS_EEPROM_OFFSET,
              "SETUP_PORTAL_WEB3E_EEPROM_SIZE too small for the options byte at 1349");

static bool eeprom_ready(void)
{
    /* Do not re-begin if the app (KeyID) already opened EEPROM at >= our size:
     * re-begin reloads from NVS and would drop uncommitted app writes.
     * Never begin smaller than SETUP_PORTAL_WEB3E_EEPROM_SIZE (truncation). */
    if (EEPROM.length() >= SETUP_PORTAL_WEB3E_EEPROM_SIZE) {
        return true;
    }
    if (!EEPROM.begin(SETUP_PORTAL_WEB3E_EEPROM_SIZE)) {
        ESP_LOGE(TAG, "EEPROM.begin(%u) failed", (unsigned)SETUP_PORTAL_WEB3E_EEPROM_SIZE);
        return false;
    }
    return EEPROM.length() > SETUP_PORTAL_OPTIONS_EEPROM_OFFSET;
}

static esp_err_t ee_load_networks(void *ctx, setup_portal_wifi_cred_t *out, int max, int *count)
{
    (void)ctx;
    if (!count) {
        return ESP_ERR_INVALID_ARG;
    }
    *count = 0;
    if (!eeprom_ready()) {
        return ESP_FAIL;
    }
    uint8_t img[REGION_SIZE];
    for (size_t i = 0; i < REGION_SIZE; ++i) {
        img[i] = EEPROM.read((int)(REGION_OFF + i));
    }
    int n = setup_portal_wifistore_decode(img, sizeof(img), out, max);
    memset(img, 0, sizeof(img));
    *count = n > 0 ? n : 0;
    return ESP_OK;
}

static esp_err_t ee_save_networks(void *ctx, const setup_portal_wifi_cred_t *in, int count)
{
    (void)ctx;
    if (!eeprom_ready()) {
        return ESP_FAIL;
    }
    uint8_t img[REGION_SIZE];
    size_t len = setup_portal_wifistore_encode(in, count, img, sizeof(img));
    if (len == 0 || len > REGION_SIZE) {
        memset(img, 0, sizeof(img));
        return ESP_ERR_INVALID_ARG;
    }
    for (size_t i = 0; i < len; ++i) {
        EEPROM.write((int)(REGION_OFF + i), img[i]);
    }
    memset(img, 0, sizeof(img));
    if (!EEPROM.commit()) {
        ESP_LOGE(TAG, "EEPROM commit failed");
        return ESP_FAIL;
    }
    ESP_LOGI(TAG, "Saved %d Wi-Fi network(s) to WifiStore", count);
    return ESP_OK;
}

static esp_err_t ee_load_wifi(void *ctx, char *ssid, size_t ssid_len, bool *has_password)
{
    if (!ssid || !ssid_len) {
        return ESP_ERR_INVALID_ARG;
    }
    ssid[0] = '\0';
    if (has_password) {
        *has_password = false;
    }
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    int n = 0;
    esp_err_t err = ee_load_networks(ctx, list, SETUP_PORTAL_MAX_NETWORKS, &n);
    if (err == ESP_OK && n > 0) {
        strncpy(ssid, list[0].ssid, ssid_len - 1);
        ssid[ssid_len - 1] = '\0';
        if (has_password) {
            *has_password = list[0].pw_len > 0;
        }
    }
    memset(list, 0, sizeof(list));
    return err;
}

static esp_err_t ee_get_wifi_password(void *ctx, char *password, size_t password_len)
{
    if (!password || !password_len) {
        return ESP_ERR_INVALID_ARG;
    }
    password[0] = '\0';
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    int n = 0;
    esp_err_t err = ee_load_networks(ctx, list, SETUP_PORTAL_MAX_NETWORKS, &n);
    if (err == ESP_OK && n > 0) {
        strncpy(password, list[0].password, password_len - 1);
        password[password_len - 1] = '\0';
    }
    memset(list, 0, sizeof(list));
    return err;
}

/* Single-network save: upsert and move to the front (first tried). */
static esp_err_t ee_save_wifi(void *ctx, const char *ssid, const char *password, bool pass_provided)
{
    if (!ssid || !ssid[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    int n = 0;
    esp_err_t err = ee_load_networks(ctx, list, SETUP_PORTAL_MAX_NETWORKS, &n);
    if (err != ESP_OK) {
        return err;
    }
    int idx = -1;
    for (int i = 0; i < n; ++i) {
        if (strcmp(list[i].ssid, ssid) == 0) {
            idx = i;
            break;
        }
    }
    setup_portal_wifi_cred_t entry;
    if (idx >= 0) {
        entry = list[idx];
        if (pass_provided && !setup_portal_wifi_cred_set(&entry, ssid, password)) {
            memset(list, 0, sizeof(list));
            return ESP_ERR_INVALID_ARG;
        }
        (void)setup_portal_wifi_list_remove(list, n, idx);
        n--;
    } else if (!setup_portal_wifi_cred_set(&entry, ssid, pass_provided ? password : "")) {
        memset(list, 0, sizeof(list));
        return ESP_ERR_INVALID_ARG;
    }
    if (n >= SETUP_PORTAL_MAX_NETWORKS) {
        n = SETUP_PORTAL_MAX_NETWORKS - 1; /* drop the last (oldest-tried) entry */
    }
    memmove(&list[1], &list[0], (size_t)n * sizeof(list[0]));
    list[0] = entry;
    err = ee_save_networks(ctx, list, n + 1);
    memset(&entry, 0, sizeof(entry));
    memset(list, 0, sizeof(list));
    return err;
}

static bool ee_wifistore_valid(void)
{
    uint8_t img[REGION_SIZE];
    for (size_t i = 0; i < REGION_SIZE; ++i) {
        img[i] = EEPROM.read((int)(REGION_OFF + i));
    }
    int n = setup_portal_wifistore_decode(img, sizeof(img), nullptr, 0);
    memset(img, 0, sizeof(img));
    return n >= 0;
}

static esp_err_t ee_load_options(void *ctx, uint8_t *bits, bool *valid)
{
    (void)ctx;
    if (bits) {
        *bits = 0;
    }
    if (valid) {
        *valid = false;
    }
    if (!eeprom_ready()) {
        return ESP_FAIL;
    }
    if (!ee_wifistore_valid()) {
        return ESP_OK; /* WifiStore invalid -> options not stored -> defaults */
    }
    if (bits) {
        *bits = EEPROM.read(SETUP_PORTAL_OPTIONS_EEPROM_OFFSET);
    }
    if (valid) {
        *valid = true;
    }
    return ESP_OK;
}

static esp_err_t ee_save_options(void *ctx, uint8_t bits)
{
    (void)ctx;
    if (!eeprom_ready()) {
        return ESP_FAIL;
    }
    if (EEPROM.read(SETUP_PORTAL_OPTIONS_EEPROM_OFFSET) == bits) {
        return ESP_OK;
    }
    EEPROM.write(SETUP_PORTAL_OPTIONS_EEPROM_OFFSET, bits);
    if (!EEPROM.commit()) {
        ESP_LOGE(TAG, "EEPROM commit failed (options)");
        return ESP_FAIL;
    }
    return ESP_OK;
}

static esp_err_t ee_load_field(void *ctx, const char *id, char *value, size_t value_len, bool *has_value)
{
    (void)ctx;
    setup_portal_storage_t *n = setup_portal_storage_nvs_get();
    return n->load_field(n->ctx, id, value, value_len, has_value);
}

static esp_err_t ee_save_field(void *ctx, const char *id, const char *value)
{
    (void)ctx;
    setup_portal_storage_t *n = setup_portal_storage_nvs_get();
    return n->save_field(n->ctx, id, value);
}

static esp_err_t ee_load_bool(void *ctx, const char *id, bool *value, bool default_value)
{
    (void)ctx;
    setup_portal_storage_t *n = setup_portal_storage_nvs_get();
    return n->load_bool(n->ctx, id, value, default_value);
}

static esp_err_t ee_save_bool(void *ctx, const char *id, bool value)
{
    (void)ctx;
    setup_portal_storage_t *n = setup_portal_storage_nvs_get();
    return n->save_bool(n->ctx, id, value);
}

static setup_portal_storage_t s_web3e_storage = {
    /* ctx */ nullptr,
    ee_load_wifi,
    ee_save_wifi,
    ee_get_wifi_password,
    ee_load_field,
    ee_save_field,
    ee_load_bool,
    ee_save_bool,
    ee_load_networks,
    ee_save_networks,
    ee_load_options,
    ee_save_options,
};

extern "C" setup_portal_storage_t *setup_portal_storage_web3e_eeprom_get(void)
{
    return &s_web3e_storage;
}

#endif
