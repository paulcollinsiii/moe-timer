#include <unity.h>

/* Single-TU compilation of the pure SoC curve + low-battery policy */
// clang-format off
#include "../../main/battery_soc.c"
#include "../../main/battery_policy.c"
// clang-format on

void setUp(void) {}
void tearDown(void) {}

/* Expectations computed from the piecewise-linear curve in battery_soc.c:
   (3300,0) (3500,15) (3650,35) (3800,55) (3950,80) (4150,100) */

void test_full_at_and_above_4150(void) {
    TEST_ASSERT_EQUAL_INT(100, battery_percent_from_mv(4150));
    TEST_ASSERT_EQUAL_INT(100, battery_percent_from_mv(4200));
    /* USB-powered boards read above true full — clamp */
    TEST_ASSERT_EQUAL_INT(100, battery_percent_from_mv(4350));
}

void test_top_segment_interpolation(void) {
    /* 3950..4150 maps 80..100: 4060 -> 80 + 110*20/200 = 91 */
    TEST_ASSERT_EQUAL_INT(91, battery_percent_from_mv(4060));
}

void test_mid_segments_interpolation(void) {
    /* 3800..3950 maps 55..80: 3820 -> 55 + 20*25/150 = 58 */
    TEST_ASSERT_EQUAL_INT(58, battery_percent_from_mv(3820));
    /* 3500..3650 maps 15..35: 3600 -> 15 + 100*20/150 = 28 */
    TEST_ASSERT_EQUAL_INT(28, battery_percent_from_mv(3600));
}

void test_bottom_segment_interpolation(void) {
    /* 3300..3500 maps 0..15: 3400 -> 100*15/200 = 7 */
    TEST_ASSERT_EQUAL_INT(7, battery_percent_from_mv(3400));
}

void test_empty_and_garbage_clamp_to_zero(void) {
    TEST_ASSERT_EQUAL_INT(0, battery_percent_from_mv(3300));
    TEST_ASSERT_EQUAL_INT(0, battery_percent_from_mv(3000));
    TEST_ASSERT_EQUAL_INT(0, battery_percent_from_mv(0));
    TEST_ASSERT_EQUAL_INT(0, battery_percent_from_mv(-100));
}

/* ---- low-battery policy: 15% warn badge, 10% charge lock ---- */

void test_policy_ok_above_warn_threshold(void) {
    TEST_ASSERT_EQUAL(BATT_OK, battery_policy_evaluate(100, false));
    TEST_ASSERT_EQUAL(BATT_OK, battery_policy_evaluate(16, false));
}

void test_policy_warn_at_15_down_to_11(void) {
    TEST_ASSERT_EQUAL(BATT_WARN, battery_policy_evaluate(15, false));
    TEST_ASSERT_EQUAL(BATT_WARN, battery_policy_evaluate(11, false));
}

void test_policy_lock_at_10_and_below(void) {
    TEST_ASSERT_EQUAL(BATT_LOCK, battery_policy_evaluate(10, false));
    TEST_ASSERT_EQUAL(BATT_LOCK, battery_policy_evaluate(0, false));
}

void test_policy_lock_hysteresis_releases_above_warn(void) {
    /* Once locked, readings bouncing around 10% must not flap the screen:
       stay locked through the whole warn band, release only above 15%. */
    TEST_ASSERT_EQUAL(BATT_LOCK, battery_policy_evaluate(11, true));
    TEST_ASSERT_EQUAL(BATT_LOCK, battery_policy_evaluate(15, true));
    TEST_ASSERT_EQUAL(BATT_OK, battery_policy_evaluate(16, true));
}

/* ---- on-power inference (BENCH PENDING: the 4150 / 30 mV constants) ---- */

/* Feed a run of boot-time readings through one state; returns the verdict after
   the last. */
static bool feed(batt_power_t *p, const uint16_t *mv, int n) {
    bool on = false;
    for (int i = 0; i < n; i++)
        on = battery_policy_on_power(p, mv[i]);
    return on;
}

void test_on_power_top_of_charge(void) {
    batt_power_t p = {0};
    /* One reading at the top of charge is only a candidate... */
    TEST_ASSERT_FALSE(battery_policy_on_power(&p, 4160));
    /* ...the second agreeing one latches it. */
    TEST_ASSERT_TRUE(battery_policy_on_power(&p, 4155));
    /* Just under the top, with nothing rising, is not it. */
    batt_power_t q = {0};
    const uint16_t flat[] = {4140, 4140, 4140, 4140};
    TEST_ASSERT_FALSE(feed(&q, flat, 4));
}

void test_on_power_rising(void) {
    batt_power_t p = {0};
    /* A plug-in is a step then a plateau: two evaluations see the step (it is
       measured across two wakes), so the verdict latches although the plateau
       itself is flat. */
    const uint16_t plug[] = {3900, 3900, 3980, 3985, 3990, 3990};
    TEST_ASSERT_TRUE(feed(&p, plug, 6));
    /* A slow drift under the noise floor never does. */
    batt_power_t q = {0};
    const uint16_t drift[] = {3900, 3910, 3920, 3930, 3925, 3935, 3920};
    TEST_ASSERT_FALSE(feed(&q, drift, 7));
}

