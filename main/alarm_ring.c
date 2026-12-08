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

bool alarm_ring_due(alarm_rtc_t *st, time_t now, uint32_t next_alarm, const alarm_day_cfg_t *day) {
    if (st->phase == ALARM_PH_SNOOZED)
        return now >= (time_t)st->ring_at;
    if (next_alarm == 0 || next_alarm == st->last_handled_wall)
        return false;
    if (now < (time_t)next_alarm || now >= (time_t)next_alarm + ALARM_FIRE_GRACE_SEC)
        return false;
    st->alarm_wall = next_alarm;
    st->tone = day->tone;
    st->art = day->art;
    st->timeouts = 0;
    return true;
}

static void mark_handled(alarm_rtc_t *st) {
    st->last_handled_wall = st->alarm_wall;
    st->phase = ALARM_PH_IDLE;
    st->timeouts = 0;
    st->ring_at = 0;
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
            snooze(st, c, now);
            return ALARM_OUT_SNOOZED;
    }
}

void alarm_ring_dismiss_snoozed(alarm_rtc_t *st) {
    mark_handled(st);
}

uint32_t alarm_ring_wake_wall(const alarm_rtc_t *st, uint32_t next_alarm) {
    if (st->phase == ALARM_PH_SNOOZED)
        return st->ring_at;
    if (next_alarm == st->last_handled_wall)
        return 0;
    return next_alarm;
}

bool alarm_ring_consumed_override(const alarm_rtc_t *st, const alarm_cfg_t *c) {
    return c->override_wall != 0 && c->override_wall == st->alarm_wall;
}
