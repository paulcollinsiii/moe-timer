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
   4: the HA event queue (alarm_event.h).
   5: the last instance whose pre-alarm window ran.
   6: the Good-morning card's end, and whether the instance paused a timer. */
#define ALARM_RTC_VERSION 6

/* The pre-alarm window is not bounded by a deadline: it is only opened with
   its whole worst case still ahead, so it has ended before the alarm and the
   radio never overlaps the sound or the LEDs. The worst case is the window's
   own join bound, NET_JOIN_TIMEOUT_MS (90 s: the NTP settle NET_NTP_SETTLE_
   TIMEOUT_MS 35 s, the MQTT connect ~10 s, the event/state drains and the
   teardown all inside it; a static assert in wake_flow.c keeps this figure at
   or above it), plus the post-join apply and a margin. A lead too short for
   that (a 1 minute lead) simply gets no pre-alarm window. */
#define ALARM_PREWAKE_JOIN_SEC 90
#define ALARM_PREWAKE_MARGIN_SEC 10
#define ALARM_PREWAKE_MIN_WINDOW_SEC (ALARM_PREWAKE_JOIN_SEC + ALARM_PREWAKE_MARGIN_SEC)

typedef enum { ALARM_PH_IDLE = 0, ALARM_PH_SNOOZED } alarm_phase_t;

typedef struct {
    uint8_t version, phase, timeouts;    /* timeouts: unattended rings so far */
    uint8_t tone;                        /* captured at first ring */
    uint16_t vol_start, vol_max, ramp_s; /* the instance's volume ramp, captured with the tone */
    uint32_t alarm_wall;                 /* the instance being handled */
    uint32_t ring_at;                    /* SNOOZED: when to ring again */
    uint32_t last_handled_wall;          /* dismissed/missed instance: never re-fires */
    uint32_t prealarm_wall;              /* the instance whose pre-alarm window ran (or was tried): not again */
    uint32_t card_until;                 /* the Good-morning card is on the glass until then (0 = none) */
    uint8_t timer_interrupted;           /* the instance paused a running timer (no card after it); set by the wake */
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

/* The wall time the SLEEP plans its wake for: wake_wall (alarm_ring_wake_wall)
   or, for an idle alarm with a lead (lead_min > 0) whose pre-alarm window has
   not run, the lead (wake_wall - lead_min minutes), when that is still ahead.
   A snooze end, no alarm (0), a lead of 0, an instance already warned about
   and a lead already begun all return wake_wall. The end of a card still up
   (card_until, after `now`) is a wake too: the earlier of the two wins, and it
   is the only one when there is no alarm. Not the OTA gate's or the marker's
   figure: those stay the alarm's own instant. */
uint32_t alarm_ring_plan_wall(const alarm_rtc_t *st, uint32_t wake_wall, uint16_t lead_min, time_t now);

/* The Good-morning card went on the glass at `now`: it stays until
   card_min minutes on (alarm_cfg_t.card_min), a press, or the next ring. 0
   arms nothing. The sleep plan wakes for its end (alarm_ring_plan_wall). */
void alarm_ring_card_arm(alarm_rtc_t *st, time_t now, uint16_t card_min);

/* True while the card is meant to be showing. The end itself is not "up": that
   wake reverts it. */
bool alarm_ring_card_up(const alarm_rtc_t *st, time_t now);

/* Should THIS wake open the pre-alarm window for next_alarm? Idle, a lead, the
   instance not yet warned about, now inside the lead, and still at least
   ALARM_PREWAKE_MIN_WINDOW_SEC before the alarm. */
bool alarm_prewake_due(const alarm_rtc_t *st, uint32_t next_alarm, uint16_t lead_min, time_t now);

/* True when the override was the instance just handled (dismissed, missed or
   D-dismissed while snoozed) and must now be cleared (NVS al_next, see the
   plan's tombstone rule). Not valid for the silent-miss path of
   alarm_ring_due(): the stale rule clears an override dropped there. */
bool alarm_ring_consumed_override(const alarm_rtc_t *st, const alarm_cfg_t *c);

#endif
