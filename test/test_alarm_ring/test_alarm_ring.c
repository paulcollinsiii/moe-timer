#include <string.h>
#include <unity.h>

#include "../../main/alarm_event.c"
#include "../../main/alarm_ring.c"
#include "config_validate.h" /* CFG_BOUND_ALARM_CARD_HI */

#define T0 1800000000u /* an arbitrary alarm instance */

static alarm_rtc_t st;
static alarm_cfg_t cfg;
static const alarm_day_cfg_t day = {.on = true, .hhmm = 645, .tone = 4};

void setUp(void) {
    memset(&st, 0, sizeof st);
    st.version = ALARM_RTC_VERSION;
    memset(&cfg, 0, sizeof cfg);
    cfg.snooze_min = 9;
    cfg.ring_min = 2;
    cfg.rerings = 3;
}
void tearDown(void) {}

/* due() with the missed-instance out-param ignored. */
static bool due(time_t now, uint32_t next_alarm, const alarm_day_cfg_t *d) {
    return alarm_ring_due(&st, now, next_alarm, d, NULL);
}

void test_due_at_alarm_minute(void) {
    TEST_ASSERT_TRUE(due(T0, T0, &day));
    TEST_ASSERT_EQUAL_UINT32(T0, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
}

void test_not_due_before_alarm(void) {
    TEST_ASSERT_FALSE(due(T0 - 1, T0, &day));
}

void test_due_inside_grace(void) {
    TEST_ASSERT_TRUE(due(T0 + ALARM_FIRE_GRACE_SEC - 1, T0, &day));
}

void test_not_due_after_grace(void) {
    TEST_ASSERT_FALSE(due(T0 + 301, T0, &day));
    TEST_ASSERT_FALSE(due(T0 + ALARM_FIRE_GRACE_SEC, T0, &day));
}

void test_not_due_when_no_alarm(void) {
    TEST_ASSERT_FALSE(due(T0, 0, &day));
}

void test_not_due_when_handled(void) {
    st.last_handled_wall = T0;
    TEST_ASSERT_FALSE(due(T0 + 10, T0, &day));
}

void test_snoozed_due_at_ring_at(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_FALSE(due(T0 + 539, 0, &day));
    TEST_ASSERT_TRUE(due(T0 + 540, 0, &day));
    /* a snoozed ring is bound by the fire grace past ring_at */
    TEST_ASSERT_TRUE(due(T0 + 540 + ALARM_FIRE_GRACE_SEC - 1, 0, &day));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
}

void test_snoozed_too_late_is_silently_missed(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    uint32_t missed = 99;
    TEST_ASSERT_FALSE(alarm_ring_due(&st, T0 + 540 + ALARM_FIRE_GRACE_SEC, 0, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(T0, missed);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT32(0, st.ring_at);
}

void test_snoozed_too_late_falls_through_to_due_next_alarm(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    uint32_t next = T0 + 86400;
    uint32_t missed = 0;
    TEST_ASSERT_TRUE(alarm_ring_due(&st, next + 10, next, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(T0, missed);
    TEST_ASSERT_EQUAL_UINT32(next, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
}

void test_missed_out_is_zero_when_nothing_missed(void) {
    uint32_t missed = 99;
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0, T0, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(0, missed);
    missed = 99;
    st.phase = ALARM_PH_SNOOZED;
    st.ring_at = T0 + 540;
    TEST_ASSERT_TRUE(alarm_ring_due(&st, T0 + 541, 0, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(0, missed);
}

void test_snoozed_superseded_by_next_instance(void) {
    /* snoozed 06:45 instance (ring_at 06:54) while the 06:50 override is due */
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    st.tone = 1;
    uint32_t next = T0 + 300; /* a distinct, later instance */
    uint32_t missed = 0;
    TEST_ASSERT_TRUE(alarm_ring_due(&st, next + 1, next, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(T0, missed);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT32(next, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
}

void test_snoozed_not_superseded_before_next_instance(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_FALSE(due(T0 + 100, T0 + 300, &day));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_snoozed_same_instance_is_not_superseding(void) {
    /* next_alarm still reporting the snoozed instance itself (grace lookback) */
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_FALSE(due(T0 + 100, T0, &day));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
}

void test_snoozed_due_keeps_captured_tone(void) {
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_day_cfg_t other = {.on = true, .hhmm = 100, .tone = 9};
    TEST_ASSERT_TRUE(due(T0 + 5 + 540, 0, &other));
    TEST_ASSERT_EQUAL_UINT8(4, st.tone);
}

/* The ramp is captured with the tone, so a snoozed re-ring sounds like the
   instance that was snoozed even when next_alarm now points at another day type. */
void test_ramp_is_captured_with_the_tone(void) {
    alarm_day_cfg_t d = {.on = true, .hhmm = 645, .tone = 4, .vol_start = 20, .vol_max = 120, .ramp_s = 45};
    TEST_ASSERT_TRUE(due(T0, T0, &d));
    TEST_ASSERT_EQUAL_UINT16(20, st.vol_start);
    TEST_ASSERT_EQUAL_UINT16(120, st.vol_max);
    TEST_ASSERT_EQUAL_UINT16(45, st.ramp_s);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_day_cfg_t other = {.on = true, .hhmm = 100, .tone = 9, .vol_start = 1, .vol_max = 2, .ramp_s = 3};
    TEST_ASSERT_TRUE(due(T0 + 5 + 540, 0, &other));
    TEST_ASSERT_EQUAL_UINT16(20, st.vol_start);
    TEST_ASSERT_EQUAL_UINT16(120, st.vol_max);
    TEST_ASSERT_EQUAL_UINT16(45, st.ramp_s);
}

void test_snooze_sets_ring_at_now_plus_snooze_min(void) {
    due(T0, T0, &day);
    TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + 7, ALARM_RES_SNOOZE));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0 + 7 + 9 * 60, st.ring_at);
    TEST_ASSERT_EQUAL_UINT32(T0, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_manual_snooze_does_not_count_timeouts(void) {
    due(T0, T0, &day);
    for (int i = 0; i < 20; i++)
        TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + i, ALARM_RES_SNOOZE));
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
}

void test_timeout_auto_snoozes_until_rerings_then_missed(void) {
    due(T0, T0, &day);
    for (int i = 0; i < 3; i++)
        TEST_ASSERT_EQUAL(ALARM_OUT_SNOOZED, alarm_ring_after(&st, &cfg, T0 + 120 * (i + 1), ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT8(3, st.timeouts);
    TEST_ASSERT_EQUAL(ALARM_OUT_MISSED, alarm_ring_after(&st, &cfg, T0 + 5000, ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
}

void test_manual_snooze_resets_the_timeout_count(void) {
    /* "rerings" counts consecutive unattended rings: a press resets it */
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    alarm_ring_after(&st, &cfg, T0 + 700, ALARM_RES_SNOOZE);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
}

void test_rerings_zero_first_timeout_missed(void) {
    cfg.rerings = 0;
    due(T0, T0, &day);
    TEST_ASSERT_EQUAL(ALARM_OUT_MISSED, alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT));
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
}

void test_dismiss_marks_handled_and_idle(void) {
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    TEST_ASSERT_EQUAL(ALARM_OUT_DISMISSED, alarm_ring_after(&st, &cfg, T0 + 700, ALARM_RES_DISMISS));
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_FALSE(due(T0 + 701, T0, &day));
}

void test_dismiss_snoozed(void) {
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_ring_dismiss_snoozed(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(0, st.timeouts);
    TEST_ASSERT_FALSE(due(T0 + 6, T0, &day));
}

void test_missed_instance_never_refires_in_grace(void) {
    cfg.rerings = 0;
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 120, ALARM_RES_TIMEOUT);
    TEST_ASSERT_FALSE(due(T0 + 130, T0, &day));
}

void test_wake_wall_prefers_snooze(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_EQUAL_UINT32(T0 + 540, alarm_ring_wake_wall(&st, T0 + 86400));
    /* the snoozed instance itself reported by next_alarm changes nothing */
    TEST_ASSERT_EQUAL_UINT32(T0 + 540, alarm_ring_wake_wall(&st, T0));
    TEST_ASSERT_EQUAL_UINT32(T0 + 540, alarm_ring_wake_wall(&st, 0));
}

void test_wake_wall_snoozed_takes_earlier_next_alarm(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    TEST_ASSERT_EQUAL_UINT32(T0 + 300, alarm_ring_wake_wall(&st, T0 + 300));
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
    alarm_event_push(&st.evt, ALARM_EVT_RINGING, 7, 8);
    alarm_ring_guard(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_RTC_VERSION, st.version);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
    TEST_ASSERT_EQUAL_UINT32(0, st.ring_at);
    TEST_ASSERT_EQUAL_UINT32(0, st.last_handled_wall);
    TEST_ASSERT_EQUAL_UINT8(0, st.evt.n); /* a foreign image's queue is not ours to publish */
}

void test_guard_keeps_current_version(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.ring_at = 5;
    alarm_event_push(&st.evt, ALARM_EVT_SNOOZED, 7, 8);
    alarm_ring_guard(&st);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(5, st.ring_at);
    TEST_ASSERT_EQUAL_UINT8(1, st.evt.n);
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

void test_dismiss_clears_consumed_override(void) {
    /* ring path: dismiss leaves alarm_wall in place, so the check still works;
       D-wake path (dismiss_snoozed) likewise */
    cfg.override_wall = T0;
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_SNOOZE);
    alarm_ring_dismiss_snoozed(&st);
    TEST_ASSERT_TRUE(alarm_ring_consumed_override(&st, &cfg));
    memset(&st, 0, sizeof st);
    st.version = ALARM_RTC_VERSION;
    due(T0, T0, &day);
    alarm_ring_after(&st, &cfg, T0 + 5, ALARM_RES_DISMISS);
    TEST_ASSERT_TRUE(alarm_ring_consumed_override(&st, &cfg));
}

/* ---- the pre-alarm wake and window ---------------------------------------- */

void test_sleep_wakes_at_prealarm_lead(void) {
    /* An alarm an hour off with a 10 minute lead: the wake the sleep plans for
       is the lead, not the alarm. */
    TEST_ASSERT_EQUAL_UINT32(T0 - 600, alarm_ring_plan_wall(&st, T0, 10, T0 - 3600));
}

void test_lead_zero_no_prewake(void) {
    TEST_ASSERT_EQUAL_UINT32(T0, alarm_ring_plan_wall(&st, T0, 0, T0 - 3600));
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 0, T0 - 300));
}

void test_plan_wall_inside_the_lead_or_done_is_the_alarm(void) {
    /* already inside the lead: the next wake is the alarm itself (or a tick) */
    TEST_ASSERT_EQUAL_UINT32(T0, alarm_ring_plan_wall(&st, T0, 10, T0 - 300));
    /* the window ran for this instance: no second one */
    st.prealarm_wall = T0;
    TEST_ASSERT_EQUAL_UINT32(T0, alarm_ring_plan_wall(&st, T0, 10, T0 - 3600));
    /* a different instance is unaffected */
    TEST_ASSERT_EQUAL_UINT32(T0 + 86400 - 600, alarm_ring_plan_wall(&st, T0 + 86400, 10, T0 + 3600));
}

void test_plan_wall_passes_none_and_snooze_through(void) {
    TEST_ASSERT_EQUAL_UINT32(0, alarm_ring_plan_wall(&st, 0, 10, T0 - 3600));
    /* a snooze end is a ring, not an alarm to warn about */
    st.phase = ALARM_PH_SNOOZED;
    TEST_ASSERT_EQUAL_UINT32(T0, alarm_ring_plan_wall(&st, T0, 10, T0 - 3600));
}

void test_prewake_due_only_inside_the_lead_with_the_headroom_left(void) {
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0 - 601));
    TEST_ASSERT_TRUE(alarm_prewake_due(&st, T0, 10, T0 - 600));
    TEST_ASSERT_TRUE(alarm_prewake_due(&st, T0, 10, T0 - 300));
    /* the headroom is the whole worst-case window: with less left the alarm
       rings on time instead, and no window can run into the sound */
    TEST_ASSERT_TRUE(alarm_prewake_due(&st, T0, 10, T0 - ALARM_PREWAKE_MIN_WINDOW_SEC));
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0 - ALARM_PREWAKE_MIN_WINDOW_SEC + 1));
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0));
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, 0, 10, T0 - 300));
}

/* A lead too short to fit the worst-case window never gets one. */
void test_a_one_minute_lead_never_gets_a_prewake_window(void) {
    TEST_ASSERT_TRUE(60 < ALARM_PREWAKE_MIN_WINDOW_SEC);
    for (int s = 60; s >= 0; s--)
        TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 1, T0 - s));
}

