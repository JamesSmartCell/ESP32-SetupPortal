#include "setup_portal_wifistore.h"

#if SETUP_PORTAL_ENABLE_MULTI_NETWORK

#include <string.h>

static const uint8_t WIFI_MAGIC[SETUP_PORTAL_WIFISTORE_MAGIC_SIZE] = {'W', 'I', 'F', 'I'};

uint32_t setup_portal_wifistore_crc32(const uint8_t *data, size_t len)
{
    /* Bitwise form of Web3E's crc32_table (poly 0xEDB88320) — identical output. */
    uint32_t crc = 0xFFFFFFFFu;
    for (size_t i = 0; i < len; ++i) {
        crc ^= data[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
        }
    }
    return ~crc;
}

int setup_portal_wifistore_decode(const uint8_t *img, size_t img_len, setup_portal_wifi_cred_t *out, int max)
{
    if (!img || img_len < SETUP_PORTAL_WIFISTORE_HEADER_SIZE + SETUP_PORTAL_WIFISTORE_TERM_SIZE +
                              SETUP_PORTAL_WIFISTORE_CRC_SIZE) {
        return -1;
    }
    if (img_len > SETUP_PORTAL_WIFISTORE_MAX_SIZE) {
        img_len = SETUP_PORTAL_WIFISTORE_MAX_SIZE;
    }
    if (memcmp(img, WIFI_MAGIC, sizeof(WIFI_MAGIC)) != 0) {
        return -1;
    }
    if (img[SETUP_PORTAL_WIFISTORE_MAGIC_SIZE] != SETUP_PORTAL_WIFISTORE_VERSION) {
        return -1;
    }

    /* Walk records exactly like Web3E WifiStore::isValid (data bound = region - CRC). */
    const size_t data_limit = img_len - SETUP_PORTAL_WIFISTORE_CRC_SIZE;
    size_t off = SETUP_PORTAL_WIFISTORE_HEADER_SIZE;
    int count = 0;
    bool term = false;
    while (off + 2 <= data_limit) {
        uint8_t ssid_len = img[off++];
        if (ssid_len == 0) {
            uint8_t pw_len = img[off++];
            if (pw_len == 0) {
                term = true;
                break;
            }
            return -1;
        }
        if (ssid_len > SETUP_PORTAL_SSID_MAX || off + ssid_len + 1 > data_limit) {
            return -1;
        }
        const uint8_t *ssid = &img[off];
        off += ssid_len;
        uint8_t pw_len = img[off++];
        if (pw_len > SETUP_PORTAL_PASSWORD_MAX || off + pw_len > data_limit) {
            return -1;
        }
        const uint8_t *pw = &img[off];
        off += pw_len;
        if (out && count < max) {
            memset(&out[count], 0, sizeof(out[count]));
            memcpy(out[count].ssid, ssid, ssid_len);
            memcpy(out[count].password, pw, pw_len);
            out[count].ssid_len = ssid_len;
            out[count].pw_len = pw_len;
        }
        count++;
    }
    if (!term || off + SETUP_PORTAL_WIFISTORE_CRC_SIZE > img_len) {
        return -1;
    }
    uint32_t calc = setup_portal_wifistore_crc32(img, off);
    uint32_t stored = (uint32_t)img[off] | ((uint32_t)img[off + 1] << 8) | ((uint32_t)img[off + 2] << 16) |
                      ((uint32_t)img[off + 3] << 24);
    if (calc != stored) {
        return -1;
    }
    /* Web3E readNetworks stops at maxCount (MAX_WIFI_NETWORKS). */
    return count < max ? count : max;
}

size_t setup_portal_wifistore_encode(const setup_portal_wifi_cred_t *in, int count, uint8_t *img, size_t img_len)
{
    if (!img || count < 0 || count > SETUP_PORTAL_MAX_NETWORKS || (count > 0 && !in)) {
        return 0;
    }
    size_t need = SETUP_PORTAL_WIFISTORE_HEADER_SIZE + SETUP_PORTAL_WIFISTORE_TERM_SIZE +
                  SETUP_PORTAL_WIFISTORE_CRC_SIZE;
    for (int i = 0; i < count; ++i) {
        if (in[i].ssid_len == 0 || in[i].ssid_len > SETUP_PORTAL_SSID_MAX ||
            in[i].pw_len > SETUP_PORTAL_PASSWORD_MAX) {
            return 0;
        }
        need += 2u + in[i].ssid_len + in[i].pw_len;
    }
    if (need > img_len) {
        return 0;
    }
    size_t off = 0;
    memcpy(img, WIFI_MAGIC, sizeof(WIFI_MAGIC));
    off += sizeof(WIFI_MAGIC);
    img[off++] = SETUP_PORTAL_WIFISTORE_VERSION;
    for (int i = 0; i < count; ++i) {
        img[off++] = in[i].ssid_len;
        memcpy(&img[off], in[i].ssid, in[i].ssid_len);
        off += in[i].ssid_len;
        img[off++] = in[i].pw_len;
        memcpy(&img[off], in[i].password, in[i].pw_len);
        off += in[i].pw_len;
    }
    img[off++] = 0x00;
    img[off++] = 0x00;
    uint32_t crc = setup_portal_wifistore_crc32(img, off);
    for (int i = 0; i < 4; ++i) {
        img[off++] = (uint8_t)((crc >> (i * 8)) & 0xFF);
    }
    return off;
}

bool setup_portal_wifi_cred_set(setup_portal_wifi_cred_t *c, const char *ssid, const char *password)
{
    if (!c || !ssid) {
        return false;
    }
    size_t sl = strlen(ssid);
    size_t pl = password ? strlen(password) : 0;
    if (sl == 0 || sl > SETUP_PORTAL_SSID_MAX || pl > SETUP_PORTAL_PASSWORD_MAX) {
        return false;
    }
    memset(c, 0, sizeof(*c));
    memcpy(c->ssid, ssid, sl);
    if (pl) {
        memcpy(c->password, password, pl);
    }
    c->ssid_len = (uint8_t)sl;
    c->pw_len = (uint8_t)pl;
    return true;
}

int setup_portal_wifi_list_upsert(setup_portal_wifi_cred_t *list, int count, int max, const char *ssid,
                                  const char *password, bool pass_provided)
{
    if (!list || !ssid || count < 0) {
        return -1;
    }
    for (int i = 0; i < count; ++i) {
        if (strcmp(list[i].ssid, ssid) == 0) {
            if (pass_provided) {
                setup_portal_wifi_cred_t tmp;
                if (!setup_portal_wifi_cred_set(&tmp, ssid, password)) {
                    return -1;
                }
                list[i] = tmp;
                memset(&tmp, 0, sizeof(tmp));
            }
            return count;
        }
    }
    if (count >= max || count >= SETUP_PORTAL_MAX_NETWORKS) {
        return -1;
    }
    if (!setup_portal_wifi_cred_set(&list[count], ssid, pass_provided ? password : "")) {
        return -1;
    }
    return count + 1;
}

int setup_portal_wifi_list_remove(setup_portal_wifi_cred_t *list, int count, int index)
{
    if (!list || index < 0 || index >= count) {
        return -1;
    }
    for (int i = index; i < count - 1; ++i) {
        list[i] = list[i + 1];
    }
    memset(&list[count - 1], 0, sizeof(list[count - 1]));
    return count - 1;
}

#endif /* SETUP_PORTAL_ENABLE_MULTI_NETWORK */
