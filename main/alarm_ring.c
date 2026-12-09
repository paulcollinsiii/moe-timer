#include "alarm_ring.h"

#include <string.h>

void alarm_ring_guard(alarm_rtc_t *st) {
    if (st->version != ALARM_RTC_VERSION) {
        memset(st, 0, sizeof *st);
        st->version = ALARM_RTC_VERSION;
    }
}

time_t alarm_ring_sched_from(const alarm_rtc_t *st, time_t now) {
    time_t from = now > ALARM_FIRE_GRACE_SEC ? now - ALARM_FIRE_GRACE_SEC : 0;
    if (st->last_handled_wall != 0 && (time_t)st->last_handled_wall >= from)
        from = (time_t)st->last_handled_wall + 1;
    return from;
}

static void mark_handled(alarm_rtc_t *st) {
    st->last_handled_wall = st->alarm_wall;
    st->phase = ALARM_PH_IDLE;
    st->timeouts = 0;
    st->ring_at = 0;
}

bool alarm_ring_due(alarm_rtc_t *st, time_t now, uint32_t next_alarm, const alarm_day_cfg_t *day,
                    uint32_t *missed_wall) {
    if (missed_wall)
        *missed_wall = 0;
    if (st->phase == ALARM_PH_SNOOZED) {
        bool superseded = next_alarm != 0 && next_alarm != st->alarm_wall && next_alarm != st->last_handled_wall &&
                          now >= (time_t)next_alarm && now < (time_t)next_alarm + ALARM_FIRE_GRACE_SEC;
        bool too_late = now >= (time_t)st->ring_at + ALARM_FIRE_GRACE_SEC;
        if (!superseded && !too_late)
            return now >= (time_t)st->ring_at;
        /* Silent miss of the snoozed instance, then judge next_alarm as IDLE. */
        if (missed_wall)
            *missed_wall = st->alarm_wall;
        mark_handled(st);
    }
    if (next_alarm == 0 || next_alarm == st->last_handled_wall)
        return false;
    if (now < (time_t)next_alarm || now >= (time_t)next_alarm + ALARM_FIRE_GRACE_SEC)
        return false;
    st->alarm_wall = next_alarm;
    st->tone = day->tone;
    st->vol_start = day->vol_start;
    st->vol_max = day->vol_max;
    st->ramp_s = day->ramp_s;
    st->timeouts = 0;
    /* A new instance: the last one's card is over, and it has not paused a
       timer yet (the wake sets that, after this returns). */
    st->card_until = 0;
    st->timer_interrupted = 0;
    return true;
}

static void snooze(alarm_rtc_t *st, const alarm_cfg_t *c, time_t now) {
    st->phase = ALARM_PH_SNOOZED;
    st->ring_at = (uint32_t)now + (uint32_t)c->snooze_min * 60u;
}

alarm_outcome_t alarm_ring_after(alarm_rtc_t *st, const alarm_cfg_t *c, time_t now, alarm_ring_result_t r) {
    switch (r) {
        case ALARM_RES_DISMISS:
            mark_handled(st);
            return ALARM_OUT_DISMISSED;
        case ALARM_RES_TIMEOUT:
            if (st->timeouts >= c->rerings) {
                mark_handled(st);
                return ALARM_OUT_MISSED;
            }
            st->timeouts++;
            snooze(st, c, now);
            return ALARM_OUT_SNOOZED;
        case ALARM_RES_SNOOZE:
        default:
            st->timeouts = 0; /* a press: rerings counts consecutive unattended rings */
            snooze(st, c, now);
            return ALARM_OUT_SNOOZED;
    }
}

void alarm_ring_dismiss_snoozed(alarm_rtc_t *st) {
    mark_handled(st);
}

uint32_t alarm_ring_wake_wall(const alarm_rtc_t *st, uint32_t next_alarm) {
    if (st->phase == ALARM_PH_SNOOZED) {
        if (next_alarm != 0 && next_alarm != st->alarm_wall && next_alarm < st->ring_at)
            return next_alarm;
        return st->ring_at;
    }
    if (next_alarm == st->last_handled_wall)
        return 0;
    return next_alarm;
}

/* The alarm's own wake: wake_wall, or the lead ahead of it. */
static uint32_t alarm_plan_wall(const alarm_rtc_t *st, uint32_t wake_wall, uint16_t lead_min, time_t now) {
    if (wake_wall == 0 || lead_min == 0 || st->phase != ALARM_PH_IDLE || st->prealarm_wall == wake_wall)
        return wake_wall;
    const int64_t lead_wall = (int64_t)wake_wall - (int64_t)lead_min * 60;
    return lead_wall > (int64_t)now ? (uint32_t)lead_wall : wake_wall;
}

uint32_t alarm_ring_plan_wall(const alarm_rtc_t *st, uint32_t wake_wall, uint16_t lead_min, time_t now) {
    const uint32_t wall = alarm_plan_wall(st, wake_wall, lead_min, now);
    if (!alarm_ring_card_up(st, now))
        return wall;
    return wall == 0 || st->card_until < wall ? st->card_until : wall;
}

void alarm_ring_card_arm(alarm_rtc_t *st, time_t now, uint16_t card_min) {
    st->card_until = card_min == 0 ? 0 : (uint32_t)now + (uint32_t)card_min * 60u;
}

bool alarm_ring_card_up(const alarm_rtc_t *st, time_t now) {
    return st->card_until != 0 && (int64_t)now < (int64_t)st->card_until;
}

bool alarm_prewake_due(const alarm_rtc_t *st, uint32_t next_alarm, uint16_t lead_min, time_t now) {
    if (next_alarm == 0 || lead_min == 0 || st->phase != ALARM_PH_IDLE || st->prealarm_wall == next_alarm)
        return false;
    if ((int64_t)now < (int64_t)next_alarm - (int64_t)lead_min * 60)
        return false;
    return (int64_t)next_alarm - (int64_t)now >= ALARM_PREWAKE_MIN_WINDOW_SEC;
}

bool alarm_ring_consumed_override(const alarm_rtc_t *st, const alarm_cfg_t *c) {
    return c->override_wall != 0 && c->override_wall == st->alarm_wall;
}
