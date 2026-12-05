# ESP32-SetupPortal

**v0.1.0** — Light SoftAP captive setup portal for ESP32 projects.

One codebase works as:

- an **ESP-IDF 5.x component** (`idf_component.yml` + root `CMakeLists.txt`) on **esp32** and **esp32c6**
- a **PlatformIO Arduino library** (`library.json`, **arduino-esp32 3.x**)

Under the hood it uses ESP-IDF APIs (`esp_wifi`, `esp_http_server`, `nvs`, `esp_timer`, `esp_random`) so the same sources build in both worlds. An optional C++ wrapper (`esp32_setup_portal.hpp`) is available for Arduino sketches.

## Features

1. SoftAP + captive portal that scans Wi-Fi networks; pick one and enter a password (inline HTML/CSS, no external assets).
2. Optional app-registered fields (text, password, checkbox). Built-ins:
   - Diagnostics consent checkbox (ticked by default / opt-out): *Send anonymous diagnostics - used for finding hidden ZigBee settings on devices and crash/error reporting*
   - Optional MQTT host / user / password (hide when set at build time)
3. Optional device address (`0x…`) shown on the page.
4. Portal idle timeout (default **5 minutes**, configurable; `0` = no timeout for revoke). Timer **pauses** while a station is associated with the SoftAP. On expiry, tries saved Wi-Fi; only if STA **gets an IP** does the portal close. Otherwise it stays open.
5. Triple power-cycle trigger (3× `POWERON`/`EXT` boots before 10 s uptime clears the counter) plus `setup_portal_request_next_boot()` for revoke.
6. **Done** button saves and leaves the portal.
7. **Pluggable storage** with a default NVS backend — garage-door apps can adapt Web3E WifiStore (EEPROM 33–827) without losing settings; Zigbee gateway apps use NVS and must not touch `zb_storage`.

### Security

- Saved Wi-Fi / MQTT passwords are **never** echoed into the page (placeholder *saved — leave blank to keep*; empty field keeps the existing secret).
- SSIDs and user values are HTML-escaped.
- No secrets in logs.
- Randomness via `esp_random` / `esp_fill_random` where needed.

## Quick API

```c
#include "esp32_setup_portal.h"

setup_portal_boot_begin();
if (setup_portal_should_open()) {
    setup_portal_field_t fields[4];
    fields[0] = *setup_portal_field_diag_consent();
    setup_portal_fields_mqtt(&fields[1], /*visible=*/true);

    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "My Device";
    cfg.device_address = "0x…";          /* optional */
    cfg.timeout_ms = SETUP_PORTAL_DEFAULT_TIMEOUT_MS; /* or 0 for revoke */
    cfg.fields = fields;
    cfg.field_count = 4;
    cfg.storage = setup_portal_storage_nvs_get(); /* or your adapter */
    setup_portal_run(&cfg);              /* blocks; may esp_restart() */
}

/* Later / admin revoke: */
setup_portal_request_next_boot(SETUP_PORTAL_REASON_REVOKE);
esp_restart();
```

Arduino (optional wrapper):

```cpp
#include <esp32_setup_portal.hpp>
Esp32SetupPortal portal;
portal.begin();
if (portal.shouldOpen()) {
    portal.run(SETUP_PORTAL_DEFAULT_TIMEOUT_MS, "0x…");
}
```

### Boot / revoke

| API | Purpose |
|-----|---------|
| `setup_portal_boot_begin()` | Load NVS (`setup_boot`), apply power-cycle logic, arm 10 s clear timer |
| `setup_portal_should_open()` | `stay_portal` set (revoke or triple cycle) |
| `setup_portal_request_next_boot(reason)` | Force portal on next boot |
| `setup_portal_clear_stay()` | Clear flag (also done on Done / successful timeout escape) |
| `setup_portal_get_reason()` | `NONE` / `REVOKE` / `POWER_CYCLE` |

NVS namespace `setup_boot`: `stay_portal`, `boot_count`, `portal_reason`.

## Storage adapter

```c
typedef struct setup_portal_storage {
    void *ctx;
    esp_err_t (*load_wifi)(void *ctx, char *ssid, size_t ssid_len, bool *has_password);
    esp_err_t (*save_wifi)(void *ctx, const char *ssid, const char *password, bool pass_provided);
    esp_err_t (*get_wifi_password)(void *ctx, char *password, size_t password_len);
    esp_err_t (*load_field)(void *ctx, const char *id, char *value, size_t value_len, bool *has_value);
    esp_err_t (*save_field)(void *ctx, const char *id, const char *value);
    esp_err_t (*load_bool)(void *ctx, const char *id, bool *value, bool default_value);
    esp_err_t (*save_bool)(void *ctx, const char *id, bool value);
} setup_portal_storage_t;
```

- **Default:** `setup_portal_storage_nvs_get()` — namespace `setup_portal` (override with `setup_portal_storage_nvs_set_namespace()`). Safe for Zigbee gateway; does not open `zb_storage`.
- **Garage door:** implement an adapter over Web3E WifiStore at EEPROM 33–827; never touch KeyID 0–32. Pass it as `cfg.storage`.

`pass_provided == false` (or empty password field) means **keep the existing password**.

### Consent field example

```c
fields[0] = *setup_portal_field_diag_consent(); /* id "diag", default checked */
/* After Done, read with storage->load_bool(ctx, "diag", &on, true); */
```

## ESP-IDF integration

```yaml
# main/idf_component.yml
dependencies:
  ESP32-SetupPortal:
    git: https://github.com/JamesSmartCell/ESP32-SetupPortal.git
    version: "0.1.0"
```

Or copy/symlink this repo under `components/` / set `EXTRA_COMPONENT_DIRS`.

Example: `examples/idf_basic` (targets **esp32c6**):

```bash
cd examples/idf_basic
idf.py set-target esp32c6
idf.py build
```

## PlatformIO / Arduino integration

```ini
lib_deps =
    https://github.com/JamesSmartCell/ESP32-SetupPortal.git#v0.1.0
```

Example: `examples/arduino_basic` (**esp32dev**, Arduino-ESP32 3.x):

```bash
cd examples/arduino_basic
pio run
```

## Host unit tests

Pure logic (HTML escape, power-cycle counter, timeout state machine):

```bash
make -C test/host test
```

## Licence

MIT — see [LICENSE](LICENSE).

## Behaviour references (not vendored)

Aligned with:

- AlphaWallet/Web3E Wi-Fi portal (`docs/WIFI_PORTAL.md`, triple power-cycle / revoke)
- JamesSmartCell/NFT-Gated-ESP-Control (5-minute idle timeout + saved-Wi-Fi IP verification)
- JamesSmartCell/ZigbeeGateway-ESP32C6 (ESP-IDF SoftAP captive portal + MQTT / diag fields)
