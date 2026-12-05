#include "setup_portal_boot_logic.h"
#include "setup_portal_config.h"

bool setup_portal_boot_logic_on_boot(setup_portal_boot_state_t *st, setup_portal_rst_kind_t rst)
{
    if (!st) {
        return false;
    }

    if (st->stay_portal) {
        return true;
    }

#if !SETUP_PORTAL_ENABLE_POWER_CYCLE_TRIGGER
    (void)rst;
    return false;
#else
    if (rst != SETUP_PORTAL_RST_POWER_ON) {
        return false;
    }

    if (st->boot_count < 0xFF) {
        st->boot_count++;
    }
    st->boot_count_cleared = false;

    if (st->boot_count >= SETUP_PORTAL_TRIPLE_THRESHOLD) {
        st->boot_count = 0;
        st->stay_portal = 1;
        st->reason = SETUP_PORTAL_REASON_POWER_CYCLE;
        return true;
    }
    return false;
#endif
}

bool setup_portal_boot_logic_stable(setup_portal_boot_state_t *st, uint32_t uptime_ms)
{
    if (!st || st->boot_count_cleared) {
        return false;
    }
    if (uptime_ms < SETUP_PORTAL_STABLE_MS) {
        return false;
    }
    st->boot_count = 0;
    st->boot_count_cleared = true;
    return true;
}

void setup_portal_boot_logic_request(setup_portal_boot_state_t *st, setup_portal_reason_t reason)
{
    if (!st) {
        return;
    }
    st->stay_portal = 1;
    st->reason = reason == SETUP_PORTAL_REASON_NONE ? SETUP_PORTAL_REASON_REVOKE : reason;
}

void setup_portal_boot_logic_clear_stay(setup_portal_boot_state_t *st)
{
    if (!st) {
        return;
    }
    st->stay_portal = 0;
    st->reason = SETUP_PORTAL_REASON_NONE;
}

bool setup_portal_boot_logic_should_open(const setup_portal_boot_state_t *st)
{
    return st && st->stay_portal != 0;
}
