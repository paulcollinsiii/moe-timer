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

void test_led_tracks_ramp_fraction(void) {
    /* 10 -> 150 over 60 s, peak 40: the level is peak * volume / max. */
    TEST_ASSERT_EQUAL_UINT8(3, alarm_led_level(10, 150, 60, 0, 40, PERIOD));      /* 40 * 10/150 = 2.7 */
    TEST_ASSERT_EQUAL_UINT8(21, alarm_led_level(10, 150, 60, 30000, 40, PERIOD)); /* 40 * 80/150 = 21.3 */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(10, 150, 60, 59999, 40, PERIOD)); /* 39.99: rounds to the peak */
    /* never above the peak while ramping */
    for (uint32_t t = 0; t < 60000; t += 500)
        TEST_ASSERT_TRUE(alarm_led_level(10, 150, 60, t, 40, PERIOD) <= 40);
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
    /* vs == vm: the fraction is 1, so the peak from the first moment. */
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(100, 100, 60, 0, 40, PERIOD));
    TEST_ASSERT_EQUAL_UINT8(40, alarm_led_level(100, 100, 60, 30000, 40, PERIOD));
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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_led_tracks_ramp_fraction);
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
