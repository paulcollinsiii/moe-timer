#include <unity.h>

#include "../../main/alarm_ramp.c"

void setUp(void) {}
void tearDown(void) {}

void test_ramp_linear_midpoint(void) {
    /* 10 -> 150 over 60 s: halfway is 80. */
    TEST_ASSERT_EQUAL_INT(10, alarm_ramp_volume(10, 150, 60, 0));
    TEST_ASSERT_EQUAL_INT(80, alarm_ramp_volume(10, 150, 60, 30000));
    TEST_ASSERT_EQUAL_INT(150, alarm_ramp_volume(10, 150, 60, 60000));
}

void test_ramp_holds_max_after_the_ramp(void) {
    TEST_ASSERT_EQUAL_INT(150, alarm_ramp_volume(10, 150, 60, 61000));
    TEST_ASSERT_EQUAL_INT(150, alarm_ramp_volume(10, 150, 60, 0xFFFFFFFFu));
}

void test_ramp_zero_is_max(void) {
    TEST_ASSERT_EQUAL_INT(150, alarm_ramp_volume(10, 150, 0, 0));
    TEST_ASSERT_EQUAL_INT(150, alarm_ramp_volume(10, 150, 0, 5000));
}

void test_ramp_start_above_max_clamps(void) {
    /* start 180 > max 100: never above max, at any point. */
    TEST_ASSERT_EQUAL_INT(100, alarm_ramp_volume(180, 100, 60, 0));
    TEST_ASSERT_EQUAL_INT(100, alarm_ramp_volume(180, 100, 60, 30000));
    TEST_ASSERT_EQUAL_INT(100, alarm_ramp_volume(180, 100, 60, 90000));
}

void test_ramp_longer_than_cap_never_reaches_max(void) {
    /* A 600 s ramp under a 2 min ring cap: 10 + 140 * 120/600 = 38. */
    TEST_ASSERT_EQUAL_INT(38, alarm_ramp_volume(10, 150, 600, 120000));
    TEST_ASSERT_TRUE(alarm_ramp_volume(10, 150, 600, 120000) < 150);
}

void test_ramp_clamps_to_200(void) {
    TEST_ASSERT_EQUAL_INT(TONES_VOLUME_MAX, alarm_ramp_volume(250, 300, 60, 0));
    TEST_ASSERT_EQUAL_INT(TONES_VOLUME_MAX, alarm_ramp_volume(0, 300, 0, 0));
    TEST_ASSERT_EQUAL_INT(TONES_VOLUME_MAX, alarm_ramp_volume(0, 400, 10, 20000));
}

/* ---- the LED level -------------------------------------------------------
   Percent of full LED brightness: the ramp's fraction of `peak` while the
   volume ramps, then a 4 s breath between 30 % and 100 % of `peak`. */

#define PERIOD 4000u

/* Bench: with 20 -> 150 and a 100 % setting the ring is breathing from the
   first moment, visibly: over the first period the level swings by at least
   15 points (it was a flat 13 % ramp, then breathing only once the ramp ended). */
void test_led_breathes_visibly_from_the_first_moment(void) {
    uint8_t lo = 255, hi = 0;
    for (uint32_t t = 0; t < PERIOD; t += 100) {
        const uint8_t l = alarm_led_level(20, 150, 60, t, 100, PERIOD);
        lo = l < lo ? l : lo;
        hi = l > hi ? l : hi;
    }
    TEST_ASSERT_TRUE_MESSAGE(hi - lo >= 15, "no visible breath in the first period");
    /* and at the 40 % default it is still a clear swing, not 1 point */
    lo = 255;
    hi = 0;
    for (uint32_t t = 0; t < PERIOD; t += 100) {
        const uint8_t l = alarm_led_level(20, 150, 60, t, 40, PERIOD);
        lo = l < lo ? l : lo;
        hi = l > hi ? l : hi;
    }
    TEST_ASSERT_TRUE_MESSAGE(hi - lo >= 6, "no visible breath in the first period at 40 %");
}

/* The envelope still follows the volume ramp: the breath's top (a whole period
   in) never falls, starts at a visible floor (25 % of the setting) and the
   setting is reached, in full, as the ramp ends. */
void test_led_envelope_follows_the_ramp_and_reaches_the_setting(void) {
    TEST_ASSERT_EQUAL_UINT8(25, alarm_led_level(20, 150, 60, 0, 100, PERIOD));
    uint8_t prev = 0;
    for (uint32_t t = 0; t <= 60000; t += PERIOD) {
        const uint8_t top = alarm_led_level(20, 150, 60, t, 100, PERIOD);
        TEST_ASSERT_TRUE(top >= prev);
        prev = top;
    }
    TEST_ASSERT_EQUAL_UINT8(100, alarm_led_level(20, 150, 60, 60000, 100, PERIOD));
    /* never above the setting, ramping or breathing */
    for (uint32_t t = 0; t < 120000; t += 100)
        TEST_ASSERT_TRUE(alarm_led_level(20, 150, 60, t, 40, PERIOD) <= 40);
}

