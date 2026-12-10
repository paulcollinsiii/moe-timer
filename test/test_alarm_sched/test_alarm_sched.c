#include <stdlib.h>
#include <string.h>
#include <unity.h>

/* Single-TU compilation: alarm_cfg_load() runs over the real nvs_config.c
   and the mock NVS. */
#include "../../main/alarm_sched.c"
#include "../../main/nvs_config.c"
#include "mock_hal_nvs.c"
#include "mock_hal_time.c"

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
    c.day[DAY_WEEKDAY] = (alarm_day_cfg_t){.on = true, .hhmm = 645, .tone = 2};
    c.day[DAY_WEEKEND] = (alarm_day_cfg_t){.on = false, .hhmm = 800, .tone = 3};
    c.day[DAY_HOLIDAY] = (alarm_day_cfg_t){.on = true, .hhmm = 900, .tone = 4};
    c.day[DAY_SUMMER] = (alarm_day_cfg_t){.on = false, .hhmm = 700, .tone = 5};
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

/* The one writer of the override pair, shared by the HA set path and the bulk
   document: HHMM and the epoch it resolved to go together. */
void test_set_override_stores_hhmm_and_resolved_epoch(void) {
    mock_time_set(mk(2026, 12, 7, 21, 0));
    TEST_ASSERT_EQUAL(ESP_OK, alarm_sched_set_override_now(630));
    uint16_t hhmm = 0;
    uint32_t at = 0;
    nvs_config_get_alarm_next(&hhmm);
    nvs_config_get_alarm_next_at(&at);
    TEST_ASSERT_EQUAL_UINT16(630, hhmm);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 8, 6, 30), at);
    mock_time_reset();
}

void test_set_override_zero_clears_both(void) {
    mock_time_set(mk(2026, 12, 7, 21, 0));
    TEST_ASSERT_EQUAL(ESP_OK, alarm_sched_set_override_now(630));
    TEST_ASSERT_EQUAL(ESP_OK, alarm_sched_set_override_now(0));
    uint16_t hhmm = 99;
    uint32_t at = 99;
    nvs_config_get_alarm_next(&hhmm);
    nvs_config_get_alarm_next_at(&at);
    TEST_ASSERT_EQUAL_UINT16(0, hhmm);
    TEST_ASSERT_EQUAL_UINT32(0, at);
    mock_time_reset();
}

void test_set_override_reports_a_failed_write(void) {
    mock_time_set(mk(2026, 12, 7, 21, 0));
    mock_nvs_fail_writes(1);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, alarm_sched_set_override_now(630));
    mock_time_reset();
}

/* An implausible clock (never set) cannot resolve "06:30" to an epoch, so the
   override is refused and nothing is written; clearing it still works. */
void test_set_override_refused_on_an_implausible_clock(void) {
    mock_time_set(1000);
    TEST_ASSERT_NOT_EQUAL(ESP_OK, alarm_sched_set_override_now(630));
    uint16_t hhmm = 99;
    uint32_t at = 99;
    nvs_config_get_alarm_next(&hhmm);
    nvs_config_get_alarm_next_at(&at);
    TEST_ASSERT_EQUAL_UINT16(0, hhmm);
    TEST_ASSERT_EQUAL_UINT32(0, at);
    TEST_ASSERT_EQUAL(ESP_OK, alarm_sched_set_override_now(0));
    mock_time_reset();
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

void test_summer_time_weekday_0645(void) {
    /* PDT: a wall_on() that forced tm_isdst = 0 would land an hour off. */
    alarm_cfg_t c = cfg_weekday_645();
    time_t from = mk(2026, 7, 6, 5, 0); /* a Monday in July */
    time_t want = mk(2026, 7, 6, 6, 45);
    struct tm tm;
    localtime_r(&want, &tm);
    TEST_ASSERT_EQUAL_INT(1, tm.tm_isdst);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)want, alarm_sched_next(&c, from, fake_dt, NULL));
}

void test_override_exactly_at_from_counts(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.override_wall = (uint32_t)mk(2026, 12, 8, 5, 0);
    TEST_ASSERT_EQUAL_UINT32(c.override_wall, alarm_sched_next(&c, (time_t)c.override_wall, fake_dt, NULL));
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 9, 6, 45),
                             alarm_sched_next(&c, (time_t)c.override_wall + 1, fake_dt, NULL));
}

