#pragma once

/**
 * Compile-time feature flags for ESP32-SetupPortal.
 *
 * ESP-IDF: set via menuconfig (component Kconfig → CONFIG_SETUP_PORTAL_*).
 * Arduino/PlatformIO: pass -DSETUP_PORTAL_*=0|1 in build_flags (our Kconfig is N/A).
 *
 * Explicit -DSETUP_PORTAL_* always wins. Otherwise, if this component's Kconfig
 * was loaded (CONFIG_SETUP_PORTAL_KCONFIG), map CONFIG_* from sdkconfig.h.
 * Otherwise apply the defaults below (Arduino / host).
 *
 * Do not treat a bare Arduino sdkconfig.h (CONFIG_IDF_TARGET only) as our
 * Kconfig — that would force default-ON features off.
 */

#if defined(__has_include)
#  if __has_include("sdkconfig.h")
#    include "sdkconfig.h"
#  endif
#endif

/* ---- DHCP option 114 captive-portal URI (RFC 8910). Default OFF. ---- */
#ifndef SETUP_PORTAL_DHCP_CAPTIVE_URI
#  ifdef CONFIG_SETUP_PORTAL_DHCP_CAPTIVE_URI
#    define SETUP_PORTAL_DHCP_CAPTIVE_URI 1
#  else
#    define SETUP_PORTAL_DHCP_CAPTIVE_URI 0
#  endif
#endif

/* ---- Built-in MQTT host/user/password helpers. Default ON. ---- */
#ifndef SETUP_PORTAL_ENABLE_MQTT_FIELDS
#  ifdef CONFIG_SETUP_PORTAL_ENABLE_MQTT_FIELDS
#    define SETUP_PORTAL_ENABLE_MQTT_FIELDS 1
#  elif defined(CONFIG_SETUP_PORTAL_KCONFIG)
#    define SETUP_PORTAL_ENABLE_MQTT_FIELDS 0
#  else
#    define SETUP_PORTAL_ENABLE_MQTT_FIELDS 1
#  endif
#endif

/* ---- Diagnostics consent checkbox helper. Default ON. ---- */
#ifndef SETUP_PORTAL_ENABLE_DIAG_CONSENT
#  ifdef CONFIG_SETUP_PORTAL_ENABLE_DIAG_CONSENT
#    define SETUP_PORTAL_ENABLE_DIAG_CONSENT 1
#  elif defined(CONFIG_SETUP_PORTAL_KCONFIG)
#    define SETUP_PORTAL_ENABLE_DIAG_CONSENT 0
#  else
#    define SETUP_PORTAL_ENABLE_DIAG_CONSENT 1
#  endif
#endif

/* ---- SoftAP Wi-Fi network scan list. Default ON. ---- */
#ifndef SETUP_PORTAL_ENABLE_WIFI_SCAN
#  ifdef CONFIG_SETUP_PORTAL_ENABLE_WIFI_SCAN
#    define SETUP_PORTAL_ENABLE_WIFI_SCAN 1
#  elif defined(CONFIG_SETUP_PORTAL_KCONFIG)
#    define SETUP_PORTAL_ENABLE_WIFI_SCAN 0
#  else
#    define SETUP_PORTAL_ENABLE_WIFI_SCAN 1
#  endif
#endif

/* ---- Triple power-cycle portal trigger. Default ON. ---- */
#ifndef SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER
#  ifdef CONFIG_SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER
#    define SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER 1
#  elif defined(CONFIG_SETUP_PORTAL_KCONFIG)
#    define SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER 0
#  else
#    define SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER 1
#  endif
#endif

/* ---- Multi-network picker (Web3E 1.48 WifiStore-compatible). Default OFF. ---- */
#ifndef SETUP_PORTAL_ENABLE_MULTI_NETWORK
#  ifdef CONFIG_SETUP_PORTAL_ENABLE_MULTI_NETWORK
#    define SETUP_PORTAL_ENABLE_MULTI_NETWORK 1
#  else
#    define SETUP_PORTAL_ENABLE_MULTI_NETWORK 0
#  endif
#endif

/*
 * Resolve whether DHCP option 114 can be compiled on this toolchain.
 * Named ESP_NETIF_CAPTIVEPORTAL_URI exists from ESP-IDF 5.4+.
 * Arduino-ESP32 3.x prebuilts typically omit it — compile out with a warning.
 */
#ifndef SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL
#  if SETUP_PORTAL_DHCP_CAPTIVE_URI
#    if defined(ARDUINO) || defined(ARDUINO_ARCH_ESP32)
#      ifndef SETUP_PORTAL_DHCP_CAPTIVE_URI_FORCE
#        warning "SETUP_PORTAL_DHCP_CAPTIVE_URI: Arduino esp_netif lacks CAPTIVEPORTAL_URI; compiling option 114 out (DNS+HTTP captive remains)"
#        define SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL 0
#      else
#        define SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL 1
#      endif
#    else
#      if defined(__has_include)
#        if __has_include("esp_idf_version.h")
#          include "esp_idf_version.h"
#        endif
#      endif
#      if defined(ESP_IDF_VERSION) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 0))
#        define SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL 1
#      else
#        warning "SETUP_PORTAL_DHCP_CAPTIVE_URI needs ESP-IDF >= 5.4 (ESP_NETIF_CAPTIVEPORTAL_URI); compiling out"
#        define SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL 0
#      endif
#    endif
#  else
#    define SETUP_PORTAL_DHCP_CAPTIVE_URI_IMPL 0
#  endif
#endif
