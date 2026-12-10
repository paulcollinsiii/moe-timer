#include "alarm_event.h"

#include <stddef.h>

/* Indexed by alarm_evt_kind_t. */
static const char *const NAMES[ALARM_EVT_COUNT] = {"pre_alarm", "ringing", "snoozed",
                                                   "dismissed", "missed",  "charge_nag"};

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

static bool was_sent(const alarm_evt_t *e, const alarm_evt_t *sent, unsigned n) {
    for (unsigned i = 0; i < n; i++) {
        if (sent[i].at == e->at && sent[i].kind == e->kind)
            return true;
    }
    return false;
}

void alarm_event_consume_sent(alarm_evt_queue_t *q, const alarm_evt_t *sent, unsigned n) {
    if (q->n > ALARM_EVT_QUEUE_DEPTH) { /* a corrupt count: discard rather than walk off ev[] */
        q->n = 0;
        return;
    }
    if (n > ALARM_EVT_QUEUE_DEPTH)
        n = ALARM_EVT_QUEUE_DEPTH;
    unsigned drop = 0;
    while (drop < q->n && was_sent(&q->ev[drop], sent, n))
        drop++;
    for (unsigned i = drop; i < q->n; i++)
        q->ev[i - drop] = q->ev[i];
    q->n = (uint8_t)(q->n - drop);
}

bool alarm_event_flush_due(const alarm_evt_queue_t *q, uint32_t now, unsigned wifi_failures) {
    if (wifi_failures != 0 || q->n == 0 || q->n > ALARM_EVT_QUEUE_DEPTH)
        return false;
    const uint32_t newest = q->ev[q->n - 1].at;
    const uint32_t gap = newest >= now ? newest - now : now - newest;
    return gap < ALARM_EVT_FLUSH_FRESH_SEC;
}