void test_on_power_needs_two_agreeing(void) {
    /* Review Focus 4: one flap near 4.15 V changes nothing, in either direction. */
    batt_power_t p = {0};
    const uint16_t spike[] = {3900, 3900, 4160, 3900};
    TEST_ASSERT_FALSE(feed(&p, spike, 4));
    TEST_ASSERT_FALSE(p.on);
    /* A reading that alternates across the line never latches. */
    batt_power_t q = {0};
    const uint16_t flap[] = {4160, 4100, 4160, 4100, 4160, 4100};
    TEST_ASSERT_FALSE(feed(&q, flap, 6));
    /* Latched on, one fall is not enough to drop it... */
    batt_power_t r = {0};
    const uint16_t up[] = {3900, 3900, 3980, 3985};
    TEST_ASSERT_TRUE(feed(&r, up, 4));
    TEST_ASSERT_TRUE(battery_policy_on_power(&r, 3940));
    /* ...two are: the unplug reads as a fall twice running. */
    TEST_ASSERT_FALSE(battery_policy_on_power(&r, 3900));
    /* An unreadable ADC (0) is not a sample and moves nothing. */
    batt_power_t s = {0};
    const uint16_t on[] = {4160, 4160};
    TEST_ASSERT_TRUE(feed(&s, on, 2));
    TEST_ASSERT_TRUE(battery_policy_on_power(&s, 0));
}

void test_on_power_unplug_from_full_slow_discharge_unlatches(void) {
    batt_power_t p = {0};
    const uint16_t full[] = {4160, 4160, 4160};
    TEST_ASSERT_TRUE(feed(&p, full, 3));
    /* Unplugged: a full cell sags ~1 mV per 4 wakes, never 30 mV in two wakes. */
    int mv = 4149;
    bool on = true;
    int wakes = 0;
    for (; wakes < 12 && on; wakes++) {
        on = battery_policy_on_power(&p, mv);
        if (wakes % 4 == 3)
            mv--;
    }
    TEST_ASSERT_FALSE(on);
    TEST_ASSERT_TRUE(wakes <= 6);
}

void test_on_power_plateau_noise_at_top_does_not_flap(void) {
    batt_power_t p = {0};
    const uint16_t noise[] = {4155, 4160, 4151, 4165, 4152, 4158, 4150, 4162, 4153, 4150};
    for (int i = 0; i < 10; i++) {
        bool on = battery_policy_on_power(&p, noise[i]);
        if (i >= 1)
            TEST_ASSERT_TRUE(on);
    }
}

void test_on_power_charging_below_top_stays_on(void) {
    batt_power_t p = {0};
    /* 3.9 V rising 15 mV a wake = 30 mV per two wakes. */
    int mv = 3900;
    for (int i = 0; i < 12; i++, mv += 15)
        (void)battery_policy_on_power(&p, mv);
    TEST_ASSERT_TRUE(p.on);
}

/* After a reset the inference starts empty; it has latched a verdict only once
   a rise or fall could have been seen on two consecutive evaluations. */
void test_power_ready_after_four_good_samples(void) {
    batt_power_t p = {0};
    TEST_ASSERT_FALSE(battery_policy_power_ready(&p));
    for (int i = 1; i <= 6; i++) {
        (void)battery_policy_on_power(&p, 3800);
        (void)battery_policy_on_power(&p, 0); /* a failed read is not a sample */
        TEST_ASSERT_EQUAL(i >= BATT_POWER_READY_SAMPLES, battery_policy_power_ready(&p));
    }
    TEST_ASSERT_EQUAL_INT(4, BATT_POWER_READY_SAMPLES);
}

/* ---- the suggested nag threshold ---- */

void test_suggest_uses_worst_drop(void) {
    const uint8_t drops[] = {6, 14, 9};
    /* Charge Me! level (10) + worst drop (14) + margin (5). */
    TEST_ASSERT_EQUAL_UINT8(BATT_LOCK_PCT + 14 + 5, battery_policy_suggest_nag_pct(drops, 3));
    /* Clamped to 100. */
    const uint8_t huge[] = {97};
    TEST_ASSERT_EQUAL_UINT8(100, battery_policy_suggest_nag_pct(huge, 1));
}

void test_suggest_default_without_history(void) {
    TEST_ASSERT_EQUAL_UINT8(25, battery_policy_suggest_nag_pct(NULL, 0));
    const uint8_t drops[] = {9};
    TEST_ASSERT_EQUAL_UINT8(25, battery_policy_suggest_nag_pct(drops, 0));
}

void test_drain_history_keeps_the_last_seven_nights(void) {
    batt_drain_t h = {0};
    for (uint8_t i = 1; i <= 9; i++)
        battery_policy_drain_push(&h, i);
    TEST_ASSERT_EQUAL_UINT8(BATT_DRAIN_NIGHTS, h.n);
    TEST_ASSERT_EQUAL_UINT8(3, h.drop[0]); /* nights 1 and 2 fell off */
    TEST_ASSERT_EQUAL_UINT8(9, h.drop[h.n - 1]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_on_power_top_of_charge);
    RUN_TEST(test_on_power_rising);
    RUN_TEST(test_on_power_needs_two_agreeing);
    RUN_TEST(test_on_power_unplug_from_full_slow_discharge_unlatches);
    RUN_TEST(test_on_power_plateau_noise_at_top_does_not_flap);
    RUN_TEST(test_on_power_charging_below_top_stays_on);
    RUN_TEST(test_power_ready_after_four_good_samples);
    RUN_TEST(test_suggest_uses_worst_drop);
    RUN_TEST(test_suggest_default_without_history);
    RUN_TEST(test_drain_history_keeps_the_last_seven_nights);
    RUN_TEST(test_full_at_and_above_4150);
    RUN_TEST(test_top_segment_interpolation);
    RUN_TEST(test_mid_segments_interpolation);
    RUN_TEST(test_bottom_segment_interpolation);
    RUN_TEST(test_empty_and_garbage_clamp_to_zero);
    RUN_TEST(test_policy_ok_above_warn_threshold);
    RUN_TEST(test_policy_warn_at_15_down_to_11);
    RUN_TEST(test_policy_lock_at_10_and_below);
    RUN_TEST(test_policy_lock_hysteresis_releases_above_warn);
    return UNITY_END();
}