void test_prewake_not_due_when_done_or_snoozed(void) {
    st.prealarm_wall = T0;
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0 - 300));
    st.prealarm_wall = 0;
    st.phase = ALARM_PH_SNOOZED;
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0 - 300));
}

/* ---- the Good-morning card's lifetime ------------------------------------- */

void test_card_arm_sets_the_deadline_and_zero_arms_nothing(void) {
    alarm_ring_card_arm(&st, T0, 30);
    TEST_ASSERT_EQUAL_UINT32(T0 + 1800, st.card_until);
    TEST_ASSERT_TRUE(alarm_ring_card_up(&st, T0));
    TEST_ASSERT_TRUE(alarm_ring_card_up(&st, T0 + 1799));
    TEST_ASSERT_FALSE(alarm_ring_card_up(&st, T0 + 1800)); /* the revert wake itself */
    TEST_ASSERT_FALSE(alarm_ring_card_up(&st, T0 + 9999));

    memset(&st, 0, sizeof st);
    st.version = ALARM_RTC_VERSION;
    alarm_ring_card_arm(&st, T0, 0); /* no card configured */
    TEST_ASSERT_EQUAL_UINT32(0, st.card_until);
    TEST_ASSERT_FALSE(alarm_ring_card_up(&st, T0));
}

