#include <string.h>
#include <unity.h>

/* Single-TU: the night's bookkeeping over the real SoC curve, the real
   policy and the real nvs_config.c on the mock NVS. */
// clang-format off
#include "../../main/batt_night.c"
#include "../../main/battery_policy.c"
#include "../../main/battery_soc.c"
#include "../../main/nvs_config.c"
#include "mock_hal_nvs.c"
#include "mock_hal_time.c"
// clang-format on

/* mV -> percent on the curve: 3950 -> 80, 3800 -> 55, 3650 -> 35, 4200 -> 100. */

void setUp(void) {
    mock_nvs_reset();
    memset(&s_power, 0, sizeof s_power);
    s_bed_soc = 0;
    s_bed_set = false;
    s_bed_at = 0;
    mock_time_reset();
}
void tearDown(void) {}

static void night(int bed_mv, int alarm_mv) {
    batt_night_sample(bed_mv);
    batt_night_bed();
    batt_night_sample(alarm_mv);
    batt_night_alarm();
}

void test_night_records_the_drop_at_the_alarm(void) {
    night(3950, 3800); /* 80% -> 55% */
    batt_drain_t h;
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(1, h.n);
    TEST_ASSERT_EQUAL_UINT8(25, h.drop[0]);
}

void test_night_history_accumulates_across_nights(void) {
    night(3950, 3800);
    night(3800, 3650); /* 55 -> 35 */
    batt_drain_t h;
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(2, h.n);
    TEST_ASSERT_EQUAL_UINT8(25, h.drop[0]);
    TEST_ASSERT_EQUAL_UINT8(20, h.drop[1]);
}

void test_night_is_closed_once(void) {
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    batt_night_alarm();
    batt_night_alarm(); /* a snooze ring, a second alarm the same morning */
    batt_drain_t h;
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(1, h.n);
}

void test_night_on_power_hides_the_drain(void) {
    batt_night_sample(3950);
    batt_night_bed();
    /* Plugged in overnight: the cell is full at the alarm. Two readings at the
       top latch "on power", and a rise is no drain anyway. */
    batt_night_sample(4200);
    batt_night_sample(4200);
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
    /* ...and the night is closed, so a later ring does not pair with it. */
    batt_night_sample(3800);
    batt_night_alarm();
    TEST_ASSERT_FALSE(batt_night_history(&h));
}

void test_night_on_power_hides_a_drop_too(void) {
    /* Charging at the bench level but the cell still lower than at bed time
       (it was on a weak charger): on power, so no drop is recorded. */
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3700);
    batt_night_sample(3700);
    batt_night_sample(3780); /* rising 80 mV over two wakes: +1 */
    batt_night_sample(3850); /* +1 again: latched on power */
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
}

void test_night_failed_reads_are_not_samples(void) {
    batt_night_bed(); /* never read: no night */
    batt_night_sample(0);
    batt_night_sample(-5);
    batt_night_bed();
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
    /* A failed read at the alarm uses the last good one. */
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    batt_night_sample(0);
    batt_night_alarm();
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(25, h.drop[0]);
}

void test_night_unreadable_history_is_replaced_not_extended(void) {
    const uint8_t junk[] = {200, 1, 2, 3};
    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, junk, sizeof junk);
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(0, h.n);
    night(3950, 3800);
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(1, h.n);
}

/* What the bed-time nag asks: the latest state of charge (100 = unknown, so an
   unread cell is never nagged about) and the on-power verdict. */
void test_soc_is_the_latest_reading_and_unknown_is_full(void) {
    TEST_ASSERT_EQUAL_UINT8(100, batt_night_soc());
    batt_night_sample(3950);
    TEST_ASSERT_EQUAL_UINT8(80, batt_night_soc());
    batt_night_sample(3800);
    TEST_ASSERT_EQUAL_UINT8(55, batt_night_soc());
}

void test_on_power_is_the_latched_verdict(void) {
    TEST_ASSERT_FALSE(batt_night_on_power());
    batt_night_sample(4200);
    TEST_ASSERT_FALSE(batt_night_on_power()); /* one reading is only a candidate */
    batt_night_sample(4200);
    TEST_ASSERT_TRUE(batt_night_on_power());
}

/* A charge in the middle of the night voids it, even when the verdict has
   unlatched again by the morning: the drain it would record is hidden. */
void test_night_with_a_mid_night_charge_records_nothing(void) {
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(4200);
    batt_night_sample(4200); /* on power */
    TEST_ASSERT_TRUE(batt_night_on_power());
    const int fall[] = {3700, 3700, 3650, 3640}; /* unplugged, drained */
    for (int i = 0; i < 4; i++)
        batt_night_sample(fall[i]);
    TEST_ASSERT_FALSE(batt_night_on_power());
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
}

/* A night that stayed open past its morning (the alarm was off, the day went
   by) is dropped rather than recorded as one enormous night. */
