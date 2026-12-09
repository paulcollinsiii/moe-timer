#include "alarm_ramp.h"

#include "tones.h"

int alarm_ramp_volume(uint16_t start, uint16_t max, uint16_t ramp_s, uint32_t elapsed_ms) {
    const int hi = max > TONES_VOLUME_MAX ? TONES_VOLUME_MAX : (int)max;
    const int lo = start > hi ? hi : (int)start;
    const uint64_t ramp_ms = (uint64_t)ramp_s * 1000u;
    if (ramp_ms == 0 || elapsed_ms >= ramp_ms)
        return hi;
    return lo + (int)((uint64_t)(hi - lo) * elapsed_ms / ramp_ms);
}
