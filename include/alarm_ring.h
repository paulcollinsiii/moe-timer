/* Alarm ring / snooze / dismiss state machine (pure C, host-tested).
 *
 * The state lives in an RTC-resident struct the wake flow owns
 * (alarm_rtc_t); this module only decides. It is deliberately NOT part of
 * rtc_state_t: timer_reset()'s memset on the day rollover must not be able to
 * touch a snoozed alarm.
 *
 * Instances: an alarm instance is identified by its wall time. It fires when
 * alarm_wall <= now < alarm_wall + ALARM_FIRE_GRACE_SEC and it has not been
 * handled (dismissed or missed). Manual snoozes are unlimited; only unattended
 * ring timeouts count toward the re-ring limit, and after cfg->rerings of them
 * with no press the alarm is missed. */
#ifndef ALARM_RING_H
#define ALARM_RING_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "alarm_event.h"
#include "alarm_sched.h"

/* 2: the art variant left the struct (the display's art episode keeps it).
   3: the day's volume ramp is captured beside the tone.
   4: the HA event queue (alarm_event.h). */
#define ALARM_RTC_VERSION 4

typedef enum { ALARM_PH_IDLE = 0, ALARM_PH_SNOOZED } alarm_phase_t;

typedef struct {
    uint8_t version, phase, timeouts;    /* timeouts: unattended rings so far */
    uint8_t tone;                        /* captured at first ring */
    uint16_t vol_start, vol_max, ramp_s; /* the instance's volume ramp, captured with the tone */
    uint32_t alarm_wall;                 /* the instance being handled */
    uint32_t ring_at;                    /* SNOOZED: when to ring again */
    uint32_t last_handled_wall;          /* dismissed/missed instance: never re-fires */
    alarm_evt_queue_t evt;               /* events not yet published to HA (a window flushes them) */
} alarm_rtc_t;

typedef enum { ALARM_RES_SNOOZE, ALARM_RES_DISMISS, ALARM_RES_TIMEOUT } alarm_ring_result_t;
typedef enum { ALARM_OUT_SNOOZED, ALARM_OUT_DISMISSED, ALARM_OUT_MISSED } alarm_outcome_t;

/* Version mismatch (first boot, OTA, a reboot that zeroed RTC) -> zero the
   struct and stamp the version. */
void alarm_ring_guard(alarm_rtc_t *st);

/* The `from` to hand alarm_sched_next(): now - ALARM_FIRE_GRACE_SEC, but never
   at or before an instance already handled, so a dismissed alarm is not
   returned again (and wake planning never aims at a past instant). */
time_t alarm_ring_sched_from(const alarm_rtc_t *st, time_t now);

/* Should this wake ring? next_alarm = alarm_sched_next(c,
   alarm_ring_sched_from(st, now), ...) with `day` its config. When an alarm
   is due this captures the instance (alarm_wall, tone, volume ramp, timeouts
   = 0) into st, so ring with st's tone and ramp, not `day`'s; call it once per wake. The art is not
   kept here: it is the display's SPRITE_LOCK_ALARM episode (one random draw per
   instance, held until the instance is handled), so every screen of that
   instance shows the same picture.

   SNOOZED: due from ring_at, but only until ring_at + ALARM_FIRE_GRACE_SEC.
   Past that, or when a distinct next_alarm (!= alarm_wall) is itself inside
   its fire window, the snoozed instance is dropped as a silent miss (marked
   handled, IDLE) and next_alarm is then judged as for IDLE, so a due next
   instance supersedes it in the same call.

   *missed_wall (nullable) receives the instance this call silently dropped, 0
   when none, so the caller can end that instance's art episode. (An override
   it carried is cleared by the wake flow's stale rule, not here.) */
bool alarm_ring_due(alarm_rtc_t *st, time_t now, uint32_t next_alarm, const alarm_day_cfg_t *day,
                    uint32_t *missed_wall);

/* Apply the outcome of one ring. `now` must be read after the ring returns,
   or the snooze is shortened by the ring's length. A manual snooze resets the
   unattended-timeout count. */
alarm_outcome_t alarm_ring_after(alarm_rtc_t *st, const alarm_cfg_t *c, time_t now, alarm_ring_result_t r);

/* A D press while SNOOZED: dismiss that instance. */
void alarm_ring_dismiss_snoozed(alarm_rtc_t *st);

/* The next wall time the device must be awake for: while SNOOZED the snooze
   end, or an earlier next_alarm that is a different instance; else next_alarm
   unless that instance is already handled; 0 = none. */
uint32_t alarm_ring_wake_wall(const alarm_rtc_t *st, uint32_t next_alarm);

/* True when the override was the instance just handled (dismissed, missed or
   D-dismissed while snoozed) and must now be cleared (NVS al_next, see the
   plan's tombstone rule). Not valid for the silent-miss path of
   alarm_ring_due(): the stale rule clears an override dropped there. */
bool alarm_ring_consumed_override(const alarm_rtc_t *st, const alarm_cfg_t *c);

#endif
