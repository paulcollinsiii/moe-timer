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

#endif
