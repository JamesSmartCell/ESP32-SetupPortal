# ESP32-SetupPortal

**v0.3.0** — Light SoftAP captive setup portal for ESP32 projects.

One codebase works as:

- an **ESP-IDF 5.x component** (`idf_component.yml` + root `CMakeLists.txt` + `Kconfig`) on **esp32** and **esp32c6**
- a **PlatformIO Arduino library** (`library.json`, **arduino-esp32 3.x**)

Under the hood it uses ESP-IDF APIs (`esp_wifi`, `esp_http_server`, `nvs`, `esp_timer`, `esp_random`) so the same sources build in both worlds. An optional C++ wrapper (`esp32_setup_portal.hpp`) is available for Arduino sketches.

## Features

1. SoftAP + captive portal that scans Wi-Fi networks; pick one and enter a password (inline HTML/CSS, no external assets). DNS hijack + HTTP captive probes are always on; DHCP option 114 is optional.
2. Optional app-registered fields (text, password, checkbox). Built-in (compile-time optional):
   - MQTT host / user / password (hide when set at build time)
3. **Firmware-supplied option checkboxes** (up to 8): the firmware passes an array of checkbox labels; the answers are stored as **one byte** (bit *i* = option *i*). See [Option checkboxes](#option-checkboxes-firmware-supplied).
4. Optional device address (`0x…`) shown on the page.
5. Portal idle timeout (default **5 minutes**, configurable; `0` = no timeout for revoke). Timer **pauses** while a station is associated with the SoftAP. On expiry, tries saved Wi-Fi; only if STA **gets an IP** does the portal close. Otherwise it stays open.
6. Triple power-cycle trigger (3× `POWERON`/`EXT` boots before 10 s uptime clears the counter) plus `setup_portal_request_next_boot()` for revoke. **There is no lost-Wi-Fi watchdog** — the power-cycle / revoke paths are the only automatic portal entry methods.
7. **Done** button saves and leaves the portal.
8. **Pluggable storage** with a default NVS backend — garage-door apps use the built-in Web3E WifiStore backend (EEPROM 33–827, see [Multi-network picker](#multi-network-picker-web3e-148-compatible)); Zigbee gateway apps use NVS and must not touch `zb_storage`. Library namespaces are `setup_boot` / `setup_portal`.
9. Optional **multi-network picker** (`SETUP_PORTAL_ENABLE_MULTI_NETWORK`, default OFF) with the same abilities as the Web3E 1.48 Wi-Fi portal, stored in the exact Web3E WifiStore byte format.

### Security

- Saved Wi-Fi / MQTT passwords are **never** echoed into the page (placeholder *saved — leave blank to keep*; empty field keeps the existing secret).
- SSIDs and user values are HTML-escaped.
- No secrets in logs.
- Randomness via `esp_random` / `esp_fill_random` where needed.

## Feature flags

Source code uses one set of macros from `setup_portal_config.h`. Values come from:

1. Explicit `-DSETUP_PORTAL_*=0|1` (Arduino / PlatformIO / CMake), or else
2. `CONFIG_SETUP_PORTAL_*` from ESP-IDF `sdkconfig` / menuconfig, or else
3. The defaults below.

| Macro | Default | Kconfig | Purpose |
|-------|---------|---------|---------|
| `SETUP_PORTAL_DHCP_CAPTIVE_URI` | OFF | `CONFIG_SETUP_PORTAL_DHCP_CAPTIVE_URI` | DHCP option 114 captive URI (RFC 8910). Needs **ESP-IDF ≥ 5.4** (`ESP_NETIF_CAPTIVEPORTAL_URI`); older IDF / Arduino cores compile it out (`#warning`). DNS+HTTP captive stay on. |
| `SETUP_PORTAL_ENABLE_MQTT_FIELDS` | ON | `CONFIG_SETUP_PORTAL_ENABLE_MQTT_FIELDS` | `setup_portal_fields_mqtt()` |
| `SETUP_PORTAL_ENABLE_WIFI_SCAN` | ON | `CONFIG_SETUP_PORTAL_ENABLE_WIFI_SCAN` | Scan list + `/scan`; manual SSID entry remains |
| `SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER` | ON | `CONFIG_SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER` | 3× power-cycle counter (revoke API always available) |
| `SETUP_PORTAL_ENABLE_MULTI_NETWORK` | **OFF** | `CONFIG_SETUP_PORTAL_ENABLE_MULTI_NETWORK` | Web3E 1.48-style multi-network picker + WifiStore-format storage, `setup_portal_get_networks()`, `setup_portal_connect_saved()`, `setup_portal_storage_web3e_eeprom_get()` (Arduino). OFF = the single-network page is unchanged. |

**Compiled-out API policy:** optional helpers (`setup_portal_fields_mqtt`, and with multi-network off: `setup_portal_get_networks`, `setup_portal_set_networks`, `setup_portal_connect_saved`, `setup_portal_storage_web3e_eeprom_get`, the `load_networks`/`save_networks` storage members and `setup_portal_wifi_cred_t`) are **absent** when their flag is 0 — using them is a **compile error**. Guard call sites with `#if SETUP_PORTAL_ENABLE_*`. Core APIs (`setup_portal_boot_begin`, `setup_portal_run`, revoke, storage) always remain.

### PlatformIO `build_flags` example

```ini
[env:esp32dev]
lib_deps = symlink://../..   ; or git URL
build_flags =
    -DSETUP_PORTAL_ENABLE_MQTT_FIELDS=0
    -DSETUP_PORTAL_ENABLE_WIFI_SCAN=1
    -DSETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER=1
    -DSETUP_PORTAL_DHCP_CAPTIVE_URI=0
```

See `examples/arduino_basic/platformio.ini` for `esp32dev` (defaults), `esp32dev_minimal` (all optional flags off) and `esp32dev_multi` (multi-network picker + Web3E EEPROM backend).

### ESP-IDF menuconfig

`idf.py menuconfig` → **ESP32-SetupPortal**. Example defaults overlays:

- `examples/idf_basic/sdkconfig.defaults.minimal`
- `examples/idf_basic/sdkconfig.defaults.dhcp114`
- `examples/idf_basic/sdkconfig.defaults.multi`

```bash
idf.py -D SDKCONFIG_DEFAULTS="sdkconfig.defaults;sdkconfig.defaults.minimal" build
```

## Quick API

```c
#include "esp32_setup_portal.h"

setup_portal_boot_begin();
if (setup_portal_should_open()) {
    setup_portal_field_t fields[4];
    size_t n = 0;
#if SETUP_PORTAL_ENABLE_MQTT_FIELDS
    setup_portal_fields_mqtt(&fields[n], /*visible=*/true);
    n += 3;
#endif

    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "My Device";
    cfg.device_address = "0x…";          /* optional */
    cfg.timeout_ms = SETUP_PORTAL_DEFAULT_TIMEOUT_MS; /* or 0 for revoke */
    cfg.fields = n ? fields : NULL;
    cfg.field_count = n;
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
| `setup_portal_boot_begin()` | Load NVS (`setup_boot`), apply power-cycle logic (if enabled), arm 10 s clear timer |
| `setup_portal_should_open()` | `stay_portal` set (revoke or triple cycle) |
| `setup_portal_request_next_boot(reason)` | Force portal on next boot |
| `setup_portal_clear_stay()` | Clear flag (also done on Done / successful timeout escape) |
| `setup_portal_get_reason()` | `NONE` / `REVOKE` / `POWER_CYCLE` / `LOST_WIFI` (app-supplied via `request_next_boot`; same values as Web3E `PortalReason`) |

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
- **Garage door:** with `SETUP_PORTAL_ENABLE_MULTI_NETWORK=1`, pass `setup_portal_storage_web3e_eeprom_get()` as `cfg.storage` (WifiStore at EEPROM 33–827; KeyID 0–32 never touched).

`pass_provided == false` (or empty password field) means **keep the existing password**.


## Multi-network picker (Web3E 1.48 compatible)

Enable with `-DSETUP_PORTAL_ENABLE_MULTI_NETWORK=1` (PlatformIO) or `CONFIG_SETUP_PORTAL_ENABLE_MULTI_NETWORK=y` (menuconfig). Default **OFF**.

### Page

Same abilities as the AlphaWallet/Web3E 1.48 portal (`src/portal/CaptivePortal.cpp`):

- Title `<app_name> Setup`, subtitle (`cfg.subtitle`, default *Offline Wi-Fi reconfiguration*), and a **Device Address** box (`cfg.device_address`, or *(unavailable)*).
- Reason banner: *Portal opened: saved Wi-Fi networks not visible…* for `SETUP_PORTAL_REASON_LOST_WIFI`; *Setup portal held open (triple power-cycle). Saved Wi-Fi is kept…* for power-cycle (and as the default, like Web3E); a revoke variant for `SETUP_PORTAL_REASON_REVOKE`. Taken from `cfg.reason`, or `setup_portal_get_reason()` when `cfg.reason` is `NONE`.
- **Select Network**: scanned list (deduplicated by SSID, strongest RSSI, signal bars, `[locked]`), scan-status text and **Refresh Networks** (needs `SETUP_PORTAL_ENABLE_WIFI_SCAN`). One scan at start, then only on Refresh, as in Web3E.
- Password with **show/hide** toggle, **Add Network**.
- **Add Hidden Network**: SSID + password (empty = open network), **Add to List**.
- **Saved Networks** with **Remove** per entry. Entries show the SSID only (plus *(open)*); passwords and their lengths are never sent to the browser. Re-adding a saved SSID with a blank password keeps its saved password (*saved — leave blank to keep*); with a password it updates it.
- Optional fields (MQTT, custom) and firmware-supplied option checkboxes render under **Options** and are saved on Done.
- **Done - Save & Reboot**: refuses with *No networks saved…* when the list is empty; otherwise saves the fields, clears the stay flag and exits (restarts when `restart_on_done`).

Endpoints: `GET /` · `GET /scan` · `POST /refresh` · `POST /save` (`ssid`, `password`) · `GET /list` · `POST /remove` (`index`) · `POST /done`. Add / Remove are written to storage immediately (as Web3E did).

### Storage format (identical to Web3E 1.48 WifiStore)

Region image (EEPROM offset **33**, right after KeyID bytes 0–32; reserved through **827**):

| Bytes | Content |
|-------|---------|
| 0–3 | Magic `'W' 'I' 'F' 'I'` |
| 4 | Version `0x01` |
| 5… | Records in saved (= connect) order: `[ssidLen:1][ssid][pwLen:1][password]`, ssidLen 1–32, pwLen 0–64, no NULs |
| next 2 | Terminator `0x00 0x00` |
| next 4 | CRC32 (IEEE, reflected poly `0xEDB88320`, init `0xFFFFFFFF`, final xor) over magic…terminator, **little-endian** |

Max **8** networks → reserved size 5 + 8×(1+32+1+64) + 2 + 4 = **795** bytes (EEPROM 33–827; RpcPairStore starts at 828). Bytes after the CRC are left untouched on write. Validation is the same as Web3E `WifiStore::isValid` (magic, version, lengths, terminator, CRC); an invalid region reads as an empty list. Codec: `include/setup_portal_wifistore.h`. The host test (`test/host/test_wifistore.c`) checks a golden image, and the codec was cross-checked byte-for-byte against the Web3E 1.48 `WifiStore` / `ProvisioningWifiStore` sources.

Backends:

- `setup_portal_storage_web3e_eeprom_get()` (**Arduino only**): reads/writes that region in place through the Arduino `EEPROM` library, exactly like Web3E, so a door already provisioned by Web3E 1.48 keeps its networks after reflashing. It calls `EEPROM.begin(SETUP_PORTAL_WEB3E_EEPROM_SIZE)` (default **2048**, must equal Web3E `WEB3E_EEPROM_SIZE`; a smaller size truncates the NVS blob) only if EEPROM isn't already open at ≥ that size. Never writes KeyID (0–32) or Web3E RpcPairStore (828–1348). Single-network `load_wifi` maps to the first entry. Fields / checkboxes go to the NVS backend (`setup_portal` namespace); option checkboxes use the byte at EEPROM 1349 (see below).
- `setup_portal_storage_nvs_get()`: the same byte image as NVS blob key `wifistore` in the `setup_portal` namespace. If no blob exists yet, legacy single-network keys `ssid`/`wpass` are returned as a one-entry list.
- Your own: implement `load_networks` / `save_networks` in `setup_portal_storage_t`.

### Station side

```c
setup_portal_wifi_cred_t nets[SETUP_PORTAL_MAX_NETWORKS];
int n = setup_portal_get_networks(storage, nets, SETUP_PORTAL_MAX_NETWORKS); /* saved order */

/* Web3E WiFiConnection::setupWifi order: each cycle tries every saved network
 * in saved order (30 s each, 1 s gap, 2 s between cycles). Needs the Wi-Fi
 * driver started in STA/APSTA (Arduino: WiFi.mode(WIFI_STA)). No reboot on
 * failure — the caller decides. */
setup_portal_connect_saved(storage, 30000, 3);
```

The portal's idle-timeout probe also tries the saved networks in order (15 s each). Because the EEPROM format is unchanged, Web3E's own `WifiStore` / `WiFiConnection` keep reading the list too.

### Garage-door style usage (Arduino)

```cpp
#include <esp32_setup_portal.hpp>
Esp32SetupPortal portal;

portal.begin();
if (portal.shouldOpen()) {
    setup_portal_config_t cfg;
    setup_portal_config_init(&cfg);
    cfg.app_name = "Garage Door";
    cfg.subtitle = "Offline Wi-Fi reconfiguration (KeyID preserved)";
    static std::string addr = keyId->getAddress();   /* app derives it from KeyID; */
    cfg.device_address = addr.c_str();                /* the library never sees the key */
    cfg.storage = setup_portal_storage_web3e_eeprom_get();
    cfg.timeout_ms = 0;                               /* or SETUP_PORTAL_DEFAULT_TIMEOUT_MS */
    portal.run(cfg);
}
/* App-side lost-Wi-Fi logic can open the portal with the Web3E banner: */
portal.requestNextBoot(SETUP_PORTAL_REASON_LOST_WIFI);
```

`portal.setDeviceAddress(addr)` is an alternative to `cfg.device_address`. The library does no key handling or crypto (neither did the Web3E portal); it only displays the address string the app passes.

## Option checkboxes (firmware-supplied)

Up to **8** checkboxes whose labels come from the firmware, not the library (different firmwares offer different options, e.g. a diagnostics consent whose wording depends on what that firmware collects). All answers are stored in **one byte**: bit *i* = `options[i]`.

```c
static const setup_portal_option_t options[] = {
    /* label (HTML-escaped on the page)                                         default ticked */
    {"Send anonymous diagnostics (Wi-Fi connection and crash reports) to help improve this firmware", true},
    {"Another option", false},
};
cfg.options = options;
cfg.option_count = sizeof(options) / sizeof(options[0]);
```

- Rendered under **Options** on both the single-network and the multi-network page (form names `opt0`…`opt7`), and saved on **Done**. More than 8 entries: the extras are ignored (logged).
- Reading the result (any time, also outside a portal session):

```c
uint8_t bits = 0;
bool valid = false;
setup_portal_get_options(storage, &bits, &valid);   /* storage NULL = default NVS */
bits = setup_portal_options_resolve(options, 2, bits, valid); /* defaults if nothing stored */
bool send_diag = (bits & setup_portal_option_mask(0)) != 0;
```

  Arduino wrapper: `portal.options(&bits, &valid, storage)`, `portal.optionBit(i, defaultChecked, storage)`, `portal.setOptions(bits, storage)`.
- Bits of options a build does not show (index ≥ `option_count`) keep their stored value when Done is pressed.

### Where the byte is stored

| Backend | Location | "Nothing stored yet" (`valid = false`) |
|---------|----------|----------------------------------------|
| Web3E EEPROM (Arduino, multi-network) | **EEPROM 1349** — one byte after KeyID 0–32, WifiStore 33–827 and Web3E RpcPairStore 828–1348 (521 bytes reserved) | WifiStore region (33–827) invalid |
| NVS (default) | `u8` key `opts` in the storage namespace (`setup_portal`) | key `opts` absent |

**Why 1349 and not 828:** 828 is the first byte of Web3E `RpcPairStore` (cached signed public RPC pair: timestamp, chainId, URLs), which the garage door uses. The options byte sits at the first byte after that reserved region. The EEPROM image must be at least **1350** bytes (Web3E `WEB3E_EEPROM_SIZE` default 2048; the backend refuses to use a smaller open image).

**Validity rule (EEPROM):** a fresh Arduino EEPROM image is filled with **0xFF** (Arduino-ESP32 2.0.17 and 3.x), and 0xFF is also a legitimate value (all 8 options ticked). The byte therefore counts as stored only when the WifiStore region is valid — the portal writes both on Done. Consequence: a device upgraded from a build without options, whose WifiStore is valid, reads 0xFF = every option ticked. That matches a default-ticked diagnostics consent; if a device stored an *unticked* consent elsewhere (e.g. the old NVS key `diag`), the app must migrate it (the garage door does, see its README).

The WifiStore bytes themselves are unchanged: the options byte is outside 33–827, so Web3E 1.48 still reads and writes the list byte-for-byte. Host test: `test/host/test_options.c`.

## ESP-IDF integration

```yaml
# main/idf_component.yml
dependencies:
  ESP32-SetupPortal:
    git: https://github.com/JamesSmartCell/ESP32-SetupPortal.git
    version: "0.3.0"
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
    https://github.com/JamesSmartCell/ESP32-SetupPortal.git#v0.3.0
```

Example: `examples/arduino_basic` (**esp32dev**, Arduino-ESP32 3.x):

```bash
cd examples/arduino_basic
pio run -e esp32dev
pio run -e esp32dev_minimal
pio run -e esp32dev_multi
```

## Host unit tests

Pure logic (HTML escape, power-cycle counter, timeout state machine, WifiStore codec, option-checkbox bits):

```bash
make -C test/host test
```

## Licence

MIT — see [LICENSE](LICENSE).

## Behaviour references (not vendored)

Aligned with:

- AlphaWallet/Web3E Wi-Fi portal (`docs/WIFI_PORTAL.md`, triple power-cycle / revoke; 1.48 multi-network picker and WifiStore format) — **without** the lost-Wi-Fi watchdog
- JamesSmartCell/NFT-Gated-ESP-Control (5-minute idle timeout + saved-Wi-Fi IP verification)
- JamesSmartCell/ZigbeeGateway-ESP32C6 (ESP-IDF SoftAP captive portal + MQTT / diag fields)
