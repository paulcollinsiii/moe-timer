#include <string.h>
#include <unity.h>

#include "../../main/alarm_ring.c"

#define T0 1800000000u /* an arbitrary alarm instance */

static alarm_rtc_t st;
static alarm_cfg_t cfg;
static const alarm_day_cfg_t day = {.on = true, .hhmm = 645, .tone = 4, .art = 7};

void setUp(void) {
    memset(&st, 0, sizeof st);
    st.version = ALARM_RTC_VERSION;
    memset(&cfg, 0, sizeof cfg);
    cfg.snooze_min = 9;
    cfg.ring_min = 2;
    cfg.rerings = 3;
}
void tearDown(void) {}

void test_due_at_alarm_minute(void) {
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0, T0, &day));
    TEST_ASSERT_EQUAL_UINT32(T0, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
    TEST_ASSERT_EQUAL_UINT8(7, st.art);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
}

void test_not_due_before_alarm(void) {
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 - 1, T0, &day));
}

void test_due_inside_grace(void) {
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0 + ALARM_FIRE_GRACE_SEC - 1, T0, &day));
}

void test_not_due_after_grace(void) {
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 301, T0, &day));
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + ALARM_FIRE_GRACE_SEC, T0, &day));
}

void test_not_due_when_no_alarm(void) {
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0, 0, &day));
}

void test_not_due_when_handled(void) {
    st.last_handled_wall = T0;
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 10, T0, &day));
}

void test_snoozed_due_at_ring_at(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 539, 0, &day));
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0 + 540, 0, &day));
    /* a snoozed ring is not bound by the fire grace */
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0 + 540 + 1000, 0, &day));
}

void test_snoozed_due_keeps_captured_tone(void) {
    alarm_ring_due(&st, T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_day_cfg_t other = {.on = true, .hhmm = 100, .tone = 9, .art = 9};
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0 + 5 + 540, 0, &other));
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
    TEST_ASSERT_EQUAL_UINT8(7, st.art);
}

