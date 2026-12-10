/* Alarm clock schedule (pure C, host-tested): when is the next alarm.
 *
 * A per-day-type schedule plus a one-shot "next alarm" override. Times are
 * local wall-clock HHMM, resolved with mktime() (tm_isdst = -1), so a time
 * that does not exist on a spring-forward night (02:30) normalises to the hour
 * after (03:30) and rings then. Day types come from the injected day-type
 * function (schedule_get_day_type() in firmware: holiday > weekend > summer >
 * weekday); this module adds no calendar logic of its own. */
#ifndef ALARM_SCHED_H
#define ALARM_SCHED_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "esp_compat.h" /* esp_err_t */
#include "schedule.h"   /* day_type_t, SCHEDULE_DAY_TYPES */

typedef struct {
    bool on;
    uint16_t hhmm;
    uint8_t tone;
    /* The volume ramp (alarm_ramp.h): percent at the first note, percent it
       settles at, seconds between. The volumes are loaded as stored and
       alarm_ramp_volume() clamps them (to TONES_VOLUME_MAX, and start to
       max); ramp_s is clamped to CFG_BOUND_ALARM_RAMP_HI on load. */
    uint16_t vol_start, vol_max, ramp_s;
} alarm_day_cfg_t;

typedef struct {
    alarm_day_cfg_t day[SCHEDULE_DAY_TYPES]; /* indexed by day_type_t */
    uint16_t snooze_min, ring_min, rerings;
    /* The ring's lights, shared by every day type: colour as 0xRRGGBB (a stored
       value that is not "#RRGGBB" loads as the default amber) and the
       brightness peak, clamped to 100. */
    uint32_t led_rgb;
    uint8_t led_pct;
    uint16_t lead_min;      /* pre-alarm wake + window, minutes ahead; 0 = none (alarm_ring_plan_wall) */
    uint16_t card_min;      /* the Good-morning card stays up this long after a dismissal; 0 = no card */
    uint8_t nag_pct;        /* the charge nag: at bed time with the battery at or under this percent; 0 = off */
    uint16_t nag_chirp_min; /* ...it chirps for this many minutes; 0 = screen and event only */
    uint32_t override_wall; /* 0 = none */
} alarm_cfg_t;

typedef day_type_t (*alarm_day_type_fn)(time_t);

/* An alarm fires when wall <= now < wall + ALARM_FIRE_GRACE_SEC and that
   instance has not been handled; a later wake skips it silently. */
#define ALARM_FIRE_GRACE_SEC 300
/* alarm_sched_next() looks this many local dates ahead (today included). */
#define ALARM_HORIZON_DAYS 8

/* NVS -> struct, through the nvs_config_get_alarm_* getters. A failed read
   leaves that field at its default. */
void alarm_cfg_load(alarm_cfg_t *out);

/* Earliest alarm instance with wall >= from; 0 = none within
   ALARM_HORIZON_DAYS. *day_cfg_out (nullable) receives the config that alarm
   uses; an override takes the tone of its own date's day type.
   A pending override REPLACES the scheduled alarm of its own date (it
   suppresses it) and adds one when that date's alarm is off. Other dates are
   unaffected. */
uint32_t alarm_sched_next(const alarm_cfg_t *c, time_t from, alarm_day_type_fn dt, alarm_day_cfg_t *day_cfg_out);

/* Resolve an HHMM override to the next occurrence strictly after now
   (0 for hhmm == 0). */
uint32_t alarm_sched_resolve_override(uint16_t hhmm, time_t now);

/* The one writer of the override pair: stores the HHMM and the epoch it
   resolved to against hal_time_now(). 0 means "none" and clears both. (A
   consumed override clears only the HHMM, which is the wake flow's, not this.)
   The HA set path and the bulk document both call it, as an nvs_config-shaped
   setter. An HHMM on an implausible clock (time_util_clock_plausible) is
   refused with ESP_ERR_INVALID_STATE and writes nothing, so a retained `set/`
   retries next window. Midnight cannot be an override, since 0 means none; the
   HHMM is validated by the caller with quiet_hhmm_valid(). */
esp_err_t alarm_sched_set_override_now(uint16_t hhmm);

#endif
