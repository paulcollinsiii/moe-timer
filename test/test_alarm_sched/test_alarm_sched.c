#include <stdlib.h>
#include <string.h>
#include <unity.h>

/* Single-TU compilation: alarm_cfg_load() runs over the real nvs_config.c
   and the mock NVS. */
#include "../../main/alarm_sched.c"
#include "../../main/nvs_config.c"
#include "mock_hal_nvs.c"

static int s_holiday_ymd; /* y*10000+m*100+d of the fake holiday, 0 = none */

static day_type_t fake_dt(time_t t) {
    struct tm tm;
    localtime_r(&t, &tm);
    if (s_holiday_ymd == (tm.tm_year + 1900) * 10000 + (tm.tm_mon + 1) * 100 + tm.tm_mday)
        return DAY_HOLIDAY;
    return (tm.tm_wday == 0 || tm.tm_wday == 6) ? DAY_WEEKEND : DAY_WEEKDAY;
}

static time_t mk(int y, int mo, int d, int h, int mi) {
    struct tm tm = {0};
    tm.tm_year = y - 1900;
    tm.tm_mon = mo - 1;
    tm.tm_mday = d;
    tm.tm_hour = h;
    tm.tm_min = mi;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static alarm_cfg_t cfg_weekday_645(void) {
    alarm_cfg_t c;
    memset(&c, 0, sizeof c);
    c.day[DAY_WEEKDAY] = (alarm_day_cfg_t){.on = true, .hhmm = 645, .tone = 2, .art = 1};
    c.day[DAY_WEEKEND] = (alarm_day_cfg_t){.on = false, .hhmm = 800, .tone = 3, .art = 2};
    c.day[DAY_HOLIDAY] = (alarm_day_cfg_t){.on = true, .hhmm = 900, .tone = 4, .art = 3};
    c.day[DAY_SUMMER] = (alarm_day_cfg_t){.on = false, .hhmm = 700, .tone = 5, .art = 4};
    c.snooze_min = 9;
    c.ring_min = 2;
    c.rerings = 3;
    return c;
}

void setUp(void) {
    setenv("TZ", "America/Los_Angeles", 1);
    tzset();
    s_holiday_ymd = 0;
    mock_nvs_reset();
}
void tearDown(void) {}

/* 2026-12-07 is a Monday. */

void test_next_today_when_not_passed(void) {
    alarm_cfg_t c = cfg_weekday_645();
    time_t from = mk(2026, 12, 7, 5, 0);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 7, 6, 45), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_next_rolls_to_tomorrow_after_passing(void) {
    alarm_cfg_t c = cfg_weekday_645();
    time_t from = mk(2026, 12, 7, 6, 46);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 6, 45), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_off_day_skipped(void) {
    alarm_cfg_t c = cfg_weekday_645();
    /* Friday 2026-12-11 07:00: weekend is off, so Monday 12-14 06:45. */
    time_t from = mk(2026, 12, 11, 7, 0);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 14, 6, 45), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_day_type_precedence_uses_dt(void) {
    alarm_cfg_t c = cfg_weekday_645();
    s_holiday_ymd = 20261208; /* a Tuesday */
    alarm_day_cfg_t d;
    time_t from = mk(2026, 12, 8, 0, 0);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 9, 0), alarm_sched_next(&c, from, fake_dt, &d));
    TEST_ASSERT_EQUAL_UINT8(4, d.tone);
    TEST_ASSERT_EQUAL_UINT8(3, d.art);
}

void test_all_off_returns_zero(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKDAY].on = false;
    c.day[DAY_HOLIDAY].on = false;
    TEST_ASSERT_EQUAL_UINT32(0, alarm_sched_next(&c, mk(2026, 12, 7, 5, 0), fake_dt, NULL));
}

void test_override_replaces_its_dates_alarm(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.override_wall = (uint32_t)mk(2026, 12, 8, 5, 0);
    alarm_day_cfg_t d;
    time_t from = mk(2026, 12, 8, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(c.override_wall, alarm_sched_next(&c, from, fake_dt, &d));
    TEST_ASSERT_EQUAL_UINT8(2, d.tone); /* its date's (weekday) tone */
    /* Once the override instant passes, that date's own 06:45 stays
       suppressed and the following day's 06:45 counts. */
    from = (time_t)c.override_wall + 1;
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 9, 6, 45), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_override_later_than_scheduled_replaces_it(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.override_wall = (uint32_t)mk(2026, 12, 8, 8, 0); /* later than 06:45 */
    time_t from = mk(2026, 12, 8, 0, 0);
    TEST_ASSERT_EQUAL_UINT32(c.override_wall, alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_override_adds_on_off_day(void) {
    alarm_cfg_t c = cfg_weekday_645();
    /* Saturday 2026-12-12 is an off day. */
    c.override_wall = (uint32_t)mk(2026, 12, 12, 10, 30);
    alarm_day_cfg_t d;
    time_t from = mk(2026, 12, 11, 7, 0);
    TEST_ASSERT_EQUAL_UINT32(c.override_wall, alarm_sched_next(&c, from, fake_dt, &d));
    TEST_ASSERT_EQUAL_UINT8(3, d.tone); /* weekend config's tone */
}

void test_resolve_override_next_occurrence(void) {
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 6, 30),
                             alarm_sched_resolve_override(630, mk(2026, 12, 7, 21, 0)));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 7, 6, 30),
                             alarm_sched_resolve_override(630, mk(2026, 12, 7, 5, 0)));
    /* strictly after now */
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 6, 30),
                             alarm_sched_resolve_override(630, mk(2026, 12, 7, 6, 30)));
    TEST_ASSERT_EQUAL_UINT32(0, alarm_sched_resolve_override(0, mk(2026, 12, 7, 5, 0)));
}

