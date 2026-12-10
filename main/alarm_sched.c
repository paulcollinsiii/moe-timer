#include "alarm_sched.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "config_validate.h"
#include "hal_time.h"
#include "nvs_config.h"
#include "nvs_defaults.h"
#include "time_util.h"
#include "tones.h"

static uint16_t clamp_u16(uint16_t v, uint16_t lo, uint16_t hi) {
    return v < lo ? lo : v > hi ? hi : v;
}

/* The nvs_config getters write the default into *out before reading, so a
   failed read leaves that field at its default. A corrupt stored value is
   clamped to the config bounds (an unusable hhmm or tone falls back to its
   default) so it cannot give a zero-length snooze or ring. */
typedef struct {
    esp_err_t (*on)(uint16_t *);
    esp_err_t (*time)(uint16_t *);
    esp_err_t (*tone)(uint16_t *);
    esp_err_t (*vs)(uint16_t *);
    esp_err_t (*vm)(uint16_t *);
    esp_err_t (*rmp)(uint16_t *);
} day_getters_t;

static void load_day(alarm_day_cfg_t *d, const day_getters_t *g) {
    uint16_t v = 0;
    g->on(&v);
    d->on = v != 0;
    g->time(&v);
    d->hhmm = (v / 100 <= 23 && v % 100 <= 59) ? v : NVS_DEFAULT_ALARM_TIME;
    g->tone(&v);
    d->tone = v < TONE_COUNT ? (uint8_t)v : (uint8_t)NVS_DEFAULT_ALARM_TONE;
    g->vs(&v);
    d->vol_start = v; /* not clamped here: alarm_ramp_volume() is the one clamp */
    g->vm(&v);
    d->vol_max = v;
    g->rmp(&v);
    d->ramp_s = clamp_u16(v, 0, CFG_BOUND_ALARM_RAMP_HI);
}

#define DAY_GETTERS(d)                                                                                   \
    {                                                                                                    \
        nvs_config_get_alarm_##d##_on, nvs_config_get_alarm_##d##_time, nvs_config_get_alarm_##d##_tone, \
            nvs_config_get_alarm_##d##_vs, nvs_config_get_alarm_##d##_vm, nvs_config_get_alarm_##d##_rmp \
    }

void alarm_cfg_load(alarm_cfg_t *out) {
    memset(out, 0, sizeof *out);
    static const day_getters_t wd = DAY_GETTERS(wd), we = DAY_GETTERS(we), hol = DAY_GETTERS(hol),
                               sum = DAY_GETTERS(sum);
    load_day(&out->day[DAY_WEEKDAY], &wd);
    load_day(&out->day[DAY_WEEKEND], &we);
    load_day(&out->day[DAY_HOLIDAY], &hol);
    load_day(&out->day[DAY_SUMMER], &sum);
    nvs_config_get_alarm_snooze_min(&out->snooze_min);
    nvs_config_get_alarm_ring_min(&out->ring_min);
    nvs_config_get_alarm_rerings(&out->rerings);
    out->snooze_min = clamp_u16(out->snooze_min, CFG_BOUND_ALARM_SNOOZE_LO, CFG_BOUND_ALARM_SNOOZE_HI);
    out->ring_min = clamp_u16(out->ring_min, CFG_BOUND_ALARM_RING_LO, CFG_BOUND_ALARM_RING_HI);
    out->rerings = clamp_u16(out->rerings, 0, CFG_BOUND_ALARM_RERINGS_HI);
    char color[CFG_BOUND_ALARM_LED_COLOR_MAX] = NVS_DEFAULT_ALARM_LED_COLOR;
    (void)nvs_config_get_alarm_led_color(color, sizeof(color));
    if (!config_is_hex_color(color))
        (void)snprintf(color, sizeof(color), "%s", NVS_DEFAULT_ALARM_LED_COLOR);
    out->led_rgb = (uint32_t)strtoul(color + 1, NULL, 16);
    uint16_t pct = NVS_DEFAULT_ALARM_LED_PCT;
    (void)nvs_config_get_alarm_led_pct(&pct);
    out->led_pct = (uint8_t)clamp_u16(pct, 0, CFG_BOUND_ALARM_LED_PCT_HI);
    out->lead_min = NVS_DEFAULT_ALARM_LEAD_MIN;
    (void)nvs_config_get_alarm_lead_min(&out->lead_min);
    out->lead_min = clamp_u16(out->lead_min, 0, CFG_BOUND_ALARM_LEAD_HI);
    out->card_min = NVS_DEFAULT_ALARM_CARD_MIN;
    (void)nvs_config_get_alarm_card_min(&out->card_min);
    out->card_min = clamp_u16(out->card_min, 0, CFG_BOUND_ALARM_CARD_HI);
    uint16_t nag_pct = NVS_DEFAULT_ALARM_NAG_PCT;
    (void)nvs_config_get_alarm_nag_pct(&nag_pct);
    out->nag_pct = (uint8_t)clamp_u16(nag_pct, 0, CFG_BOUND_ALARM_NAG_PCT_HI);
    out->nag_chirp_min = NVS_DEFAULT_ALARM_NAG_CHIRP_MIN;
    (void)nvs_config_get_alarm_nag_chirp_min(&out->nag_chirp_min);
    out->nag_chirp_min = clamp_u16(out->nag_chirp_min, 0, CFG_BOUND_ALARM_NAG_MIN_HI);
    nvs_config_get_alarm_next_at(&out->override_wall);
}

