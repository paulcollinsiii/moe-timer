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

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_ramp_linear_midpoint);
    RUN_TEST(test_ramp_holds_max_after_the_ramp);
    RUN_TEST(test_ramp_zero_is_max);
    RUN_TEST(test_ramp_start_above_max_clamps);
    RUN_TEST(test_ramp_longer_than_cap_never_reaches_max);
    RUN_TEST(test_ramp_clamps_to_200);
    return UNITY_END();
}
