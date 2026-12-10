#include "alarm_ramp.h"

#include <math.h>

#include "tones.h"

int alarm_ramp_volume(uint16_t start, uint16_t max, uint16_t ramp_s, uint32_t elapsed_ms) {
    const int hi = max > TONES_VOLUME_MAX ? TONES_VOLUME_MAX : (int)max;
    const int lo = start > hi ? hi : (int)start;
    const uint64_t ramp_ms = (uint64_t)ramp_s * 1000u;
    if (ramp_ms == 0 || elapsed_ms >= ramp_ms)
        return hi;
    return lo + (int)((uint64_t)(hi - lo) * elapsed_ms / ramp_ms);
}

#define LED_BREATH_FLOOR_PCT 30 /* the dimmest the breath gets, of its own top */
#define LED_ENV_MIN_PCT 25      /* the breath's top never starts below this share of the setting */

uint8_t alarm_led_level(uint16_t start, uint16_t max, uint16_t ramp_s, uint32_t elapsed_ms, uint8_t peak_pct,
                        uint32_t breath_period_ms) {
    const unsigned peak = peak_pct > 100 ? 100u : peak_pct;
    /* The envelope: the volume's share of its max, so the lights climb with the
       sound. It is the breath's TOP, never the whole level: the breath runs from
       the first moment, and the floor keeps a quiet start (start 20 of max 150
       is 13 %) from leaving it too dim to see. */
    const int hi = max > TONES_VOLUME_MAX ? TONES_VOLUME_MAX : (int)max;
    float env = 1.0f; /* a mute alarm (max 0) shows its lights at once */
    if (hi != 0)
        env = (float)alarm_ramp_volume(start, max, ramp_s, elapsed_ms) / (float)hi;
    if (env < (float)LED_ENV_MIN_PCT / 100.0f)
        env = (float)LED_ENV_MIN_PCT / 100.0f;
    const float top = (float)peak * env;
    if (breath_period_ms == 0)
        return (uint8_t)(top + 0.5f);
    const uint32_t t = elapsed_ms % breath_period_ms;
    const float raised = 0.5f * (1.0f + cosf(6.283185307f * (float)t / (float)breath_period_ms)); /* 1 -> 0 -> 1 */
    const float k = (float)LED_BREATH_FLOOR_PCT + (float)(100 - LED_BREATH_FLOOR_PCT) * raised;
    return (uint8_t)(top * k / 100.0f + 0.5f);
}
