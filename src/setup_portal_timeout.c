#include "setup_portal_timeout.h"

void setup_portal_timeout_init(setup_portal_timeout_t *t, uint32_t timeout_ms, uint32_t now_ms)
{
    if (!t) {
        return;
    }
    t->timeout_ms = timeout_ms;
    t->idle_started_ms = now_ms;
    t->phase = (timeout_ms == 0) ? SETUP_PORTAL_TO_DISABLED : SETUP_PORTAL_TO_RUNNING;
}

bool setup_portal_timeout_tick(setup_portal_timeout_t *t, uint32_t now_ms, bool ap_has_client)
{
    if (!t || t->phase == SETUP_PORTAL_TO_DISABLED || t->phase == SETUP_PORTAL_TO_EXPIRED) {
        return false;
    }

    if (ap_has_client) {
        t->phase = SETUP_PORTAL_TO_PAUSED;
        t->idle_started_ms = now_ms;
        return false;
    }

    if (t->phase == SETUP_PORTAL_TO_PAUSED) {
        t->phase = SETUP_PORTAL_TO_RUNNING;
        t->idle_started_ms = now_ms;
        return false;
    }

    uint32_t elapsed = now_ms - t->idle_started_ms;
    if (elapsed >= t->timeout_ms) {
        t->phase = SETUP_PORTAL_TO_EXPIRED;
        return true;
    }
    return false;
}
