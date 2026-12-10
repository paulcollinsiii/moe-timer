/* Pure low-battery policy — no ESP dependencies; host-tested. */
#include "battery_policy.h"

#include <stddef.h>

batt_policy_t battery_policy_evaluate(int pct, bool currently_locked) {
    int lock_below = currently_locked ? BATT_WARN_PCT : BATT_LOCK_PCT; /* hysteresis */
    if (pct <= lock_below)
        return BATT_LOCK;
    if (pct <= BATT_WARN_PCT)
        return BATT_WARN;
    return BATT_OK;
}

bool battery_policy_on_power(batt_power_t *p, int mv_now) {
    if (mv_now <= 0)
        return p->on != 0;
    /* The reference is the reading two wakes ago; with none yet (0) only the
       top-of-charge level can speak. */
    const int ref = p->mv_old;
    int ev = 0;
    if (mv_now >= BATT_ON_POWER_TOP_MV || (ref != 0 && mv_now - ref >= BATT_ON_POWER_RISE_MV))
        ev = 1;
    else if (ref != 0 && mv_now <= ref) /* below the top and not rising: level-based, so a slow
                                           discharge from full still unlatches */
        ev = -1;
    /* Two agreeing evaluations in a row flip the verdict; anything else (a
       hold, or a change of mind) only moves the pending evidence. */
    if (ev != 0 && ev == p->last_ev)
        p->on = (ev > 0);
    p->last_ev = (int8_t)ev;
    p->mv_old = p->mv_last;
    p->mv_last = (uint16_t)(mv_now > UINT16_MAX ? UINT16_MAX : mv_now);
    if (p->n < BATT_POWER_READY_SAMPLES)
        p->n++;
    return p->on != 0;
}

bool battery_policy_power_ready(const batt_power_t *p) {
    return p->n >= BATT_POWER_READY_SAMPLES;
}

uint8_t battery_policy_suggest_nag_pct(const uint8_t *drops, int n) {
    if (drops == NULL || n <= 0)
        return BATT_NAG_DEFAULT_PCT;
    int worst = 0;
    for (int i = 0; i < n; i++) {
        if (drops[i] > worst)
            worst = drops[i];
    }
    const int pct = BATT_LOCK_PCT + worst + BATT_NAG_MARGIN_PCT;
    return (uint8_t)(pct > 100 ? 100 : pct);
}

void battery_policy_drain_push(batt_drain_t *h, uint8_t drop) {
    if (h->n > BATT_DRAIN_NIGHTS) /* a corrupt blob: start over */
        h->n = 0;
    if (h->n == BATT_DRAIN_NIGHTS) {
        for (int i = 1; i < BATT_DRAIN_NIGHTS; i++)
            h->drop[i - 1] = h->drop[i];
        h->n--;
    }
    h->drop[h->n++] = drop;
}
