/**
 * Host tests for firmware-supplied option checkboxes: bit layout, defaults /
 * validity rule, preservation of options a build does not show, and that the
 * WifiStore bytes (EEPROM 33..827) are unchanged by the options feature.
 */
#include <stdio.h>
#include <string.h>

#include "setup_portal_options.h"
#include "setup_portal_wifistore.h"

static int g_failures;

static void expect_true(int cond, const char *msg)
{
    if (!cond) {
        printf("FAIL: %s\n", msg);
        g_failures++;
    } else {
        printf("ok: %s\n", msg);
    }
}

static const uint8_t k_golden[] = {0x57, 0x49, 0x46, 0x49, 0x01, 0x04, 0x48, 0x6F, 0x6D, 0x65, 0x02, 0x70, 0x77,
                                   0x04, 0x4F, 0x70, 0x65, 0x6E, 0x00, 0x00, 0x00, 0xA0, 0x98, 0x9D, 0x30};

int main(void)
{
    /* Layout: options byte after RpcPairStore (828..1348). */
    expect_true(SETUP_PORTAL_MAX_OPTIONS == 8, "max 8 options");
    expect_true(SETUP_PORTAL_OPTIONS_EEPROM_OFFSET == 1349, "options byte at EEPROM 1349");
    expect_true(SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET + SETUP_PORTAL_WIFISTORE_MAX_SIZE ==
                    SETUP_PORTAL_WEB3E_RPC_PAIR_OFFSET,
                "RpcPairStore starts right after WifiStore (828)");

    /* Bit i = option i. */
    for (unsigned i = 0; i < 8; ++i) {
        expect_true(setup_portal_option_mask(i) == (1u << i), "mask bit i = option i");
    }
    expect_true(setup_portal_option_mask(8) == 0, "mask index 8 = 0");

    const setup_portal_option_t opts[3] = {
        {"Send diagnostics", true},
        {"Option 2", false},
        {"Option 3", true},
    };
    expect_true(setup_portal_options_default_bits(opts, 3) == 0x05, "defaults -> bits 0 and 2");
    expect_true(setup_portal_options_default_bits(NULL, 3) == 0, "no options -> 0");

    /* Validity rule: not stored -> defaults; stored -> stored byte. */
    expect_true(setup_portal_options_resolve(opts, 3, 0xFF, false) == 0x05, "invalid stored byte -> defaults");
    expect_true(setup_portal_options_resolve(opts, 3, 0x00, false) == 0x05, "invalid (0x00) -> defaults");
    expect_true(setup_portal_options_resolve(opts, 3, 0x02, true) == 0x02, "valid stored byte used");
    expect_true(setup_portal_options_resolve(opts, 3, 0xFF, true) == 0xFF,
                "fresh EEPROM 0xFF with valid WifiStore = all ticked");

    /* Form apply. */
    const bool c_all[3] = {true, true, true};
    const bool c_none[3] = {false, false, false};
    const bool c_one[3] = {false, true, false};
    expect_true(setup_portal_options_apply(opts, 3, 0, false, c_all) == 0x07, "apply all ticked, nothing stored");
    expect_true(setup_portal_options_apply(opts, 3, 0xFF, false, c_none) == 0x00,
                "apply none ticked, nothing stored -> 0");
    expect_true(setup_portal_options_apply(opts, 3, 0x05, true, c_one) == 0x02, "apply one ticked");
    expect_true(setup_portal_options_apply(opts, 3, 0xF8, true, c_all) == 0xFF,
                "bits of options not shown (>= count) preserved");
    expect_true(setup_portal_options_apply(opts, 3, 0xF8, true, c_none) == 0xF8,
                "hidden bits preserved when shown ones unticked");
    expect_true(setup_portal_options_apply(opts, 1, 0xFE, true, c_none) == 0xFE,
                "one shown option: other 7 bits preserved");

    /* Round trip through the byte: store then resolve. */
    uint8_t stored = setup_portal_options_apply(opts, 3, 0, false, c_one);
    expect_true(setup_portal_options_resolve(opts, 3, stored, true) == 0x02, "store/resolve round trip");

    /* WifiStore unchanged. Model the EEPROM image 0..2047, fresh = 0xFF. */
    static uint8_t ee[2048];
    memset(ee, 0xFF, sizeof(ee));
    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    int n = setup_portal_wifistore_decode(k_golden, sizeof(k_golden), list, SETUP_PORTAL_MAX_NETWORKS);
    size_t len = setup_portal_wifistore_encode(list, n, &ee[SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET],
                                               SETUP_PORTAL_WIFISTORE_MAX_SIZE);
    expect_true(len == sizeof(k_golden) && memcmp(&ee[33], k_golden, len) == 0, "WifiStore golden written at 33");
    static uint8_t before[2048];
    memcpy(before, ee, sizeof(ee));
    /* Portal Done: write the options byte only. */
    ee[SETUP_PORTAL_OPTIONS_EEPROM_OFFSET] = setup_portal_options_apply(opts, 3, 0, false, c_one);
    expect_true(memcmp(before, ee, SETUP_PORTAL_OPTIONS_EEPROM_OFFSET) == 0,
                "bytes 0..1348 (KeyID, WifiStore, RpcPairStore) unchanged");
    expect_true(memcmp(before + 1350, ee + 1350, sizeof(ee) - 1350) == 0, "bytes after 1349 unchanged");
    expect_true(ee[1349] == 0x02, "options byte written at 1349");
    expect_true(setup_portal_wifistore_decode(&ee[33], SETUP_PORTAL_WIFISTORE_MAX_SIZE, list,
                                              SETUP_PORTAL_MAX_NETWORKS) == 2,
                "WifiStore still valid after options write");

    if (g_failures) {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("all options tests passed\n");
    return 0;
}
