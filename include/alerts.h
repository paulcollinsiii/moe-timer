#pragma once
#include <stdbool.h>
#include <stdint.h>

#include "alarm_ring.h" /* alarm_ring_result_t */

/* Audible alert engine: one engine for every alarm (expiry, break start,
   bed time, locate) — drains the press latch so only presses AFTER the
   alarm dismiss it, pulses the NeoPixels, runs the audio pattern on its
   own short task, and polls for dismissal. Alert-class, so it fires
   during quiet hours. Pattern details (colour, audio, length) live in
   alerts.c. */

typedef enum {
    ALERT_EXPIRY = 0, /* red; self-terminates after the configured cycles */
    ALERT_BREAK,      /* cyan; break start — matches the BREAK identity */
    ALERT_BEDTIME,    /* purple; bed time engage while RUNNING or mid-break */
} alert_kind_t;

#ifdef __cplusplus
extern "C" {
#endif

/* Returns true when a button dismissed the alert (vs. audio running out). */
bool alert_run(alert_kind_t kind);

/* What one alarm ring looks and sounds like: the day's volume ramp (alarm_ramp.h)
   and the shared LED settings (led_rgb is 0xRRGGBB). Built by the wake flow,
   read by alert_run_alarm, which copies what it needs. */
typedef struct {
    uint16_t vol_start, vol_max, ramp_s;
    uint32_t led_rgb;
    uint8_t led_pct;
} alarm_look_t;

/* The alarm-clock ring: loops `tone` (a tone_id_t) under the NeoPixels until a
   button or `cap_ms` runs out. The volume and the lights follow `look`'s ramp
   (alarm_ramp.h), counted from the START OF THE RING (not from each play of the
   tone) and independent of the Alert volume: muting alerts does not silence or
   cap the alarm. The lights are look->led_rgb at a brightness from
   alarm_led_level(). Extends the awake failsafe by cap_ms plus a margin first
   (see alerts_set_extend_awake). B returns
   ALARM_RES_SNOOZE and D returns ALARM_RES_DISMISS (D wins when both are
   pressed in the same poll); A and C are taken and dropped, never a
   dismiss. A press made before the call is drained. The ramp and the cap are
   counted in 100 ms polls, not wall time, so they stretch by however long a
   poll takes beyond 100 ms. Takes the captured tone, not the configured one:
   see alarm_ring_due(). */
alarm_ring_result_t alert_run_alarm(int tone, uint32_t cap_ms, const alarm_look_t *look);

/* Install the awake-failsafe extension the locate alarm and the alarm
   ring need. The
   failsafe is an esp_timer handle owned by main.c with no module home, so
   the engine is handed a way to push it out rather than the handle
   itself. The real deadline is the first network window, since that is
   where net_apply dispatches .on_locate; main.c installs earlier, next to
   net_apply_init(), because that is the line where locate first becomes
   reachable at all and it is the easiest place to notice a missing
   install. NULL (also the state before the first install) is legal and
   means "no extension available": the alarm still runs, but the failsafe
   may cut it short. */
void alerts_set_extend_awake(void (*cb)(int seconds));

/* "Help, I lost the timer": beep + red pulse until a button press or
   ~10 min. Runs after WiFi is down (audio/LEDs need the radio quiet).
   Pushes the awake failsafe out first, via the callback above. */
void alert_run_locate(void);

#ifdef __cplusplus
}
#endif
