#pragma once

/**
 * Web3E 1.48 WifiStore-compatible multi-network record format.
 *
 * Byte-for-byte the layout written by AlphaWallet/Web3E 1.48
 * (src/WifiStore.h, src/portal/ProvisioningWifiStore.cpp), so a device that
 * already has networks saved by Web3E keeps them after reflashing:
 *
 *   EEPROM offset 33 (SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET), right after KeyID 0-32:
 *   [0..3]  magic 'W' 'I' 'F' 'I'
 *   [4]     version 0x01
 *   [5..]   records, in saved order: [ssidLen:1][ssid][pwLen:1][password]
 *           ssidLen 1..32, pwLen 0..64 (0 = open network), no NUL bytes stored
 *   then    terminator 0x00 0x00
 *   then    CRC32 (IEEE 802.3, reflected 0xEDB88320, init 0xFFFFFFFF, final xor)
 *           over magic..terminator inclusive, stored little-endian
 *
 *   Max 8 networks -> reserved region 5 + 8*(1+32+1+64) + 2 + 4 = 795 bytes
 *   (EEPROM 33..827). Bytes after the CRC are left untouched on write.
 *
 * Only compiled when SETUP_PORTAL_ENABLE_MULTI_NETWORK=1.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include "setup_portal_config.h"

#ifdef __cplusplus
extern "C" {
#endif

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK

#define SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET 33 /* KeyID owns 0-32 */
#define SETUP_PORTAL_WIFISTORE_MAGIC_SIZE    4
#define SETUP_PORTAL_WIFISTORE_VERSION       1
#define SETUP_PORTAL_WIFISTORE_HEADER_SIZE   5
#define SETUP_PORTAL_WIFISTORE_TERM_SIZE     2
#define SETUP_PORTAL_WIFISTORE_CRC_SIZE      4

/* Matches Web3E MAX_WIFI_NETWORKS. Changing it changes the reserved region size. */
#ifndef SETUP_PORTAL_MAX_NETWORKS
#define SETUP_PORTAL_MAX_NETWORKS 8
#endif

#define SETUP_PORTAL_SSID_MAX     32
#define SETUP_PORTAL_PASSWORD_MAX 64

/** Reserved region size (795 bytes for 8 networks, same as Web3E WIFI_MAX_STORAGE_SIZE). */
#define SETUP_PORTAL_WIFISTORE_MAX_SIZE                                                                   \
    (SETUP_PORTAL_WIFISTORE_HEADER_SIZE +                                                                 \
     (SETUP_PORTAL_MAX_NETWORKS * (1 + SETUP_PORTAL_SSID_MAX + 1 + SETUP_PORTAL_PASSWORD_MAX)) +          \
     SETUP_PORTAL_WIFISTORE_TERM_SIZE + SETUP_PORTAL_WIFISTORE_CRC_SIZE)

/** Same fields as Web3E `struct WifiCredential` (in-RAM only; not the stored layout). */
typedef struct {
    char ssid[SETUP_PORTAL_SSID_MAX + 1];
    char password[SETUP_PORTAL_PASSWORD_MAX + 1];
    uint8_t ssid_len;
    uint8_t pw_len;
} setup_portal_wifi_cred_t;

/** CRC32 used by Web3E WifiStore (standard CRC-32; "123456789" -> 0xCBF43926). */
uint32_t setup_portal_wifistore_crc32(const uint8_t *data, size_t len);

/**
 * Validate (magic, version, lengths, terminator, CRC — same checks as Web3E
 * WifiStore::isValid) and decode a region image. Returns the number of
 * networks (0..max), or -1 if the image is not a valid WifiStore.
 */
int setup_portal_wifistore_decode(const uint8_t *img, size_t img_len, setup_portal_wifi_cred_t *out, int max);

/**
 * Encode networks into a region image (header, records, terminator, CRC).
 * Returns bytes written, or 0 on invalid input / too small buffer.
 * Same rules as Web3E ProvisioningWifiStore::writeNetworks.
 */
size_t setup_portal_wifistore_encode(const setup_portal_wifi_cred_t *in, int count, uint8_t *img, size_t img_len);

/** Fill a credential from C strings. Returns false on bad lengths. */
bool setup_portal_wifi_cred_set(setup_portal_wifi_cred_t *c, const char *ssid, const char *password);

/**
 * List edit used by the portal "Add Network" button: if ssid is already saved,
 * update its password when pass_provided (else keep it); otherwise append.
 * Returns new count, or -1 when full / invalid.
 */
int setup_portal_wifi_list_upsert(setup_portal_wifi_cred_t *list, int count, int max, const char *ssid,
                                  const char *password, bool pass_provided);

/** Remove entry index (shifts the rest up, preserving order). Returns new count or -1. */
int setup_portal_wifi_list_remove(setup_portal_wifi_cred_t *list, int count, int index);

#endif /* SETUP_PORTAL_ENABLE_MULTI_NETWORK */

#ifdef __cplusplus
}
#endif
