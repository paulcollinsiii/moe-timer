/* The battery's night, for the alarm clock (host-tested; no ADC of its own).
 *
 * Two jobs share one small RTC-resident state, and both live off the reading
 * every wake already takes at boot (lock_gate_check_charge), so this module
 * adds no ADC read and no wake:
 *   - the "is it on power?" inference (battery_policy_on_power);
 *   - the overnight drain: the state of charge when Bed Time engaged, against
 *     the state of charge when the next alarm started ringing. The drops of the
 *     last BATT_DRAIN_NIGHTS nights are an NVS blob (the RTC copy would not
 *     survive an OTA reboot), and the HA sensors and the suggested nag
 *     threshold come from it.
 *
 * RTC state, zero = "nothing known": a cold boot, an OTA reboot or a panic
 * simply forgets the inference (BATT_POWER_READY_SAMPLES wakes rebuild it) and
 * the open night (that night records no drop). No version stamp: there is nothing to migrate. */
#ifndef BATT_NIGHT_H
#define BATT_NIGHT_H

#include <stdbool.h>
#include <stdint.h>

#include "battery_policy.h"

/* This wake's boot-time reading (calibrated mV, <= 0 for a failed read): feeds
   the on-power inference and remembers the latest state of charge. */
void batt_night_sample(int mv);

/* The latest state of charge, percent, from the latest good reading; 100 when
   there has been none, so a cell that was never read is never nagged about. */
uint8_t batt_night_soc(void);

/* The latched on-power verdict (battery_policy_on_power). */
bool batt_night_on_power(void);

/* Has the inference seen enough samples (BATT_POWER_READY_SAMPLES) to have
   latched a verdict? False for the first wakes after any reset: the nag stays
   silent until then, since a charging device it cannot yet tell from an
   unplugged one would be nagged. */
bool batt_night_power_ready(void);

/* Bed Time engaged: remember the latest state of charge as the night's start.
   A second engage the same night (a ring through Bed Time) restarts the night. */
void batt_night_bed(void);

/* An alarm is about to ring: close the night. Records bed - now as one more
   overnight drop, unless there is no open night, the device was on power at
   ANY sample since Bed Time engaged (the charger hides the drain: a sample on
   power voids the open night), the charge rose, or the night lasted over 16 h
   or the clock stepped back across it. Idempotent: the night is closed once. */
void batt_night_alarm(void);

/* The stored drain history; false (and *out zeroed) when none has been recorded
   or the blob is unreadable. */
bool batt_night_history(batt_drain_t *out);

#endif