void test_card_arm_at_the_longest_setting(void) {
    alarm_ring_card_arm(&st, T0, CFG_BOUND_ALARM_CARD_HI);
    TEST_ASSERT_EQUAL_UINT32(T0 + 240u * 60u, st.card_until);
}

/* The next instance ringing ends the card and clears what it knew of the
   last one's timer. */
void test_a_new_instance_clears_the_card_and_the_interrupted_flag(void) {
    st.card_until = T0 + 600;
    st.timer_interrupted = 1;
    TEST_ASSERT_TRUE(due(T0 + 86400, T0 + 86400, &day));
    TEST_ASSERT_EQUAL_UINT32(0, st.card_until);
    TEST_ASSERT_EQUAL_UINT8(0, st.timer_interrupted);
}

/* A snoozed instance ringing again is the SAME instance: the timer it paused
   on its first ring stays the reason there is no card. */
void test_a_re_ring_keeps_the_interrupted_flag(void) {
    TEST_ASSERT_TRUE(due(T0, T0, &day));
    st.timer_interrupted = 1;
    st.phase = ALARM_PH_SNOOZED;
    st.ring_at = T0 + 540;
    TEST_ASSERT_TRUE(due(T0 + 540, T0, &day));
    TEST_ASSERT_EQUAL_UINT8(1, st.timer_interrupted);
}

