/* Firmware-supplied option checkboxes: pure bit helpers (host-testable). */
#include "setup_portal_options.h"

uint8_t setup_portal_option_mask(unsigned index)
{
    return index < SETUP_PORTAL_MAX_OPTIONS ? (uint8_t)(1u << index) : 0;
}

uint8_t setup_portal_options_default_bits(const setup_portal_option_t *options, size_t count)
{
    uint8_t bits = 0;
    if (!options) {
        return 0;
    }
    if (count > SETUP_PORTAL_MAX_OPTIONS) {
        count = SETUP_PORTAL_MAX_OPTIONS;
    }
    for (size_t i = 0; i < count; ++i) {
        if (options[i].default_checked) {
            bits |= (uint8_t)(1u << i);
        }
    }
    return bits;
}

uint8_t setup_portal_options_resolve(const setup_portal_option_t *options, size_t count, uint8_t stored_bits,
                                     bool stored_valid)
{
    if (stored_valid) {
        return stored_bits;
    }
    return setup_portal_options_default_bits(options, count);
}

uint8_t setup_portal_options_apply(const setup_portal_option_t *options, size_t count, uint8_t stored_bits,
                                   bool stored_valid, const bool *checked)
{
    (void)options;
    if (count > SETUP_PORTAL_MAX_OPTIONS) {
        count = SETUP_PORTAL_MAX_OPTIONS;
    }
    uint8_t shown = 0;
    for (size_t i = 0; i < count; ++i) {
        shown |= (uint8_t)(1u << i);
    }
    uint8_t bits = stored_valid ? (uint8_t)(stored_bits & ~shown) : 0;
    if (checked) {
        for (size_t i = 0; i < count; ++i) {
            if (checked[i]) {
                bits |= (uint8_t)(1u << i);
            }
        }
    }
    return bits;
}
