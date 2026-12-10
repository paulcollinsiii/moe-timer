#pragma once
#include <stdbool.h>
#include <stdint.h>

/* Low-battery policy (pure, host-tested). Two tiers below normal:
   - WARN (<= 15%): the main layout's progress bar carries a
     "Charge Me!!!" badge; everything else keeps working.
   - LOCK (<= 10%): full stop — the panel shows only "Charge Me!" and the
     device sleeps long intervals with buttons/NTP/timer actions disabled
     (an e-ink refresh during brownout can leave persistent artifacts).
   Hysteresis: once locked, stay locked until the reading clears the WARN
   band (> 15%) so readings bouncing around 10% cannot flap the panel. */

#define BATT_WARN_PCT 15
#define BATT_LOCK_PCT 10

#ifdef __cplusplus
extern "C" {
#endif

typedef enum {
    BATT_OK = 0,
    BATT_WARN,
    BATT_LOCK,
} batt_policy_t;

batt_policy_t battery_policy_evaluate(int pct, bool currently_locked);

/* ---- "is it on power?" and the overnight drain (the alarm clock's charge nag) ----

   There is no charge-sense pin: the only power signal is the battery voltage on
   GPIO 4, so "on power" is INFERRED, from a reading taken at the start of every wake.

   Both constants come from the owner's Home Assistant history (2026-12-10).
   That data is per network window, roughly hourly, NOT per wake, so per-wake
   bench confirmation is still pending (docs/behavior/alarm_clock.md, "Bench").

   - BATT_ON_POWER_TOP_MV: a fully charged cell RESTING off power reads
     4150-4154 mV for up to ~20 h, so the top must sit above that. A charger
     reached 4224 mV once (the test unit), but julia's timer never exceeded
     4168 mV, which may be its charger's plateau: a device left plugged in at
     full may therefore unlatch (a flat reading under the top counts as off),
     and that night then records ~0 % instead of being voided.
   - BATT_ON_POWER_RISE_MV: above the noise floor. Single-sample dips and
     recoveries of 30-50 mV occur on a resting cell. A reading that has moved
     this far up (or down) since TWO wakes earlier is a trend, not noise. Two
     wakes, not one, so a plug-in step (one big jump, then a plateau) is seen by
     two consecutive evaluations. A plug-in is a 186-220 mV step and charging
     then climbs ~250 mV/h; on frequent wakes the rise between two wakes is
     small, so detection relies on the plug-in step, and the latch holds
     through the slow climb (a rise under RISE is a hold, not an "off"). */
#define BATT_ON_POWER_TOP_MV 4180
#define BATT_ON_POWER_RISE_MV 60

/* The inference's whole state; RTC-resident in the firmware (batt_night.c), so
   the zero state means "no history, not on power". */
typedef struct {
    uint16_t mv_old;  /* the reading two wakes ago, 0 = none */
    uint16_t mv_last; /* the reading one wake ago, 0 = none */
    int8_t last_ev;   /* the previous evaluation's evidence: +1 on power, -1 off, 0 none */
    uint8_t on;       /* the latched verdict */
    uint8_t n;        /* good samples folded in, saturating at BATT_POWER_READY_SAMPLES */
} batt_power_t;

/* A verdict needs two agreeing evaluations, and the first evaluation that can
   see a rise or a fall is the third sample (it needs a reading two wakes back):
   so a freshly reset inference is blind for this many wakes. The nag stays
   silent until then rather than nag a device that is in fact charging. */
#define BATT_POWER_READY_SAMPLES 4

/* Fold in this wake's reading (mv <= 0 is a failed ADC read: not a sample, and
   nothing moves) and return the latched verdict. The evidence of one evaluation
   is +1 at the top of charge or rising >= RISE since two wakes ago, -1 when
   below the top and not above the reading two wakes ago (level-based: a slow
   discharge from full has no 60 mV step), and 0 otherwise (hold). The verdict
   changes ONLY when two consecutive evaluations agree against it (Review Focus
   4: a reading flapping around 4.18 V must not flap the nag). */
bool battery_policy_on_power(batt_power_t *p, int mv_now);

/* Has the inference seen enough samples to have latched a verdict if there
   was one to latch? False right after a reset. */
bool battery_policy_power_ready(const batt_power_t *p);

/* The nag threshold the overnight drain suggests: the Charge Me! level, the
   worst of the last `n` overnight drops (percent), and a margin, clamped to 100;
   BATT_NAG_DEFAULT_PCT with no history (n == 0, drops may then be NULL). */
#define BATT_NAG_DEFAULT_PCT 25
#define BATT_NAG_MARGIN_PCT 5
uint8_t battery_policy_suggest_nag_pct(const uint8_t *drops, int n);

/* The last BATT_DRAIN_NIGHTS overnight drops, oldest first; drop[n - 1] is the
   latest. Stored whole as an NVS blob (batt_night.c). */
#define BATT_DRAIN_NIGHTS 7
typedef struct {
    uint8_t n;
    uint8_t drop[BATT_DRAIN_NIGHTS];
} batt_drain_t;

/* Append a night; a full history forgets its oldest. */
void battery_policy_drain_push(batt_drain_t *h, uint8_t drop);

#ifdef __cplusplus
}
#endif