void test_a_dismissal_leaves_the_interrupted_flag_for_the_wake_to_read(void) {
    TEST_ASSERT_TRUE(due(T0, T0, &day));
    st.timer_interrupted = 1;
    TEST_ASSERT_EQUAL_INT(ALARM_OUT_DISMISSED, alarm_ring_after(&st, &cfg, T0 + 30, ALARM_RES_DISMISS));
    TEST_ASSERT_EQUAL_UINT8(1, st.timer_interrupted);
}

/* The sleep plan wakes for the card's end, so it reverts on time. */
void test_plan_wall_includes_the_cards_end(void) {
    st.card_until = T0 + 1800;
    /* no alarm at all: the card's end is the wake */
    TEST_ASSERT_EQUAL_UINT32(T0 + 1800, alarm_ring_plan_wall(&st, 0, 10, T0));
    /* the next alarm is a day off: the card still ends first */
    TEST_ASSERT_EQUAL_UINT32(T0 + 1800, alarm_ring_plan_wall(&st, T0 + 86400, 0, T0));
    /* an alarm before the card ends keeps its own wake (the lead included) */
    TEST_ASSERT_EQUAL_UINT32(T0 + 900, alarm_ring_plan_wall(&st, T0 + 900, 0, T0));
    TEST_ASSERT_EQUAL_UINT32(T0 + 300, alarm_ring_plan_wall(&st, T0 + 900, 10, T0));
    /* a deadline already passed is not a wake */
    TEST_ASSERT_EQUAL_UINT32(T0 + 86400, alarm_ring_plan_wall(&st, T0 + 86400, 0, T0 + 1800));
    st.card_until = 0;
    TEST_ASSERT_EQUAL_UINT32(0, alarm_ring_plan_wall(&st, 0, 10, T0));
}