void test_night_longer_than_sixteen_hours_is_dropped(void) {
    const time_t bed = 1800000000;
    mock_time_set(bed);
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    mock_time_set(bed + 17 * 3600);
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
    /* 10 hours is a night */
    mock_time_set(bed);
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    mock_time_set(bed + 10 * 3600);
    batt_night_alarm();
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(25, h.drop[0]);
}

void test_night_with_a_clock_step_back_is_dropped(void) {
    const time_t bed = 1800000000;
    mock_time_set(bed);
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    mock_time_set(bed - 3600);
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
}

/* The history blob is checked before it is trusted: a wrong size, an empty
   count and a count past the cap each read as "no history", with a zeroed out. */
void test_history_rejects_bad_blobs(void) {
    batt_drain_t good = {.n = 2, .drop = {7, 8}};
    batt_drain_t h;
    /* sanity: the good one reads back */
    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, &good, sizeof good);
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(2, h.n);

    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, &good, sizeof good - 1);
    memset(&h, 0xAA, sizeof h);
    TEST_ASSERT_FALSE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(0, h.n);
    TEST_ASSERT_EQUAL_UINT8(0, h.drop[0]);

    batt_drain_t empty = {.n = 0, .drop = {7, 8}};
    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, &empty, sizeof empty);
    memset(&h, 0xAA, sizeof h);
    TEST_ASSERT_FALSE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(0, h.n);
    TEST_ASSERT_EQUAL_UINT8(0, h.drop[0]);

    batt_drain_t over = {.n = BATT_DRAIN_NIGHTS + 1, .drop = {7, 8}};
    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, &over, sizeof over);
    memset(&h, 0xAA, sizeof h);
    TEST_ASSERT_FALSE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(0, h.n);
    TEST_ASSERT_EQUAL_UINT8(0, h.drop[0]);

    /* a full week is the largest valid count */
    batt_drain_t full = {.n = BATT_DRAIN_NIGHTS, .drop = {1, 2, 3, 4, 5, 6, 7}};
    hal_nvs_write_blob(NVS_KEY_ALARM_DRAIN, &full, sizeof full);
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(BATT_DRAIN_NIGHTS, h.n);
}

/* The 16 h cap is inclusive: a night of exactly 16 hours is still a night. */
void test_night_of_exactly_sixteen_hours_is_recorded(void) {
    const time_t bed = 1800000000;
    mock_time_set(bed);
    batt_night_sample(3950);
    batt_night_bed();
    batt_night_sample(3800);
    mock_time_set(bed + 16 * 3600);
    batt_night_alarm();
    batt_drain_t h;
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(25, h.drop[0]);
}

/* A night that lost nothing is a real night with a drop of 0 (not "no data"). */
void test_a_night_with_no_drop_records_zero(void) {
    night(3950, 3950);
    batt_drain_t h;
    TEST_ASSERT_TRUE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_UINT8(1, h.n);
    TEST_ASSERT_EQUAL_UINT8(0, h.drop[0]);
}

/* A rise in charge that never latched on-power (one sample, no trend) is no
   drain: nothing is recorded. */
void test_a_rise_in_charge_is_not_a_drain(void) {
    night(3800, 3950); /* 55% -> 80% */
    TEST_ASSERT_FALSE(batt_night_on_power());
    batt_drain_t h;
    TEST_ASSERT_FALSE(batt_night_history(&h));
    TEST_ASSERT_EQUAL_INT(0, mock_nvs_write_count(NVS_KEY_ALARM_DRAIN));
}

void test_power_ready_follows_the_samples(void) {
    TEST_ASSERT_FALSE(batt_night_power_ready());
    for (int i = 0; i < 3; i++)
        batt_night_sample(3800);
    TEST_ASSERT_FALSE(batt_night_power_ready());
    batt_night_sample(3800);
    TEST_ASSERT_TRUE(batt_night_power_ready());
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_night_with_a_mid_night_charge_records_nothing);
    RUN_TEST(test_night_longer_than_sixteen_hours_is_dropped);
    RUN_TEST(test_night_with_a_clock_step_back_is_dropped);
    RUN_TEST(test_power_ready_follows_the_samples);
    RUN_TEST(test_soc_is_the_latest_reading_and_unknown_is_full);
    RUN_TEST(test_on_power_is_the_latched_verdict);
    RUN_TEST(test_night_records_the_drop_at_the_alarm);
    RUN_TEST(test_night_history_accumulates_across_nights);
    RUN_TEST(test_night_is_closed_once);
    RUN_TEST(test_night_on_power_hides_the_drain);
    RUN_TEST(test_night_on_power_hides_a_drop_too);
    RUN_TEST(test_night_failed_reads_are_not_samples);
    RUN_TEST(test_night_unreadable_history_is_replaced_not_extended);
    RUN_TEST(test_history_rejects_bad_blobs);
    RUN_TEST(test_night_of_exactly_sixteen_hours_is_recorded);
    RUN_TEST(test_a_night_with_no_drop_records_zero);
    RUN_TEST(test_a_rise_in_charge_is_not_a_drain);
    return UNITY_END();
}
