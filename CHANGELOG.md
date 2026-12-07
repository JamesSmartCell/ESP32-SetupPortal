# Changelog

## 0.2.0

### Added
- `SETUP_PORTAL_ENABLE_MULTI_NETWORK` (Kconfig `CONFIG_SETUP_PORTAL_ENABLE_MULTI_NETWORK`, or `-D`; default **OFF**): Web3E 1.48-style multi-network picker — scanned list with Refresh + scan status, password show/hide, Add Network, Add Hidden Network (open allowed), Saved Networks with Remove, "Done - Save & Reboot", reason banner, subtitle and Device Address box. Optional fields (diag consent, MQTT, custom) still work.
- Web3E WifiStore-compatible codec (`setup_portal_wifistore.h`): magic `WIFI`, version 1, ≤ 8 length-prefixed records, `00 00` terminator, little-endian CRC32 — byte-identical to Web3E 1.48.
- Storage: `load_networks` / `save_networks` members; NVS backend stores the WifiStore image as blob `wifistore` (migrates legacy `ssid`/`wpass`); Arduino `setup_portal_storage_web3e_eeprom_get()` backend at EEPROM 33–827 (KeyID 0–32 untouched).
- `setup_portal_get_networks()`, `setup_portal_set_networks()`, `setup_portal_connect_saved()` (Web3E ordered connect); C++ `networks()`, `connectSaved()`, `setDeviceAddress()`.
- `setup_portal_config_t.subtitle` and `.reason`; `SETUP_PORTAL_REASON_LOST_WIFI` (= 3, as in Web3E; app-supplied — there is still no lost-Wi-Fi watchdog).
- Examples: Arduino `esp32dev_multi`; IDF `sdkconfig.defaults.multi`. CI builds multi on/off for both, plus the WifiStore host test.

### Changed
- Scan task exits promptly on Done and `setup_portal_run()` waits for it before freeing state (fixes a possible use-after-free).
- Option-field rendering / saving factored into shared helpers (single-network page output unchanged).

## 0.1.0
- Initial release: SoftAP captive portal, optional fields, feature flags, power-cycle trigger, idle timeout with saved-Wi-Fi probe.