void test_dst_fall_back_ambiguous_0130_resolves_once(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKEND].on = true;
    c.day[DAY_WEEKEND].hhmm = 130;
    /* 2026-11-01 (Sunday): 01:30 happens twice in Los Angeles. One instance,
       the PST one (09:30 UTC); the PDT one (08:30 UTC) is never returned. */
    time_t from = mk(2026, 11, 1, 0, 0);
    uint32_t w = alarm_sched_next(&c, from, fake_dt, NULL);
    TEST_ASSERT_EQUAL_UINT32(1793525400u, w);
    /* ...and once that instance is past, the next alarm is a later date */
    uint32_t after = alarm_sched_next(&c, (time_t)w + 1, fake_dt, NULL);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 11, 2, 6, 45), after);
}

void test_midnight_dst_zone_noon_probe(void) {
    /* America/Santiago springs forward AT midnight (00:00 -> 01:00), so
       local 00:00 does not exist that day; the noon probe still names the
       right date. 2026-09-06 is a Sunday. */
    setenv("TZ", "America/Santiago", 1);
    tzset();
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKEND].on = true;
    c.day[DAY_WEEKEND].hhmm = 30; /* 00:30, nonexistent on the jump day */
    time_t from = mk(2026, 9, 5, 12, 0);
    uint32_t w = alarm_sched_next(&c, from, fake_dt, NULL);
    TEST_ASSERT_NOT_EQUAL(0, w);
    time_t t = (time_t)w;
    struct tm tm;
    localtime_r(&t, &tm);
    TEST_ASSERT_EQUAL_INT(6, tm.tm_mday); /* never the 5th or 7th */
    TEST_ASSERT_EQUAL_INT(1, tm.tm_hour);
}

void test_load_clamps_corrupt_values(void) {
    /* raw writes: cppcheck mistakes a 0 argument to the macro-built setters for a null getter pointer */
    hal_nvs_write_u16(NVS_KEY_ALARM_SNOOZE, 0);
    hal_nvs_write_u16(NVS_KEY_ALARM_RING, 0);
    nvs_config_set_alarm_rerings(500);
    nvs_config_set_alarm_wd_time(2575);
    nvs_config_set_alarm_we_tone(TONE_COUNT + 3);
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_SNOOZE_LO, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_RING_LO, c.ring_min);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_RERINGS_HI, c.rerings);
    TEST_ASSERT_EQUAL_UINT16(NVS_DEFAULT_ALARM_TIME, c.day[DAY_WEEKDAY].hhmm);
    TEST_ASSERT_EQUAL_UINT8(NVS_DEFAULT_ALARM_TONE, c.day[DAY_WEEKEND].tone);

    nvs_config_set_alarm_snooze_min(500);
    nvs_config_set_alarm_ring_min(500);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_SNOOZE_HI, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_RING_HI, c.ring_min);
}

void test_load_clamps_corrupt_ramp(void) {
    nvs_config_set_alarm_wd_vs(500);
    nvs_config_set_alarm_we_vm(65535);
    nvs_config_set_alarm_hol_rmp(9999);
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    /* The volumes are stored as is: alarm_ramp_volume() is the one clamp
       (test_alarm_ramp pins it). */
    TEST_ASSERT_EQUAL_UINT16(500, c.day[DAY_WEEKDAY].vol_start);
    TEST_ASSERT_EQUAL_UINT16(65535, c.day[DAY_WEEKEND].vol_max);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_RAMP_HI, c.day[DAY_HOLIDAY].ramp_s);
    /* A start above the max is stored as is; the ramp curve clamps it. */
    nvs_config_set_alarm_sum_vs(180);
    nvs_config_set_alarm_sum_vm(100);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(180, c.day[DAY_SUMMER].vol_start);
    TEST_ASSERT_EQUAL_UINT16(100, c.day[DAY_SUMMER].vol_max);
}

void test_load_lead_minutes_default_and_clamp(void) {
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(10, c.lead_min);
    hal_nvs_write_u16(NVS_KEY_ALARM_LEAD, 0);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(0, c.lead_min); /* 0 is a real setting: no pre-alarm window */
    nvs_config_set_alarm_lead_min(60000);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_LEAD_HI, c.lead_min);
}

