#include "batt_night.h"

#include <string.h>

#include "battery.h" /* battery_percent_from_mv */
#include "hal_time.h"
#include "nvs_config.h"

#ifndef NATIVE
#include "esp_attr.h" /* RTC_DATA_ATTR (the host's esp_compat.h defines it away) */
#endif

static RTC_DATA_ATTR batt_power_t s_power; /* the on-power inference */
static RTC_DATA_ATTR uint8_t s_bed_soc;    /* percent when Bed Time engaged */
static RTC_DATA_ATTR bool s_bed_set;       /* the night is open */
static RTC_DATA_ATTR uint32_t s_bed_at;    /* epoch when it opened */

/* A night is the evening to the morning alarm; anything longer stayed open past
   its morning (alarm off, the day went by) and says nothing about a night. */
#define NIGHT_MAX_SEC (16 * 3600)

void batt_night_sample(int mv) {
    (void)battery_policy_on_power(&s_power, mv);
    /* Any sample on power while the night is open voids it: the charger hid the
       drain, even if the verdict has unlatched again by the morning. */
    if (s_power.on)
        s_bed_set = false;
}

bool batt_night_power_ready(void) {
    return battery_policy_power_ready(&s_power);
}

uint8_t batt_night_soc(void) {
    if (s_power.mv_last == 0)
        return 100;
    return (uint8_t)battery_percent_from_mv(s_power.mv_last);
}

bool batt_night_on_power(void) {
    return s_power.on != 0;
}

void batt_night_bed(void) {
    if (s_power.mv_last == 0)
        return; /* no reading yet: no night */
    s_bed_soc = (uint8_t)battery_percent_from_mv(s_power.mv_last);
    s_bed_at = (uint32_t)hal_time_now();
    s_bed_set = true;
}

bool batt_night_history(batt_drain_t *out) {
    memset(out, 0, sizeof *out);
    size_t len = sizeof *out;
    if (nvs_config_get_alarm_drain(out, &len) != ESP_OK || len != sizeof *out || out->n == 0 ||
        out->n > BATT_DRAIN_NIGHTS) {
        memset(out, 0, sizeof *out);
        return false;
    }
    return true;
}

void batt_night_alarm(void) {
    if (!s_bed_set)
        return;
    s_bed_set = false;
    /* No on-power / no-reading guard here: batt_night_sample voids an open night
       the moment the verdict is on, and batt_night_bed never opens one without a
       reading. */
    const int64_t span = (int64_t)hal_time_now() - (int64_t)s_bed_at;
    if (span < 0 || span > NIGHT_MAX_SEC)
        return;
    const int soc = battery_percent_from_mv(s_power.mv_last);
    if (soc > s_bed_soc)
        return;
    batt_drain_t h;
    (void)batt_night_history(&h);
    battery_policy_drain_push(&h, (uint8_t)(s_bed_soc - soc));
    (void)nvs_config_set_alarm_drain(&h, sizeof h);
}
