#include "alarm_event.h"

#include <stddef.h>

/* Indexed by alarm_evt_kind_t. */
static const char *const NAMES[ALARM_EVT_COUNT] = {"pre_alarm", "ringing", "snoozed", "dismissed", "missed"};

const char *alarm_event_name(alarm_evt_kind_t kind) {
    if ((unsigned)kind >= (unsigned)ALARM_EVT_COUNT)
        return NULL;
    return NAMES[kind];
}

void alarm_event_push(alarm_evt_queue_t *q, alarm_evt_kind_t kind, uint32_t at, uint32_t alarm) {
    if (q->n >= ALARM_EVT_QUEUE_DEPTH) {
        for (unsigned i = 1; i < ALARM_EVT_QUEUE_DEPTH; i++)
            q->ev[i - 1] = q->ev[i];
        q->n = ALARM_EVT_QUEUE_DEPTH - 1;
    }
    q->ev[q->n++] = (alarm_evt_t){.at = at, .alarm = alarm, .kind = (uint8_t)kind};
}

void alarm_event_consume(alarm_evt_queue_t *q, unsigned n) {
    if (n >= q->n) {
        q->n = 0;
        return;
    }
    for (unsigned i = n; i < q->n; i++)
        q->ev[i - n] = q->ev[i];
    q->n = (uint8_t)(q->n - n);
}

bool alarm_event_flush_due(const alarm_evt_queue_t *q, uint32_t now) {
    if (q->n == 0 || q->n > ALARM_EVT_QUEUE_DEPTH)
        return false;
    const uint32_t newest = q->ev[q->n - 1].at;
    return newest >= now || now - newest < ALARM_EVT_FLUSH_FRESH_SEC;
}
