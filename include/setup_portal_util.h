#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/** Escape &, <, >, " for safe HTML attribute/text insertion. */
void setup_portal_html_escape(char *dst, size_t dst_sz, const char *src);

/** Escape " and \ for JSON string values; drops control chars. */
void setup_portal_json_escape(char *dst, size_t dst_sz, const char *src);

void setup_portal_url_decode(char *dst, size_t dst_sz, const char *src, size_t src_len);

/**
 * Extract a URL-encoded form field. Returns true if the key was present
 * (even when the value is empty).
 */
bool setup_portal_form_get(const char *body, const char *key, char *out, size_t out_sz);

#ifdef __cplusplus
}
#endif
