#include "setup_portal_util.h"

#include <string.h>

void setup_portal_html_escape(char *dst, size_t dst_sz, const char *src)
{
    if (!dst || dst_sz == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src) {
        return;
    }
    size_t di = 0;
    for (size_t i = 0; src[i] && di + 1 < dst_sz; ++i) {
        const char *rep = NULL;
        switch (src[i]) {
        case '&':
            rep = "&amp;";
            break;
        case '<':
            rep = "&lt;";
            break;
        case '>':
            rep = "&gt;";
            break;
        case '"':
            rep = "&quot;";
            break;
        case '\'':
            rep = "&#39;";
            break;
        default:
            dst[di++] = src[i];
            continue;
        }
        size_t rl = strlen(rep);
        if (di + rl >= dst_sz) {
            break;
        }
        memcpy(dst + di, rep, rl);
        di += rl;
    }
    dst[di] = '\0';
}

void setup_portal_json_escape(char *dst, size_t dst_sz, const char *src)
{
    if (!dst || dst_sz == 0) {
        return;
    }
    dst[0] = '\0';
    if (!src) {
        return;
    }
    size_t di = 0;
    for (size_t i = 0; src[i] && di + 2 < dst_sz; ++i) {
        unsigned char c = (unsigned char)src[i];
        if (c < 0x20) {
            continue;
        }
        if (c == '"' || c == '\\') {
            dst[di++] = '\\';
            if (di + 1 >= dst_sz) {
                break;
            }
        }
        dst[di++] = (char)c;
    }
    dst[di] = '\0';
}

static int hex_nibble(char c)
{
    if (c >= '0' && c <= '9') {
        return c - '0';
    }
    if (c >= 'a' && c <= 'f') {
        return c - 'a' + 10;
    }
    if (c >= 'A' && c <= 'F') {
        return c - 'A' + 10;
    }
    return -1;
}

void setup_portal_url_decode(char *dst, size_t dst_sz, const char *src, size_t src_len)
{
    if (!dst || dst_sz == 0) {
        return;
    }
    size_t di = 0;
    if (!src) {
        dst[0] = '\0';
        return;
    }
    for (size_t i = 0; i < src_len && di + 1 < dst_sz; ++i) {
        if (src[i] == '+') {
            dst[di++] = ' ';
        } else if (src[i] == '%' && i + 2 < src_len) {
            int hi = hex_nibble(src[i + 1]);
            int lo = hex_nibble(src[i + 2]);
            if (hi >= 0 && lo >= 0) {
                dst[di++] = (char)((hi << 4) | lo);
                i += 2;
            }
        } else {
            dst[di++] = src[i];
        }
    }
    dst[di] = '\0';
}

bool setup_portal_form_get(const char *body, const char *key, char *out, size_t out_sz)
{
    if (out && out_sz) {
        out[0] = '\0';
    }
    if (!body || !key || !out || out_sz == 0) {
        return false;
    }
    size_t klen = strlen(key);
    const char *p = body;
    while (p && *p) {
        if ((p == body || p[-1] == '&') && strncmp(p, key, klen) == 0 && p[klen] == '=') {
            const char *val = p + klen + 1;
            const char *end = strchr(val, '&');
            size_t n = end ? (size_t)(end - val) : strlen(val);
            setup_portal_url_decode(out, out_sz, val, n);
            return true;
        }
        p = strchr(p, '&');
        if (p) {
            p++;
        }
    }
    return false;
}