void test_snooze_sets_ring_at_now_plus_snooze_min(void) {
    alarm_ring_due(&st, T0, T0, &day);
    TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + 7, ALARM_RES_SNOOZE));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0 + 7 + 9 * 60, st.ring_at);
    TEST_ASSERT_EQUAL_UINT32(T0, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_manual_snooze_does_not_count_timeouts(void) {
    alarm_ring_due(&st, T0, T0, &day);
    for (int i = 0; i < 20; i++)
        TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + i, ALARM_RES_SNOOZE));
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_timeout_auto_snoozes_until_rerings_then_missed(void) {
    alarm_ring_due(&st, T0, T0, &day);
    for (int i = 0; i < 3; i++)
        TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + 120 * (i + 1), ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(3, st.timeouts);
    TEST_ASSERT_EQUAL(ALARM_OUT_MISSED, alarm_ring_after(&st, &cfg, T0 + 5000, ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
}

void test_timeout_then_manual_snooze_keeps_the_count(void) {
    alarm_ring_due(&st, T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    alarm_ring_after(&st, &cfg, T0 + 700, ALARM_RES_SNOOZE);
    TEST_ASSERT_EQUAL_UINT8(1, st.timeouts);
}

void test_rerings_zero_first_timeout_missed(void) {
    cfg.rerings = 0;
    alarm_ring_due(&st, T0, T0, &day);
    TEST_ASSERT_EQUAL(ALARM_OUT_MISSED, alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
}

void test_dismiss_marks_handled_and_idle(void) {
    alarm_ring_due(&st, T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    TEST_ASSERT_EQUAL(ALARM_OUT_DISMISSED, alarm_ring_after(&st, &cfg, T0 + 700, ALARM_RES_DISMISS));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 701, T0, &day));
}

void test_dismiss_snoozed(void) {
    alarm_ring_due(&st, T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_ring_dismiss_snoozed(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 6, T0, &day));
}

void test_missed_instance_never_refires_in_grace(void) {
    cfg.rerings = 0;
    alarm_ring_due(&st, T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 130, T0, &day));
}

void test_wake_wall_prefers_snooze(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_EQUAL_UINT32(T0 + 540, alarm_ring_wake_wall(&st, T0 + 86400));
}

void test_wake_wall_idle_uses_next_alarm(void) {
    TEST_ASSERT_EQUAL_UINT32(T0 + 86400, alarm_ring_wake_wall(&st, T0 + 86400));
    TEST_ASSERT_EQUAL_UINT32(0, alarm_ring_wake_wall(&st, 0));
}

void test_wake_wall_skips_handled_instance(void) {
    st.last_handled_wall = T0;
    TEST_ASSERT_EQUAL_UINT32(0, alarm_ring_wake_wall(&st, T0));
}

void test_sched_from_is_grace_lookback_but_past_handled(void) {
    TEST_ASSERT_EQUAL_INT64((time_t)T0 - ALARM_FIRE_GRACE_SEC, alarm_ring_sched_from(&st, T0));
    st.last_handled_wall = T0 - 100;
    TEST_ASSERT_EQUAL_INT64((time_t)T0 - 99, alarm_ring_sched_from(&st, T0));
    st.last_handled_wall = T0 - 1000;
    TEST_ASSERT_EQUAL_INT64((time_t)T0 - ALARM_FIRE_GRACE_SEC, alarm_ring_sched_from(&st, T0));
    /* a never-handled struct must not underflow near the epoch */
    memset(&st, 0, sizeof st);
    TEST_ASSERT_EQUAL_INT64(0, alarm_ring_sched_from(&st, 10));
}

void test_guard_zeroes_wrong_version(void) {
    st.version = 0;
    st.phase = ALARM_PH_SNOOZED;
    st.ring_at = 5;
    st.last_handled_wall = 9;
    alarm_ring_guard(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_RTC_VERSION, st.version);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(0, st.ring_at);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_guard_keeps_current_version(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.ring_at = 5;
    alarm_ring_guard(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(5, st.ring_at);
}

void test_consumed_override_only_for_its_instance(void) {
    st.alarm_wall = T0;
    cfg.override_wall = T0;
    TEST_ASSERT_TRUE(alarm_ring_consumed_override(&st, &cfg));
    cfg.override_wall = T0 + 86400;
    TEST_ASSERT_FALSE(alarm_ring_consumed_override(&st, &cfg));
    cfg.override_wall = 0;
    st.alarm_wall = 0;
    TEST_ASSERT_FALSE(alarm_ring_consumed_override(&st, &cfg));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_due_at_alarm_minute);
    RUN_TEST(test_not_due_before_alarm);
    RUN_TEST(test_due_inside_grace);
    RUN_TEST(test_not_due_after_grace);
    RUN_TEST(test_not_due_when_no_alarm);
    RUN_TEST(test_not_due_when_handled);
    RUN_TEST(test_snoozed_due_at_ring_at);
    RUN_TEST(test_snoozed_due_keeps_captured_tone);
    RUN_TEST(test_snooze_sets_ring_at_now_plus_snooze_min);
    RUN_TEST(test_manual_snooze_does_not_count_timeouts);
    RUN_TEST(test_timeout_auto_snoozes_until_rerings_then_missed);
    RUN_TEST(test_timeout_then_manual_snooze_keeps_the_count);
    RUN_TEST(test_rerings_zero_first_timeout_missed);
    RUN_TEST(test_dismiss_marks_handled_and_idle);
    RUN_TEST(test_dismiss_snoozed);
    RUN_TEST(test_missed_instance_never_refires_in_grace);
    RUN_TEST(test_wake_wall_prefers_snooze);
    RUN_TEST(test_wake_wall_idle_uses_next_alarm);
    RUN_TEST(test_wake_wall_skips_handled_instance);
    RUN_TEST(test_sched_from_is_grace_lookback_but_past_handled);
    RUN_TEST(test_guard_zeroes_wrong_version);
    RUN_TEST(test_guard_keeps_current_version);
    RUN_TEST(test_consumed_override_only_for_its_instance);
    return UNITY_END();
}
