#include "setup_portal_storage.h"

#include <string.h>

#include "esp_log.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "setup_nvs";
static const char *s_ns = "setup_portal";

void setup_portal_storage_nvs_set_namespace(const char *ns)
{
    if (ns && ns[0]) {
        s_ns = ns;
    }
}

static esp_err_t ensure_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

static esp_err_t read_str(nvs_handle_t h, const char *key, char *out, size_t out_sz)
{
    size_t len = out_sz;
    esp_err_t err = nvs_get_str(h, key, out, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        if (out_sz) {
            out[0] = '\0';
        }
        return ESP_OK;
    }
    return err;
}

static esp_err_t nvs_load_wifi(void *ctx, char *ssid, size_t ssid_len, bool *has_password)
{
    (void)ctx;
    if (!ssid || ssid_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    ssid[0] = '\0';
    if (has_password) {
        *has_password = false;
    }
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    err = read_str(h, "ssid", ssid, ssid_len);
    if (err == ESP_OK) {
        char pass[65] = {0};
        size_t plen = sizeof(pass);
        esp_err_t perr = nvs_get_str(h, "wpass", pass, &plen);
        if (has_password) {
            *has_password = (perr == ESP_OK && pass[0] != '\0');
        }
        memset(pass, 0, sizeof(pass));
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_get_wifi_password(void *ctx, char *password, size_t password_len)
{
    (void)ctx;
    if (!password || password_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    password[0] = '\0';
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READONLY, &h);
    if (err != ESP_OK) {
        return err == ESP_ERR_NVS_NOT_FOUND ? ESP_OK : err;
    }
    err = read_str(h, "wpass", password, password_len);
    nvs_close(h);
    return err;
}

static esp_err_t nvs_save_wifi(void *ctx, const char *ssid, const char *password, bool pass_provided)
{
    (void)ctx;
    if (!ssid || !ssid[0]) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, "ssid", ssid);
    if (err == ESP_OK && pass_provided) {
        err = nvs_set_str(h, "wpass", password ? password : "");
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    if (err == ESP_OK) {
        ESP_LOGI(TAG, "Saved Wi-Fi SSID (password %s)", pass_provided ? "updated" : "kept");
    }
    return err;
}

static esp_err_t nvs_load_field(void *ctx, const char *id, char *value, size_t value_len, bool *has_value)
{
    (void)ctx;
    if (!id || !value || value_len == 0) {
        return ESP_ERR_INVALID_ARG;
    }
    value[0] = '\0';
    if (has_value) {
        *has_value = false;
    }
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    size_t len = value_len;
    err = nvs_get_str(h, id, value, &len);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else if (err == ESP_OK && has_value) {
        *has_value = value[0] != '\0';
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_save_field(void *ctx, const char *id, const char *value)
{
    (void)ctx;
    if (!id) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_str(h, id, value ? value : "");
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_load_bool(void *ctx, const char *id, bool *value, bool default_value)
{
    (void)ctx;
    if (!id || !value) {
        return ESP_ERR_INVALID_ARG;
    }
    *value = default_value;
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    uint8_t v = default_value ? 1 : 0;
    err = nvs_get_u8(h, id, &v);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        err = ESP_OK;
    } else if (err == ESP_OK) {
        *value = v != 0;
    }
    nvs_close(h);
    return err;
}

static esp_err_t nvs_save_bool(void *ctx, const char *id, bool value)
{
    (void)ctx;
    if (!id) {
        return ESP_ERR_INVALID_ARG;
    }
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    nvs_handle_t h;
    err = nvs_open(s_ns, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, id, value ? 1 : 0);
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static setup_portal_storage_t s_nvs_storage = {
    .ctx = NULL,
    .load_wifi = nvs_load_wifi,
    .save_wifi = nvs_save_wifi,
    .get_wifi_password = nvs_get_wifi_password,
    .load_field = nvs_load_field,
    .save_field = nvs_save_field,
    .load_bool = nvs_load_bool,
    .save_bool = nvs_save_bool,
};

setup_portal_storage_t *setup_portal_storage_nvs_get(void)
{
    return &s_nvs_storage;
}