void test_led_breathes_after_ramp(void) {
    /* The breath starts at the peak (no jump from the ramp), falls to 30 % of
       it half a period later, and is back at the peak after a whole one. */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(10, 150, 60, 60000, 40, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(12, alarm_led_level(10, 150, 60, 62000, 40, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(10, 150, 60, 64000, 40, PERIOD));
    for (uint32_t t = 60000; t < 80000; t += 100) {
        const uint8_t l = alarm_led_level(10, 150, 60, t, 40, PERIOD);
        TEST_ASSERT_TRUE(l >= 12 && l <= 40);
    }
}

void test_led_zero_ramp_breathes_from_start(void) {
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(10, 150, 0, 0, 40, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(12, alarm_led_level(10, 150, 0, 2000, 40, PERIOD));
}

void test_led_ramp_fraction_defined_when_volumes_degenerate(void) {
    /* vs == vm: the fraction is 1, so the full setting breathes from the first moment. */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(100, 100, 60, 0, 40, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(12, alarm_led_level(100, 100, 60, 30000, 40, PERIOD)); /* the trough: 30 % */
    /* a mute alarm (max 0) still shows its lights: no divide by zero */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(0, 0, 60, 0, 40, PERIOD));
    /* start above max clamps with the volume, as the ramp does */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(180, 100, 60, 0, 40, PERIOD));
}

void test_led_peak_and_period_edges(void) {
    TEST_ASSERT_EQUAL_UINT8(0, alarm_led_level(10, 150, 60, 30000, 0, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(100, alarm_led_level(10, 150, 0, 0, 250, PERIOD)); /* peak clamps to 100 */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(10, 150, 0, 1234, 40, 0));     /* no period: steady */
}

/* Mutation round: exact levels at the trough, the rounding, the envelope
   floor with and without a breath, and the peak and max clamps. */
void test_led_trough_is_thirty_percent_of_the_top(void) {
    TEST_ASSERT_EQUAL_UINT8(30, alarm_led_level(100, 100, 0, 2000, 100, PERIOD));
}

void test_led_envelope_floor_is_a_quarter_of_the_setting(void) {
    /* start 20 of max 100 is 20 %: raised to the 25 % floor, 50 -> 12.5 -> 13,
       with and without a breath (the period-start is the top of the breath) */
    TEST_ASSERT_EQUAL_UINT8(13, alarm_led_level(20, 100, 60, 0, 50, 0));
    TEST_ASSERT_EQUAL_UINT8(13, alarm_led_level(20, 100, 60, 0, 50, PERIOD));
}

void test_led_max_clamps_to_the_tone_ceiling(void) {
    /* max 400 clamps to 200: the volume is at its max, the envelope full */
    TEST_ASSERT_EQUAL_UINT8(80, alarm_led_level(400, 400, 0, 0, 80, 0));
}

void test_led_breath_rounds_to_nearest(void) {
    /* trough of a 45 % peak: 13.5 rounds up to 14 */
    TEST_ASSERT_EQUAL_UINT8(14, alarm_led_level(100, 100, 60, 2000, 45, PERIOD));
}

void test_led_peak_above_one_hundred_is_one_hundred(void) {
    TEST_ASSERT_EQUAL_UINT8(100, alarm_led_level(100, 100, 0, 0, 101, 0));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_led_trough_is_thirty_percent_of_the_top);
    RUN_TEST(test_led_envelope_floor_is_a_quarter_of_the_setting);
    RUN_TEST(test_led_max_clamps_to_the_tone_ceiling);
    RUN_TEST(test_led_breath_rounds_to_nearest);
    RUN_TEST(test_led_peak_above_one_hundred_is_one_hundred);
    RUN_TEST(test_led_breathes_visibly_from_the_first_moment);
    RUN_TEST(test_led_envelope_follows_the_ramp_and_reaches_the_setting);
    RUN_TEST(test_led_breathes_after_ramp);
    RUN_TEST(test_led_zero_ramp_breathes_from_start);
    RUN_TEST(test_led_ramp_fraction_defined_when_volumes_degenerate);
    RUN_TEST(test_led_peak_and_period_edges);
    RUN_TEST(test_ramp_linear_midpoint);
    RUN_TEST(test_ramp_holds_max_after_the_ramp);
    RUN_TEST(test_ramp_zero_is_max);
    RUN_TEST(test_ramp_start_above_max_clamps);
    RUN_TEST(test_ramp_longer_than_cap_never_reaches_max);
    RUN_TEST(test_ramp_clamps_to_200);
    return UNITY_END();
}
