#pragma once

#include <stdbool.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* Status pixels on the board. Public because it is the bound on every
   `idx` below (out-of-range indices are dropped, silently) and because
   callers that paint the WHOLE strip rather than one pixel — the chore
   checklist, status_led.h — have to size themselves by it. */
#define NEOPIXEL_COUNT 4

/* Must be called on every boot/wake before any other peripheral code.
   Ensures GPIO 21 (power gate) is HIGH (off), then starts the LED task:
   the single owner of the RMT channel AND the power gate. Every call
   below posts a message to that task — two tasks flushing the channel
   concurrently deadlock rmt_tx_wait_all_done (found the hard way in
   bring-up), so nothing else may ever transmit. */
void neopixel_init(void);

/* Post: everything off, gate HIGH. Fire-and-forget — for mid-wake clears
   (e.g. wiping the binary countdown before a state repaint). */
void neopixel_stop(void);

/* Blocking stop for sleep entry: posts a STOP and waits (up to timeout_ms)
   for the LED task to confirm the pixels are dark and the gate is HIGH —
   never sleep with it LOW, the deep-sleep hold would keep the LEDs powered
   all night. On timeout (wedged task) the gate GPIO is forced HIGH
   directly WITHOUT touching the RMT channel, so this is safe from any
   context including the awake-failsafe's esp_timer task. */
void neopixel_stop_sync(uint32_t timeout_ms);

/* Library configuration, injected from main so the module stays clock- and
   Kconfig-agnostic. */
void neopixel_set_quiet_cb(bool (*is_quiet)(void));
void neopixel_set_status_brightness(uint8_t pct); /* 0-100 scale; every non-pulse paint */

/* STATUS class — silently no-ops while the quiet callback returns true;
   colours are scaled by the status brightness. */
void neopixel_status_pixel(int idx, uint8_t r, uint8_t g, uint8_t b);
/* 4-bit binary display: pixel 0 = bit3 (the MSB) ... pixel 3 = bit0.

   WHICH PUTS THE MSB ON THE RIGHT OF THE PANEL, AND THAT IS CORRECT —
   CONFIRMED ON HARDWARE 2026-09-22 BY THE PERSON WHO READS IT. Do not
   "fix" it. The strip runs OPPOSITE the buttons: pixel 0 sits over button
   D, which is the RIGHTMOST button (BTN_X0 17, BTN_PITCH 74 put A at the
   left edge and D at the right), and pixel 3 sits over button A on the
   left. So bit3 lands on the right-hand pixel and the countdown reads
   right-to-left across the glass — which looks backwards if you assume
   pixel 0 is leftmost, and is what the owner looked at and called right.

   This line used to say "pixel 0 (over button A)". It named the wrong
   button while describing behaviour that was correct, and it was the only
   support anywhere in the tree for the guess that pixel i sits over button
   i — a guess that did put the CHORE strip's rows on the wrong buttons
   (see main/status_led.c's k_chore_pixel, corrected the same day). The
   button is now right, and the presentation is recorded as verified
   rather than left to look like a defect somebody should tidy up. */
void neopixel_status_binary4(uint8_t value, uint8_t r, uint8_t g, uint8_t b);
/* THE ONE BIT-TO-PIXEL MAPPING, as a pure predicate: is driver pixel `idx`
   (0..3) lit when the 4-bit `value` is displayed? Pixel 0 = bit3 ... pixel 3 =
   bit0, i.e. the least significant bit on the physically LEFTMOST pixel — the
   convention above, verified on hardware. neopixel.c's binary4 post draws with
   it, and so does status_led_swap_count_for() (Button C's count display, which
   needs the same picture in HIGHPRI class and as a host-testable function), so
   there is exactly one place the shift lives. Do not "fix" it. */
static inline bool neopixel_binary4_pixel_lit(int idx, uint8_t value) {
    return idx >= 0 && idx < 4 && ((value >> (3 - idx)) & 1u) != 0;
}

/* HIGHPRI class — ignores quiet hours, and ONLY quiet hours: the status
   brightness still applies, because that is the user's dimmer rather than a
   schedule. For a paint whose absence would leave a deliberate press with no
   feedback at all (the chore checklist's strip, design §2.5) or which
   accompanies an audible alarm. */
void neopixel_highpri_pixel(int idx, uint8_t r, uint8_t g, uint8_t b);
/* Slow pulse on all pixels, run inside the LED task. begin/end are posts:
   end clears every pixel and drops the gate (callers re-light what they
   need afterwards). */
void neopixel_alert_pulse_begin(uint8_t r, uint8_t g, uint8_t b);
void neopixel_alert_pulse_end(void);
/* While a pulse runs: stop the triangle and hold every pixel at `pct` percent
   (0-100) of the pulse colour. Re-post to change it (a post, so the LED task
   still owns the channel and the gate). The caller shapes the brightness over
   time, as the alarm ring's ramp and breath do; a pulse that is never given a
   level keeps its triangle. begin resets it. */
void neopixel_alert_pulse_level(uint8_t pct);

#ifdef __cplusplus
}
#endif
