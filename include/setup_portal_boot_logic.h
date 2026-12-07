#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#ifndef SETUP_PORTAL_TRIPLE_THRESHOLD
#define SETUP_PORTAL_TRIPLE_THRESHOLD 3
#endif

#ifndef SETUP_PORTAL_STABLE_MS
#define SETUP_PORTAL_STABLE_MS 10000u
#endif

typedef enum {
    SETUP_PORTAL_REASON_NONE = 0,
    SETUP_PORTAL_REASON_REVOKE = 1,
    SETUP_PORTAL_REASON_POWER_CYCLE = 2,
    /* App-supplied (e.g. its own "no saved network visible" logic). Same value
     * as Web3E PORTAL_REASON_LOST_WIFI; the library has no lost-Wi-Fi watchdog. */
    SETUP_PORTAL_REASON_LOST_WIFI = 3,
} setup_portal_reason_t;

typedef enum {
    SETUP_PORTAL_RST_OTHER = 0,
    SETUP_PORTAL_RST_POWER_ON = 1, /* ESP_RST_POWERON / ESP_RST_EXT */
} setup_portal_rst_kind_t;

typedef struct {
    uint8_t boot_count;
    uint8_t stay_portal;
    setup_portal_reason_t reason;
    bool boot_count_cleared;
} setup_portal_boot_state_t;

/**
 * Apply one boot to the power-cycle counter.
 *
 * Only POWER_ON / EXT resets increment. Soft/panic/WDT/brownout do not.
 * Reaching SETUP_PORTAL_TRIPLE_THRESHOLD sets stay_portal + POWER_CYCLE reason
 * and resets the counter.
 *
 * Returns true if the portal must open this boot.
 */
bool setup_portal_boot_logic_on_boot(setup_portal_boot_state_t *st,
                                     setup_portal_rst_kind_t rst);

/** True once uptime reaches SETUP_PORTAL_STABLE_MS (clears boot_count). */
bool setup_portal_boot_logic_stable(setup_portal_boot_state_t *st, uint32_t uptime_ms);

/** Programmatic revoke / force-portal for next (or current) boot. */
void setup_portal_boot_logic_request(setup_portal_boot_state_t *st, setup_portal_reason_t reason);

void setup_portal_boot_logic_clear_stay(setup_portal_boot_state_t *st);

bool setup_portal_boot_logic_should_open(const setup_portal_boot_state_t *st);

#ifdef __cplusplus
}
#endif
