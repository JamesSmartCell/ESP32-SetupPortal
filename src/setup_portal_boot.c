#include "esp32_setup_portal.h"

#include <string.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "nvs.h"
#include "nvs_flash.h"

static const char *TAG = "setup_boot";
static const char *NS = "setup_boot";
static const char *KEY_STAY = "stay_portal";
static const char *KEY_COUNT = "boot_count";
static const char *KEY_REASON = "portal_reason";

static setup_portal_boot_state_t s_state;
static bool s_ready;
static esp_timer_handle_t s_stable_timer;

static esp_err_t ensure_nvs(void)
{
    esp_err_t err = nvs_flash_init();
    if (err == ESP_ERR_NVS_NO_FREE_PAGES || err == ESP_ERR_NVS_NEW_VERSION_FOUND) {
        ESP_ERROR_CHECK(nvs_flash_erase());
        err = nvs_flash_init();
    }
    return err;
}

static esp_err_t persist(void)
{
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READWRITE, &h);
    if (err != ESP_OK) {
        return err;
    }
    err = nvs_set_u8(h, KEY_STAY, s_state.stay_portal);
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_COUNT, s_state.boot_count);
    }
    if (err == ESP_OK) {
        err = nvs_set_u8(h, KEY_REASON, (uint8_t)s_state.reason);
    }
    if (err == ESP_OK) {
        err = nvs_commit(h);
    }
    nvs_close(h);
    return err;
}

static esp_err_t load(void)
{
    memset(&s_state, 0, sizeof(s_state));
    nvs_handle_t h;
    esp_err_t err = nvs_open(NS, NVS_READONLY, &h);
    if (err == ESP_ERR_NVS_NOT_FOUND) {
        return ESP_OK;
    }
    if (err != ESP_OK) {
        return err;
    }
    (void)nvs_get_u8(h, KEY_STAY, &s_state.stay_portal);
    (void)nvs_get_u8(h, KEY_COUNT, &s_state.boot_count);
    uint8_t reason = 0;
    if (nvs_get_u8(h, KEY_REASON, &reason) == ESP_OK) {
        s_state.reason = (setup_portal_reason_t)reason;
    }
    nvs_close(h);
    return ESP_OK;
}

static setup_portal_rst_kind_t map_reset(void)
{
    esp_reset_reason_t r = esp_reset_reason();
    if (r == ESP_RST_POWERON || r == ESP_RST_EXT) {
        return SETUP_PORTAL_RST_POWER_ON;
    }
    return SETUP_PORTAL_RST_OTHER;
}

#if SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER
static void on_stable_timer(void *arg)
{
    (void)arg;
    if (setup_portal_boot_logic_stable(&s_state, SETUP_PORTAL_STABLE_MS)) {
        (void)persist();
        ESP_LOGI(TAG, "boot_count cleared after %u ms uptime", (unsigned)SETUP_PORTAL_STABLE_MS);
    }
}
#endif

esp_err_t setup_portal_boot_begin(void)
{
    esp_err_t err = ensure_nvs();
    if (err != ESP_OK) {
        return err;
    }
    err = load();
    if (err != ESP_OK) {
        return err;
    }

    bool open = setup_portal_boot_logic_on_boot(&s_state, map_reset());
    err = persist();
    if (err != ESP_OK) {
        return err;
    }

#if SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER
    if (!s_stable_timer) {
        const esp_timer_create_args_t args = {
            .callback = &on_stable_timer,
            .name = "setup_boot_stable",
        };
        if (esp_timer_create(&args, &s_stable_timer) == ESP_OK) {
            (void)esp_timer_start_once(s_stable_timer, (uint64_t)SETUP_PORTAL_STABLE_MS * 1000ULL);
        }
    }
#endif

    s_ready = true;
    ESP_LOGI(TAG, "boot_count=%u stay=%u reason=%d force=%d power_cycle=%d",
             (unsigned)s_state.boot_count, (unsigned)s_state.stay_portal, (int)s_state.reason,
             open ? 1 : 0, SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER);
    return ESP_OK;
}

bool setup_portal_should_open(void)
{
    return s_ready && setup_portal_boot_logic_should_open(&s_state);
}

setup_portal_reason_t setup_portal_get_reason(void)
{
    return s_state.reason;
}

esp_err_t setup_portal_request_next_boot(setup_portal_reason_t reason)
{
    if (!s_ready) {
        esp_err_t err = setup_portal_boot_begin();
        if (err != ESP_OK) {
            return err;
        }
    }
    setup_portal_boot_logic_request(&s_state, reason);
    return persist();
}

esp_err_t setup_portal_clear_stay(void)
{
    setup_portal_boot_logic_clear_stay(&s_state);
    return persist();
}

void setup_portal_clear_boot_count_if_stable(void)
{
    int64_t us = esp_timer_get_time();
    uint32_t ms = (uint32_t)(us / 1000);
    if (setup_portal_boot_logic_stable(&s_state, ms)) {
        (void)persist();
    }
}

uint8_t setup_portal_get_boot_count(void)
{
    return s_state.boot_count;
}