/* Local wall time `hhmm` on the local date of `base`, `add_days` later.
   mktime() normalises a time that does not exist (spring-forward 02:30 ->
   03:30). Returns -1 when mktime fails. */
static time_t wall_on(const struct tm *base, int add_days, uint16_t hhmm) {
    struct tm tm = *base;
    tm.tm_mday += add_days;
    tm.tm_hour = hhmm / 100;
    tm.tm_min = hhmm % 100;
    tm.tm_sec = 0;
    tm.tm_isdst = -1;
    return mktime(&tm);
}

static bool same_local_date(time_t a, time_t b) {
    struct tm ta, tb;
    localtime_r(&a, &ta);
    localtime_r(&b, &tb);
    return ta.tm_year == tb.tm_year && ta.tm_yday == tb.tm_yday;
}

uint32_t alarm_sched_next(const alarm_cfg_t *c, time_t from, alarm_day_type_fn dt, alarm_day_cfg_t *day_cfg_out) {
    time_t best = 0;
    const alarm_day_cfg_t *best_cfg = NULL;

    /* The override: a candidate of its own, and it suppresses its date's
       scheduled alarm for as long as override_wall is non-zero (past or not,
       so a handled override cannot hand the date back to the schedule). */
    time_t ov = (time_t)c->override_wall;
    if (ov != 0 && ov >= from) {
        day_type_t t = dt(ov);
        if ((unsigned)t < SCHEDULE_DAY_TYPES) {
            best = ov;
            best_cfg = &c->day[t];
        }
    }

    struct tm base;
    localtime_r(&from, &base);
    for (int d = 0; d < ALARM_HORIZON_DAYS; d++) {
        time_t probe = wall_on(&base, d, 1200); /* noon: any day's date, DST-safe */
        if (probe == (time_t)-1)
            continue;
        day_type_t t = dt(probe);
        if ((unsigned)t >= SCHEDULE_DAY_TYPES || !c->day[t].on)
            continue;
        if (ov != 0 && same_local_date(ov, probe))
            continue; /* replaced by the override */
        time_t w = wall_on(&base, d, c->day[t].hhmm);
        if (w == (time_t)-1 || w < from)
            continue;
        if (best == 0 || w < best) {
            best = w;
            best_cfg = &c->day[t];
        }
        break; /* later dates only get later */
    }

    if (best == 0)
        return 0;
    if (day_cfg_out)
        *day_cfg_out = *best_cfg;
    return (uint32_t)best;
}

uint32_t alarm_sched_resolve_override(uint16_t hhmm, time_t now) {
    if (hhmm == 0)
        return 0;
    struct tm base;
    localtime_r(&now, &base);
    time_t w = wall_on(&base, 0, hhmm);
    if (w != (time_t)-1 && w <= now)
        w = wall_on(&base, 1, hhmm);
    return w == (time_t)-1 ? 0 : (uint32_t)w;
}

/* The epoch is written first and the HHMM second, so "pending" (HHMM != 0)
   never shows without its epoch. hhmm 0 resolves to epoch 0, so the same two
   writes clear both. */
static esp_err_t set_override(uint16_t hhmm, time_t now) {
    esp_err_t err = nvs_config_set_alarm_next_at(alarm_sched_resolve_override(hhmm, now));
    return err != ESP_OK ? err : nvs_config_set_alarm_next(hhmm);
}

esp_err_t alarm_sched_set_override_now(uint16_t hhmm) {
    time_t now = hal_time_now();
    /* An unset clock cannot resolve an HHMM to an epoch. Clearing needs none. */
    if (hhmm != 0 && !time_util_clock_plausible(now))
        return ESP_ERR_INVALID_STATE;
    return set_override(hhmm, now);
}
