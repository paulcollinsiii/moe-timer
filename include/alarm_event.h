/* The alarm's events for Home Assistant, and the small queue that carries them
 * across sleep (pure C, host-tested).
 *
 * An event is made while the device is ringing or about to, and the radio must
 * never overlap sound or LEDs, so it is QUEUED here (RTC-resident: the queue
 * is a member of alarm_rtc_t) and a later network window publishes it. The
 * queue is four deep and drops its OLDEST entry when full: a parent's
 * automation wants the latest word about the alarm, not a backlog.
 *
 * The state names are also the MQTT event entity's `event_types`
 * (stats_json.c builds both from alarm_event_name()), so a name added here
 * reaches HA once STATS_JSON_DISC_SCHEMA_VER moves. */
#ifndef ALARM_EVENT_H
#define ALARM_EVENT_H

#include <stdbool.h>
#include <stdint.h>

/* ALARM_EVT_COUNT is the number of kinds, not a kind. The values are not
   stored anywhere but the RTC queue (versioned with alarm_rtc_t), so the order
   is free to change with an ALARM_RTC_VERSION bump. */
typedef enum {
    ALARM_EVT_PRE_ALARM = 0, /* the pre-alarm window, lead minutes ahead */
    ALARM_EVT_RINGING,       /* a ring began (queued, published after it) */
    ALARM_EVT_SNOOZED,       /* the ring ended in a snooze */
    ALARM_EVT_DISMISSED,     /* dismissed, from the ring or while snoozed */
    ALARM_EVT_MISSED,        /* the unattended re-rings ran out */
    ALARM_EVT_CHARGE_NAG,    /* Bed Time engaged with an alarm armed, the battery low and no power: plug in */
    ALARM_EVT_COUNT
} alarm_evt_kind_t;

#define ALARM_EVT_QUEUE_DEPTH 4

/* A queued event is flushed by the next tick wake only while it is this fresh
   (seconds): a window that fails (no WiFi) would otherwise be retried by every
   minute wake until the queue emptied. A stale event still goes out with any
   window that happens to run; it just does not ask for one. */
#define ALARM_EVT_FLUSH_FRESH_SEC 600u

typedef struct {
    uint32_t at;    /* epoch the event was made */
    uint32_t alarm; /* epoch of the alarm instance it is about */
    uint8_t kind;   /* alarm_evt_kind_t */
} alarm_evt_t;

typedef struct {
    uint8_t n;                             /* queued entries, 0..DEPTH */
    alarm_evt_t ev[ALARM_EVT_QUEUE_DEPTH]; /* ev[0] is the oldest */
} alarm_evt_queue_t;

/* The state string of a kind ("pre_alarm", "ringing", "snoozed", "dismissed",
   "missed", "charge_nag"); NULL for anything out of range. */
const char *alarm_event_name(alarm_evt_kind_t kind);

/* Append; a full queue drops its oldest entry first. */
void alarm_event_push(alarm_evt_queue_t *q, alarm_evt_kind_t kind, uint32_t at, uint32_t alarm);

/* Drop what a window published: `sent` are the n oldest entries of the
   snapshot it published (n clamped to the queue depth). The queue's leading
   entries that match one of them by (at, kind) go; the first that does not
   stays, with everything after it. Matching, not counting: an event pushed
   between the snapshot and this call is kept, and a push that dropped the
   oldest sent entry from a full queue does not take an unsent one with it. */
void alarm_event_consume_sent(alarm_evt_queue_t *q, const alarm_evt_t *sent, unsigned n);

/* Should this wake open a window for the queue? True when the NEWEST entry is
   within ALARM_EVT_FLUSH_FRESH_SEC of `now` either side (a clock stepped back
   must not extend freshness), and the previous window did not fail
   (wifi_failures, the timer's consecutive failed-join count, is 0): a dead
   WiFi costs no window per minute wake. The next successful window of any kind
   flushes the queue. */
bool alarm_event_flush_due(const alarm_evt_queue_t *q, uint32_t now, unsigned wifi_failures);

#endif