void test_resolve_override_just_after_midnight(void) {
    /* 0005 at 23:00 resolves to five past midnight tomorrow (0000 itself is
       "none", so it cannot be an override). */
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 0, 5), alarm_sched_resolve_override(5, mk(2026, 12, 7, 23, 0)));
}

void test_dst_spring_forward_0230(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKEND].on = true;
    c.day[DAY_WEEKEND].hhmm = 230;
    /* 2027-03-14 is the Sunday the clocks jump 02:00 -> 03:00 in Los Angeles. */
    time_t from = mk(2027, 3, 14, 0, 0);
    uint32_t w = alarm_sched_next(&c, from, fake_dt, NULL);
    TEST_ASSERT_NOT_EQUAL(0, w);
    time_t t = (time_t)w;
    struct tm tm;
    localtime_r(&t, &tm);
    TEST_ASSERT_EQUAL_INT(14, tm.tm_mday);
    TEST_ASSERT_EQUAL_INT(3, tm.tm_hour);
    TEST_ASSERT_EQUAL_INT(30, tm.tm_min);
}

void test_dst_fall_back_next_day_still_at_wall_time(void) {
    alarm_cfg_t c = cfg_weekday_645();
    /* Monday 2026-11-02 follows the fall-back Sunday 11-01. */
    time_t from = mk(2026, 11, 1, 12, 0);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 11, 2, 6, 45), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_from_equal_to_alarm_counts(void) {
    alarm_cfg_t c = cfg_weekday_645();
    time_t at = mk(2026, 12, 7, 6, 45);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)at, alarm_sched_next(&c, at, fake_dt, NULL));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 6, 45), alarm_sched_next(&c, at + 1, fake_dt, NULL));
}

void test_grace_window_lookback_finds_just_passed_alarm(void) {
    /* The caller asks from = now - ALARM_FIRE_GRACE_SEC. */
    alarm_cfg_t c = cfg_weekday_645();
    time_t now = mk(2026, 12, 7, 6, 49);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 7, 6, 45),
                             alarm_sched_next(&c, now - ALARM_FIRE_GRACE_SEC, fake_dt, NULL));
}

void test_midnight_alarm_in_horizon(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKDAY].hhmm = 0; /* 00:00 is a valid alarm time */
    time_t from = mk(2026, 12, 7, 23, 0);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 0, 0), alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_load_defaults_and_values(void) {
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    for (int i = 0; i < SCHEDULE_DAY_TYPES; i++) {
        TEST_ASSERT_FALSE(c.day[i].on);
        TEST_ASSERT_EQUAL_UINT16(700, c.day[i].hhmm);
        TEST_ASSERT_EQUAL_UINT8(TONE_MARIMBA, c.day[i].tone);
        TEST_ASSERT_EQUAL_UINT8(0, c.day[i].art);
    }
    TEST_ASSERT_EQUAL_UINT16(9, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT16(2, c.ring_min);
    TEST_ASSERT_EQUAL_UINT16(3, c.rerings);
    TEST_ASSERT_EQUAL_UINT32(0, c.override_wall);

    nvs_config_set_alarm_hol_on(1);
    nvs_config_set_alarm_hol_time(1015);
    nvs_config_set_alarm_sum_tone(6);
    nvs_config_set_alarm_we_art(9);
    nvs_config_set_alarm_snooze_min(5);
    nvs_config_set_alarm_next_at(1800000000u);
    alarm_cfg_load(&c);
    TEST_ASSERT_TRUE(c.day[DAY_HOLIDAY].on);
    TEST_ASSERT_EQUAL_UINT16(1015, c.day[DAY_HOLIDAY].hhmm);
    TEST_ASSERT_EQUAL_UINT8(6, c.day[DAY_SUMMER].tone);
    TEST_ASSERT_EQUAL_UINT8(9, c.day[DAY_WEEKEND].art);
    TEST_ASSERT_EQUAL_UINT16(5, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT32(1800000000u, c.override_wall);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_next_today_when_not_passed);
    RUN_TEST(test_next_rolls_to_tomorrow_after_passing);
    RUN_TEST(test_off_day_skipped);
    RUN_TEST(test_day_type_precedence_uses_dt);
    RUN_TEST(test_all_off_returns_zero);
    RUN_TEST(test_override_replaces_its_dates_alarm);
    RUN_TEST(test_override_later_than_scheduled_replaces_it);
    RUN_TEST(test_override_adds_on_off_day);
    RUN_TEST(test_resolve_override_next_occurrence);
    RUN_TEST(test_resolve_override_just_after_midnight);
    RUN_TEST(test_dst_spring_forward_0230);
    RUN_TEST(test_dst_fall_back_next_day_still_at_wall_time);
    RUN_TEST(test_from_equal_to_alarm_counts);
    RUN_TEST(test_grace_window_lookback_finds_just_passed_alarm);
    RUN_TEST(test_midnight_alarm_in_horizon);
    RUN_TEST(test_load_defaults_and_values);
    return UNITY_END();
}
