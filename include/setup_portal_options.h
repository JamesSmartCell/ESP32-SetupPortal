#pragma once

/**
 * Firmware-supplied option checkboxes (up to 8), stored as one byte.
 *
 * The firmware passes an array of option labels (setup_portal_config_t.options);
 * option i is bit i of the stored byte (bit 0 = options[0]). The library has no
 * built-in option text, so each firmware supplies its own (e.g. a diagnostics
 * consent label) and can leave options out entirely.
 *
 * Where the byte lives:
 * - Web3E EEPROM backend (Arduino, multi-network): EEPROM offset
 *   SETUP_PORTAL_OPTIONS_EEPROM_OFFSET. It is NOT 828: Web3E RpcPairStore (the
 *   cached public RPC pair) starts at 828 and reserves 828..1348, so the options
 *   byte is the first byte after that region, 1349.
 * - NVS backend: u8 key "opts" in the storage namespace ("setup_portal").
 *
 * Validity: the byte has no marker of its own. A fresh Arduino EEPROM image is
 * filled with 0xFF, and 0xFF is also a legitimate value (all 8 options ticked),
 * so for the EEPROM backend the byte counts as stored only when the WifiStore
 * region (EEPROM 33..827) is valid AND the byte was written together with it by
 * the portal's Done — this is approximated by "WifiStore valid" (see README:
 * a device upgraded from a build without options reads 0xFF = all ticked, which
 * matches the previous default-ticked diagnostics consent). The NVS backend
 * reports valid when the "opts" key exists.
 */

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>


#ifdef __cplusplus
extern "C" {
#endif

#define SETUP_PORTAL_MAX_OPTIONS 8

/* Web3E layout: KeyID 0..32, WifiStore 33..827, RpcPairStore 828..1348. */
#define SETUP_PORTAL_WEB3E_RPC_PAIR_OFFSET   828
#define SETUP_PORTAL_WEB3E_RPC_PAIR_MAX_SIZE 521
#define SETUP_PORTAL_OPTIONS_EEPROM_OFFSET \
    (SETUP_PORTAL_WEB3E_RPC_PAIR_OFFSET + SETUP_PORTAL_WEB3E_RPC_PAIR_MAX_SIZE) /* 1349 */

/** One firmware-supplied checkbox. */
typedef struct {
    const char *label;    /* UI text (HTML-escaped when rendered) */
    bool default_checked; /* shown when nothing is stored yet */
} setup_portal_option_t;

/** Bit mask for option index (0..7); 0 for index >= 8. */
uint8_t setup_portal_option_mask(unsigned index);

/** Byte built from the per-option defaults (bit i = options[i].default_checked). */
uint8_t setup_portal_options_default_bits(const setup_portal_option_t *options, size_t count);

/**
 * Resolve the effective bits: stored_bits when stored_valid, otherwise the
 * defaults. Bits above count are returned as stored (or 0 when not valid).
 */
uint8_t setup_portal_options_resolve(const setup_portal_option_t *options, size_t count, uint8_t stored_bits,
                                     bool stored_valid);

/**
 * Apply the user's choices from a submitted form: for each option i < count,
 * bit i = checked[i]. Bits i >= count keep their previous value (stored_bits
 * when stored_valid, else 0), so options a build does not show are preserved.
 */
uint8_t setup_portal_options_apply(const setup_portal_option_t *options, size_t count, uint8_t stored_bits,
                                   bool stored_valid, const bool *checked);

#ifdef __cplusplus
}
#endif
