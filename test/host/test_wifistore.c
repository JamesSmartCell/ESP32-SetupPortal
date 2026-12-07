/**
 * Host tests for the Web3E 1.48 WifiStore-compatible codec.
 * Golden image: magic "WIFI", v1, ("Home","pw"), ("Open",""), 00 00, CRC32 LE
 * (CRC independently computed with Python zlib.crc32).
 */
#include <stdio.h>
#include <string.h>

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
    const uint8_t chk[] = "123456789";
    expect_true(setup_portal_wifistore_crc32(chk, 9) == 0xCBF43926u, "crc32 check value");
    expect_true(SETUP_PORTAL_WIFISTORE_MAX_SIZE == 795, "region size 795 (EEPROM 33..827)");
    expect_true(SETUP_PORTAL_WIFISTORE_EEPROM_OFFSET + SETUP_PORTAL_WIFISTORE_MAX_SIZE == 828, "region ends at 828");

    setup_portal_wifi_cred_t list[SETUP_PORTAL_MAX_NETWORKS];
    memset(list, 0, sizeof(list));
    int n = setup_portal_wifistore_decode(k_golden, sizeof(k_golden), list, SETUP_PORTAL_MAX_NETWORKS);
    expect_true(n == 2, "decode golden count");
    expect_true(strcmp(list[0].ssid, "Home") == 0 && strcmp(list[0].password, "pw") == 0, "decode golden #1");
    expect_true(strcmp(list[1].ssid, "Open") == 0 && list[1].pw_len == 0, "decode golden #2 open");

    uint8_t img[SETUP_PORTAL_WIFISTORE_MAX_SIZE];
    memset(img, 0xEE, sizeof(img));
    size_t len = setup_portal_wifistore_encode(list, n, img, sizeof(img));
    expect_true(len == sizeof(k_golden) && memcmp(img, k_golden, len) == 0, "encode byte-identical to golden");
    expect_true(img[len] == 0xEE, "bytes after CRC untouched");

    /* Trailing garbage after the CRC is ignored, like Web3E. */
    expect_true(setup_portal_wifistore_decode(img, sizeof(img), list, SETUP_PORTAL_MAX_NETWORKS) == 2,
                "decode full region with trailing bytes");

    uint8_t bad[sizeof(k_golden)];
    memcpy(bad, k_golden, sizeof(bad));
    bad[7] ^= 1;
    expect_true(setup_portal_wifistore_decode(bad, sizeof(bad), list, 8) == -1, "crc mismatch rejected");
    memcpy(bad, k_golden, sizeof(bad));
    bad[4] = 2;
    expect_true(setup_portal_wifistore_decode(bad, sizeof(bad), list, 8) == -1, "bad version rejected");
    memset(bad, 0, sizeof(bad));
    expect_true(setup_portal_wifistore_decode(bad, sizeof(bad), list, 8) == -1, "blank region rejected");
    memset(bad, 0xFF, sizeof(bad));
    expect_true(setup_portal_wifistore_decode(bad, sizeof(bad), list, 8) == -1, "erased region rejected");

    /* Empty list: header + terminator + CRC (Web3E clearNetworks). */
    len = setup_portal_wifistore_encode(NULL, 0, img, sizeof(img));
    expect_true(len == 11, "empty list encodes to 11 bytes");
    expect_true(setup_portal_wifistore_decode(img, len, list, 8) == 0, "empty list decodes to 0");

    /* Max 8 x (32 + 64) fills the region exactly. */
    setup_portal_wifi_cred_t full[SETUP_PORTAL_MAX_NETWORKS];
    char s[33], p[65];
    for (int i = 0; i < SETUP_PORTAL_MAX_NETWORKS; ++i) {
        memset(s, 'A' + i, 32);
        s[32] = 0;
        memset(p, 'a' + i, 64);
        p[64] = 0;
        setup_portal_wifi_cred_set(&full[i], s, p);
    }
    len = setup_portal_wifistore_encode(full, SETUP_PORTAL_MAX_NETWORKS, img, sizeof(img));
    expect_true(len == 795, "8 max-length networks = 795 bytes");
    expect_true(setup_portal_wifistore_decode(img, len, list, 8) == 8, "decode 8");
    expect_true(setup_portal_wifistore_encode(full, 9, img, sizeof(img)) == 0, "9 networks refused");

    /* List edits. */
    memset(list, 0, sizeof(list));
    n = 0;
    n = setup_portal_wifi_list_upsert(list, n, 8, "A", "p1", true);
    n = setup_portal_wifi_list_upsert(list, n, 8, "B", "", false);
    expect_true(n == 2 && list[1].pw_len == 0, "append open network");
    n = setup_portal_wifi_list_upsert(list, n, 8, "A", "", false);
    expect_true(n == 2 && strcmp(list[0].password, "p1") == 0, "re-add blank keeps password");
    n = setup_portal_wifi_list_upsert(list, n, 8, "A", "p2", true);
    expect_true(n == 2 && strcmp(list[0].password, "p2") == 0, "re-add with password updates");
    n = setup_portal_wifi_list_remove(list, n, 0);
    expect_true(n == 1 && strcmp(list[0].ssid, "B") == 0, "remove shifts order");
    expect_true(setup_portal_wifi_list_remove(list, n, 5) == -1, "remove bad index");
    n = SETUP_PORTAL_MAX_NETWORKS;
    expect_true(setup_portal_wifi_list_upsert(full, n, 8, "new", "x", true) == -1, "full list refused");
    expect_true(!setup_portal_wifi_cred_set(&list[0], "", "x"), "empty ssid refused");

    if (g_failures) {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("all wifistore tests passed\n");
    return 0;
}
