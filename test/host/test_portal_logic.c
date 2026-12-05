/**
 * Host unit tests for pure logic (no ESP-IDF).
 * Build: cc -I../../include -o test_portal_logic test_portal_logic.c \
 *          ../../src/setup_portal_util.c ../../src/setup_portal_boot_logic.c \
 *          ../../src/setup_portal_timeout.c && ./test_portal_logic
 */

#include <stdio.h>
#include <string.h>

#include "setup_portal_boot_logic.h"
#include "setup_portal_timeout.h"
#include "setup_portal_util.h"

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

static void test_html_escape(void)
{
    char out[64];
    setup_portal_html_escape(out, sizeof(out), "a&b<c>\"d'");
    expect_true(strcmp(out, "a&amp;b&lt;c&gt;&quot;d&#39;") == 0, "html escape entities");
    setup_portal_html_escape(out, sizeof(out), NULL);
    expect_true(out[0] == '\0', "html escape null src");
    setup_portal_html_escape(out, 4, "<<<<<<");
    expect_true(strlen(out) < 4, "html escape respects dest size");
}

static void test_form_get(void)
{
    char out[32];
    expect_true(setup_portal_form_get("ssid=Hello+World&wpass=a%2Fb", "ssid", out, sizeof(out)),
                "form get ssid present");
    expect_true(strcmp(out, "Hello World") == 0, "form urldecode plus/space");
    expect_true(setup_portal_form_get("ssid=Hello+World&wpass=a%2Fb", "wpass", out, sizeof(out)),
                "form get wpass present");
    expect_true(strcmp(out, "a/b") == 0, "form urldecode percent");
    expect_true(!setup_portal_form_get("ssid=x", "diag", out, sizeof(out)), "missing key false");
    expect_true(setup_portal_form_get("wpass=", "wpass", out, sizeof(out)), "empty value present");
    expect_true(out[0] == '\0', "empty value decoded empty");
}

static void test_boot_logic(void)
{
    setup_portal_boot_state_t st = {0};
    expect_true(!setup_portal_boot_logic_on_boot(&st, SETUP_PORTAL_RST_OTHER), "soft reset no count");
    expect_true(st.boot_count == 0, "count stays 0");

    expect_true(!setup_portal_boot_logic_on_boot(&st, SETUP_PORTAL_RST_POWER_ON), "boot 1");
    expect_true(st.boot_count == 1, "count 1");
    expect_true(!setup_portal_boot_logic_on_boot(&st, SETUP_PORTAL_RST_POWER_ON), "boot 2");
    expect_true(st.boot_count == 2, "count 2");
    expect_true(setup_portal_boot_logic_on_boot(&st, SETUP_PORTAL_RST_POWER_ON), "boot 3 opens");
    expect_true(st.stay_portal == 1, "stay set");
    expect_true(st.reason == SETUP_PORTAL_REASON_POWER_CYCLE, "power cycle reason");
    expect_true(st.boot_count == 0, "count reset after trip");

    expect_true(setup_portal_boot_logic_stable(&st, 9999) == false, "not stable yet");
    st.boot_count = 2;
    st.boot_count_cleared = false;
    expect_true(setup_portal_boot_logic_stable(&st, SETUP_PORTAL_STABLE_MS), "stable clears");
    expect_true(st.boot_count == 0, "count cleared");

    setup_portal_boot_logic_request(&st, SETUP_PORTAL_REASON_REVOKE);
    expect_true(setup_portal_boot_logic_should_open(&st), "revoke opens");
    setup_portal_boot_logic_clear_stay(&st);
    expect_true(!setup_portal_boot_logic_should_open(&st), "clear stay");
}

static void test_timeout(void)
{
    setup_portal_timeout_t t;
    setup_portal_timeout_init(&t, 0, 1000);
    expect_true(t.phase == SETUP_PORTAL_TO_DISABLED, "zero timeout disabled");
    expect_true(!setup_portal_timeout_tick(&t, 99999, false), "disabled never expires");

    setup_portal_timeout_init(&t, 5000, 1000);
    expect_true(!setup_portal_timeout_tick(&t, 3000, false), "not yet");
    expect_true(!setup_portal_timeout_tick(&t, 4000, true), "paused while client");
    expect_true(t.phase == SETUP_PORTAL_TO_PAUSED, "phase paused");
    expect_true(!setup_portal_timeout_tick(&t, 9000, false), "resume resets window");
    expect_true(setup_portal_timeout_tick(&t, 14000, false), "expires after idle");
    expect_true(t.phase == SETUP_PORTAL_TO_EXPIRED, "phase expired");
    expect_true(!setup_portal_timeout_tick(&t, 20000, false), "already expired");
}

int main(void)
{
    test_html_escape();
    test_form_get();
    test_boot_logic();
    test_timeout();
    if (g_failures) {
        printf("%d failure(s)\n", g_failures);
        return 1;
    }
    printf("all tests passed\n");
    return 0;
}