void test_load_nag_settings_default_and_clamp(void) {
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT8(25, c.nag_pct);
    TEST_ASSERT_EQUAL_UINT8(BATT_NAG_DEFAULT_PCT, c.nag_pct);
    TEST_ASSERT_EQUAL_UINT16(20, c.nag_chirp_min);
    hal_nvs_write_u16(NVS_KEY_ALARM_NAG_PCT, 0);
    hal_nvs_write_u16(NVS_KEY_ALARM_NAG_CHIRP, 0);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT8(0, c.nag_pct); /* 0 is a real setting: the nag is off */
    TEST_ASSERT_EQUAL_UINT16(0, c.nag_chirp_min);
    nvs_config_set_alarm_nag_pct(60000);
    nvs_config_set_alarm_nag_chirp_min(60000);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT8(CFG_BOUND_ALARM_NAG_PCT_HI, c.nag_pct);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_NAG_MIN_HI, c.nag_chirp_min);
}

void test_load_card_minutes_default_and_clamp(void) {
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(30, c.card_min);
    hal_nvs_write_u16(NVS_KEY_ALARM_CARD_MIN, 0);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(0, c.card_min); /* 0 is a real setting: no card */
    nvs_config_set_alarm_card_min(60000);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(CFG_BOUND_ALARM_CARD_HI, c.card_min);
}

void test_load_led_settings(void) {
    alarm_cfg_t c;
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT32(0xFF7800u, c.led_rgb);
    TEST_ASSERT_EQUAL_UINT8(100, c.led_pct);

    nvs_config_set_alarm_led_color("#00a0Ff");
    nvs_config_set_alarm_led_pct(55);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT32(0x00A0FFu, c.led_rgb);
    TEST_ASSERT_EQUAL_UINT8(55, c.led_pct);

    /* corrupt values: a bad colour falls back to amber, the level clamps */
    nvs_config_set_alarm_led_color("amber");
    nvs_config_set_alarm_led_pct(900);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT32(0xFF7800u, c.led_rgb);
    TEST_ASSERT_EQUAL_UINT8(100, c.led_pct);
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
        TEST_ASSERT_EQUAL_UINT16(20, c.day[i].vol_start);
        TEST_ASSERT_EQUAL_UINT16(150, c.day[i].vol_max);
        TEST_ASSERT_EQUAL_UINT16(60, c.day[i].ramp_s);
    }
    TEST_ASSERT_EQUAL_UINT16(9, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT16(2, c.ring_min);
    TEST_ASSERT_EQUAL_UINT16(3, c.rerings);
    TEST_ASSERT_EQUAL_UINT32(0, c.override_wall);

    nvs_config_set_alarm_hol_on(1);
    nvs_config_set_alarm_hol_time(1015);
    nvs_config_set_alarm_sum_tone(TONE_GRANVALS);
    nvs_config_set_alarm_hol_vs(30);
    nvs_config_set_alarm_hol_vm(120);
    nvs_config_set_alarm_hol_rmp(90);
    nvs_config_set_alarm_snooze_min(5);
    nvs_config_set_alarm_next_at(1800000000u);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(30, c.day[DAY_HOLIDAY].vol_start);
    TEST_ASSERT_EQUAL_UINT16(120, c.day[DAY_HOLIDAY].vol_max);
    TEST_ASSERT_EQUAL_UINT16(90, c.day[DAY_HOLIDAY].ramp_s);
    TEST_ASSERT_TRUE(c.day[DAY_HOLIDAY].on);
    TEST_ASSERT_EQUAL_UINT16(1015, c.day[DAY_HOLIDAY].hhmm);
    TEST_ASSERT_EQUAL_UINT8(TONE_GRANVALS, c.day[DAY_SUMMER].tone);
    TEST_ASSERT_EQUAL_UINT16(5, c.snooze_min);
    TEST_ASSERT_EQUAL_UINT32(1800000000u, c.override_wall);
}

/* Mutation round: the edges of a stored time and tone, any non-zero "on", an
   unusable day type from the injected callback, and the last horizon day. */
