#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    SETUP_PORTAL_TO_RUNNING = 0,
    SETUP_PORTAL_TO_PAUSED = 1,   /* station associated with SoftAP */
    SETUP_PORTAL_TO_EXPIRED = 2,
    SETUP_PORTAL_TO_DISABLED = 3, /* timeout_ms == 0 */
} setup_portal_timeout_phase_t;

typedef struct {
    uint32_t timeout_ms;      /* 0 = never expire */
    uint32_t idle_started_ms; /* millis when idle window (re)started */
    setup_portal_timeout_phase_t phase;
} setup_portal_timeout_t;

void setup_portal_timeout_init(setup_portal_timeout_t *t, uint32_t timeout_ms, uint32_t now_ms);

/**
 * Advance the idle timer. Call periodically with current millis and whether
 * any station is associated with the SoftAP.
 *
 * Returns true when the idle timeout has just expired (transition into EXPIRED).
 * While a station is connected the timer is paused (idle_started_ms reset).
 */
bool setup_portal_timeout_tick(setup_portal_timeout_t *t, uint32_t now_ms, bool ap_has_client);

#ifdef __cplusplus
}
#endif
