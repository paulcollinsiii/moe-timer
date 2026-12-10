/* Bed Time gate policy (pure C, host-tested). At/after a configured
 * evening time the orchestrator locks the device onto the Bed Time
 * screen until day rollover; this module holds the decisions, main.c
 * holds the plumbing. HHMM 0 disables the feature entirely (the value
 * is nullable — not every device belongs to a kid). */
#ifndef BEDTIME_H
#define BEDTIME_H

#include <stdbool.h>
#include <stdint.h>
#include <time.h>

#include "timer.h" /* timer_state_t */

/* Valid bedtime config: 0 (disabled) or an evening time 1800-2359.
   The floor guarantees a bad edit can't lock the device during the day —
   HA (picked up at the ~2 h bedtime wakes) is the only remote fix path. */
bool bedtime_hhmm_valid(int hhmm);

/* Config HHMM -> minutes-of-day for the checks below; -1 = disabled
   (HHMM 0 or invalid). */
int bedtime_minutes(int hhmm);

/* In the bedtime window? Never wraps midnight: validation pins bedtime
   to the evening, and the post-midnight wake runs day rollover first,
   which clears the lock. */
bool bedtime_active(int now_min, int bed_min);

/* Would a screen break started now still be running at bedtime? Then
   skip the break and go straight to Bed Time. */
bool bedtime_break_would_cross(int now_min, int dur_min, int bed_min);

/* Audible alert only when the crossing interrupts someone: a RUNNING
   timer, or a Screen Break in progress. Idle/paused/expired engage
   silently. break_active comes from timer_break_active() (slot 0) — a
   break runs behind whatever timer is selected, so the active state
   alone would miss it. */
bool bedtime_should_alert(timer_state_t state, bool break_active);

/* ---- the charge nag ----------------------------------------------------
 *
 * At bed time, with an alarm armed for the morning, the battery at or under the
 * nag threshold and no power inferred (battery_policy_on_power), the Bed Time
 * screen asks to be plugged in, chirps for a while and tells Home Assistant. */

/* `alarm_armed_next_day` is bedtime_alarm_soon(); batt_pct is the state of
   charge. nag_pct 0 turns the nag off. (A device at or under the Charge Me!
   level is taken by that lock before Bed Time is ever judged.) */
bool bedtime_nag_due(bool alarm_armed_next_day, uint8_t batt_pct, uint8_t nag_pct, bool on_power);

/* Is an alarm (the earliest upcoming ring, epoch; 0 = none) less than 24 hours
   away, i.e. before the next Bed Time engages? A past instant (due, not yet
   rung) counts. */
bool bedtime_alarm_soon(uint32_t alarm_wall, time_t now);

/* Does the chirp session that began at `start` (epoch; 0 = none) still run at
   `now`? Only while start <= now < start + chirp_min minutes, the end derived
   from the CURRENT chirp_min: a clock stepped back before the start ends the
   session instead of extending it. */
bool bedtime_nag_chirping(time_t now, uint32_t start, uint16_t chirp_min);

#endif /* BEDTIME_H */