void test_load_rejects_hhmm_at_the_edges(void) {
    alarm_cfg_t c;
    hal_nvs_write_u16(NVS_KEY_ALARM_WD_TIME, 2400); /* hour 24 */
    hal_nvs_write_u16(NVS_KEY_ALARM_WE_TIME, 1260); /* minute 60 */
    hal_nvs_write_u16(NVS_KEY_ALARM_HOL_TIME, 2359);
    hal_nvs_write_u16(NVS_KEY_ALARM_HOL_TONE, TONE_COUNT);
    hal_nvs_write_u16(NVS_KEY_ALARM_SUM_TONE, TONE_COUNT - 1);
    alarm_cfg_load(&c);
    TEST_ASSERT_EQUAL_UINT16(NVS_DEFAULT_ALARM_TIME, c.day[DAY_WEEKDAY].hhmm);
    TEST_ASSERT_EQUAL_UINT16(NVS_DEFAULT_ALARM_TIME, c.day[DAY_WEEKEND].hhmm);
    TEST_ASSERT_EQUAL_UINT16(2359, c.day[DAY_HOLIDAY].hhmm);
    TEST_ASSERT_EQUAL_UINT8(NVS_DEFAULT_ALARM_TONE, c.day[DAY_HOLIDAY].tone);
    TEST_ASSERT_EQUAL_UINT8(TONE_COUNT - 1, c.day[DAY_SUMMER].tone);
}

void test_load_any_nonzero_on_is_on(void) {
    alarm_cfg_t c;
    hal_nvs_write_u16(NVS_KEY_ALARM_WD_ON, 2);
    hal_nvs_write_u16(NVS_KEY_ALARM_WE_ON, 0);
    alarm_cfg_load(&c);
    TEST_ASSERT_TRUE(c.day[DAY_WEEKDAY].on);
    TEST_ASSERT_FALSE(c.day[DAY_WEEKEND].on);
}

static day_type_t invalid_dt(time_t t) {
    (void)t;
    return (day_type_t)SCHEDULE_DAY_TYPES;
}

void test_override_with_an_invalid_day_type_is_ignored(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKDAY].on = false;
    c.day[DAY_HOLIDAY].on = false;
    const time_t from = mk(2026, 12, 7, 5, 0);
    c.override_wall = (uint32_t)mk(2026, 12, 7, 8, 0);
    TEST_ASSERT_EQUAL_UINT32(0, alarm_sched_next(&c, from, invalid_dt, NULL));
}

static day_type_t monday_summer_dt(time_t t) {
    struct tm tm;
    localtime_r(&t, &tm);
    return tm.tm_wday == 1 ? DAY_SUMMER : DAY_WEEKDAY;
}

void test_weekly_alarm_seven_days_out_is_in_the_horizon(void) {
    alarm_cfg_t c = cfg_weekday_645();
    c.day[DAY_WEEKDAY].on = false;
    c.day[DAY_SUMMER] = (alarm_day_cfg_t){.on = true, .hhmm = 700, .tone = 1};
    /* Monday 07:30: this morning's 07:00 is gone, the next is exactly a week out */
    const time_t from = mk(2026, 12, 7, 7, 30);
    TEST_ASSERT_EQUAL_UINT32((uint32_t)mk(2026, 12, 14, 7, 0), alarm_sched_next(&c, from, monday_summer_dt, NULL));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_load_rejects_hhmm_at_the_edges);
    RUN_TEST(test_load_any_nonzero_on_is_on);
    RUN_TEST(test_override_with_an_invalid_day_type_is_ignored);
    RUN_TEST(test_weekly_alarm_seven_days_out_is_in_the_horizon);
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
    RUN_TEST(test_summer_time_weekday_0645);
    RUN_TEST(test_override_exactly_at_from_counts);
    RUN_TEST(test_dst_fall_back_ambiguous_0130_resolves_once);
    RUN_TEST(test_midnight_dst_zone_noon_probe);
    RUN_TEST(test_set_override_stores_hhmm_and_resolved_epoch);
    RUN_TEST(test_set_override_zero_clears_both);
    RUN_TEST(test_set_override_reports_a_failed_write);
    RUN_TEST(test_set_override_refused_on_an_implausible_clock);
    RUN_TEST(test_load_clamps_corrupt_values);
    RUN_TEST(test_load_clamps_corrupt_ramp);
    RUN_TEST(test_load_lead_minutes_default_and_clamp);
    RUN_TEST(test_load_card_minutes_default_and_clamp);
    RUN_TEST(test_load_nag_settings_default_and_clamp);
    RUN_TEST(test_load_led_settings);
    RUN_TEST(test_midnight_alarm_in_horizon);
    RUN_TEST(test_load_defaults_and_values);
    return UNITY_END();
}
