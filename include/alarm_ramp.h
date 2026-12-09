/* Alarm volume ramp (pure C, host-tested): the gain the alarm tone plays at,
 * as a function of how long it has been ringing. */
#ifndef ALARM_RAMP_H
#define ALARM_RAMP_H

#include <stdint.h>

/* Volume percent after `elapsed_ms` of ringing: linear from `start` to `max`
 * over `ramp_s` seconds, then held at max. Clamped to [0, TONES_VOLUME_MAX];
 * a `start` above `max` is clamped to `max` (the ramp never overshoots it);
 * `ramp_s == 0` is `max` from the first note. A ramp longer than the ring
 * cap simply never reaches `max`. */
int alarm_ramp_volume(uint16_t start, uint16_t max, uint16_t ramp_s, uint32_t elapsed_ms);

/* LED brightness, percent of full scale, `elapsed_ms` into the ring. While the
 * volume ramps it is `peak_pct` times the volume's fraction of its max
 * (v / max: 1.0 when start == max or max == 0, so a flat or muted alarm still
 * shows its lights at once). When the ramp is over, or `ramp_s == 0`, it
 * breathes: a raised cosine of `breath_period_ms` between 30 % and 100 % of
 * the peak, beginning at the peak so the hand-over does not jump. A period of
 * 0 holds the peak. `peak_pct` above 100 is clamped. */
uint8_t alarm_led_level(uint16_t start, uint16_t max, uint16_t ramp_s, uint32_t elapsed_ms, uint8_t peak_pct,
                        uint32_t breath_period_ms);

#endif