/* Mutation round: the exact edges of the look-back, the supersede window, the
   lead instant and the pre-wake headroom. */
void test_sched_from_skips_handled_exactly_at_the_lookback(void) {
    /* handled == now - GRACE: that instance is already done, start one past it */
    st.last_handled_wall = T0;
    TEST_ASSERT_EQUAL_INT64((time_t)T0 + 1, alarm_ring_sched_from(&st, (time_t)T0 + ALARM_FIRE_GRACE_SEC));
}

void test_snoozed_not_superseded_by_an_instance_past_its_grace(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    const uint32_t next = T0 + 300;
    uint32_t missed = 99;
    /* the next instance's own grace has just ended: it is not what supersedes
       the snooze; the snoozed ring is simply due */
    TEST_ASSERT_TRUE(alarm_ring_due(&st, (time_t)next + ALARM_FIRE_GRACE_SEC, next, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(0, missed);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_SNOOZED, st.phase);
    TEST_ASSERT_EQUAL_UINT32(T0, st.alarm_wall);
}

void test_snoozed_superseded_at_the_exact_instant(void) {
    st.phase = ALARM_PH_SNOOZED;
    st.alarm_wall = T0;
    st.ring_at = T0 + 540;
    const uint32_t next = T0 + 300;
    uint32_t missed = 0;
    TEST_ASSERT_TRUE(alarm_ring_due(&st, next, next, &day, &missed));
    TEST_ASSERT_EQUAL_UINT32(T0, missed);
    TEST_ASSERT_EQUAL_UINT32(next, st.alarm_wall);
    TEST_ASSERT_EQUAL_UINT8(ALARM_PH_IDLE, st.phase);
}

void test_plan_wall_at_the_lead_instant_is_the_alarm(void) {
    /* now == alarm - lead: the pre-alarm is due THIS wake, never a wake planned at now */
    TEST_ASSERT_EQUAL_UINT32(T0, alarm_ring_plan_wall(&st, T0, 10, T0 - 600));
    TEST_ASSERT_EQUAL_UINT32(T0 - 600, alarm_ring_plan_wall(&st, T0, 10, T0 - 601));
}

void test_prewake_headroom_is_one_hundred_seconds(void) {
    TEST_ASSERT_TRUE(alarm_prewake_due(&st, T0, 10, T0 - 100));
    TEST_ASSERT_FALSE(alarm_prewake_due(&st, T0, 10, T0 - 99));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_sched_from_skips_handled_exactly_at_the_lookback);
    RUN_TEST(test_snoozed_not_superseded_by_an_instance_past_its_grace);
    RUN_TEST(test_snoozed_superseded_at_the_exact_instant);
    RUN_TEST(test_plan_wall_at_the_lead_instant_is_the_alarm);
    RUN_TEST(test_prewake_headroom_is_one_hundred_seconds);
    RUN_TEST(test_card_arm_sets_the_deadline_and_zero_arms_nothing);
    RUN_TEST(test_card_arm_at_the_longest_setting);
    RUN_TEST(test_a_new_instance_clears_the_card_and_the_interrupted_flag);
    RUN_TEST(test_a_re_ring_keeps_the_interrupted_flag);
    RUN_TEST(test_a_dismissal_leaves_the_interrupted_flag_for_the_wake_to_read);
    RUN_TEST(test_plan_wall_includes_the_cards_end);
    RUN_TEST(test_sleep_wakes_at_prealarm_lead);
    RUN_TEST(test_lead_zero_no_prewake);
    RUN_TEST(test_plan_wall_inside_the_lead_or_done_is_the_alarm);
    RUN_TEST(test_plan_wall_passes_none_and_snooze_through);
    RUN_TEST(test_prewake_due_only_inside_the_lead_with_the_headroom_left);
    RUN_TEST(test_a_one_minute_lead_never_gets_a_prewake_window);
    RUN_TEST(test_prewake_not_due_when_done_or_snoozed);
    RUN_TEST(test_due_at_alarm_minute);
    RUN_TEST(test_not_due_before_alarm);
    RUN_TEST(test_due_inside_grace);
    RUN_TEST(test_not_due_after_grace);
    RUN_TEST(test_not_due_when_no_alarm);
    RUN_TEST(test_not_due_when_handled);
    RUN_TEST(test_snoozed_due_at_ring_at);
    RUN_TEST(test_snoozed_too_late_is_silently_missed);
    RUN_TEST(test_snoozed_too_late_falls_through_to_due_next_alarm);
    RUN_TEST(test_missed_out_is_zero_when_nothing_missed);
    RUN_TEST(test_snoozed_superseded_by_next_instance);
    RUN_TEST(test_snoozed_not_superseded_before_next_instance);
    RUN_TEST(test_snoozed_same_instance_is_not_superseding);
    RUN_TEST(test_snoozed_due_keeps_captured_tone);
    RUN_TEST(test_ramp_is_captured_with_the_tone);
    RUN_TEST(test_snooze_sets_ring_at_now_plus_snooze_min);
    RUN_TEST(test_manual_snooze_does_not_count_timeouts);
    RUN_TEST(test_timeout_auto_snoozes_until_rerings_then_missed);
    RUN_TEST(test_manual_snooze_resets_the_timeout_count);
    RUN_TEST(test_rerings_zero_first_timeout_missed);
    RUN_TEST(test_dismiss_marks_handled_and_idle);
    RUN_TEST(test_dismiss_snoozed);
    RUN_TEST(test_missed_instance_never_refires_in_grace);
    RUN_TEST(test_wake_wall_prefers_snooze);
    RUN_TEST(test_wake_wall_snoozed_takes_earlier_next_alarm);
    RUN_TEST(test_wake_wall_idle_uses_next_alarm);
    RUN_TEST(test_wake_wall_skips_handled_instance);
    RUN_TEST(test_sched_from_is_grace_lookback_but_past_handled);
    RUN_TEST(test_guard_zeroes_wrong_version);
    RUN_TEST(test_guard_keeps_current_version);
    RUN_TEST(test_consumed_override_only_for_its_instance);
    RUN_TEST(test_dismiss_clears_consumed_override);
    return UNITY_END();
}
