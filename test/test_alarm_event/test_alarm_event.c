#include <stdlib.h>
#include <string.h>
#include <unity.h>

#include "../../main/alarm_event.c"

void setUp(void) {}
void tearDown(void) {}

void test_names_are_the_five_states(void) {
    TEST_ASSERT_EQUAL_STRING("pre_alarm", alarm_event_name(ALARM_EVT_PRE_ALARM));
    TEST_ASSERT_EQUAL_STRING("ringing", alarm_event_name(ALARM_EVT_RINGING));
    TEST_ASSERT_EQUAL_STRING("snoozed", alarm_event_name(ALARM_EVT_SNOOZED));
    TEST_ASSERT_EQUAL_STRING("dismissed", alarm_event_name(ALARM_EVT_DISMISSED));
    TEST_ASSERT_EQUAL_STRING("missed", alarm_event_name(ALARM_EVT_MISSED));
    TEST_ASSERT_EQUAL_STRING("charge_nag", alarm_event_name(ALARM_EVT_CHARGE_NAG));
    TEST_ASSERT_NULL(alarm_event_name(ALARM_EVT_COUNT));
    TEST_ASSERT_NULL(alarm_event_name((alarm_evt_kind_t)-1));
}

void test_push_keeps_order_oldest_first(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 100, 700);
    alarm_event_push(&q, ALARM_EVT_RINGING, 160, 700);
    TEST_ASSERT_EQUAL_UINT8(2, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_PRE_ALARM, q.ev[0].kind);
    TEST_ASSERT_EQUAL_UINT32(100, q.ev[0].at);
    TEST_ASSERT_EQUAL_UINT32(700, q.ev[0].alarm);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_RINGING, q.ev[1].kind);
}

void test_event_queue_drops_oldest_when_full(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    for (uint32_t i = 0; i < ALARM_EVT_QUEUE_DEPTH + 2; i++)
        alarm_event_push(&q, ALARM_EVT_RINGING, 100 + i, 700);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_QUEUE_DEPTH, q.n);
    /* 6 pushed into 4 slots: the two oldest (100, 101) are gone. */
    TEST_ASSERT_EQUAL_UINT32(102, q.ev[0].at);
    TEST_ASSERT_EQUAL_UINT32(105, q.ev[ALARM_EVT_QUEUE_DEPTH - 1].at);
}

/* The sent entries are matched by (at, kind), so what a window published is
   dropped even when the queue changed under it. */
void test_consume_sent_drops_the_leading_entries_that_were_sent(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1, 9);
    alarm_event_push(&q, ALARM_EVT_RINGING, 2, 9);
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 3, 9);
    const alarm_evt_queue_t snap = q;
    alarm_event_consume_sent(&q, snap.ev, 2);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_SNOOZED, q.ev[0].kind);
    alarm_event_consume_sent(&q, snap.ev, 0); /* nothing reached the broker */
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    alarm_event_consume_sent(&q, snap.ev, 7); /* more than the snapshot holds is clamped: no overread */
    TEST_ASSERT_EQUAL_UINT8(0, q.n);
}

/* An event pushed between the snapshot and the consume is not dropped. */
void test_consume_sent_keeps_an_event_pushed_after_the_snapshot(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1, 9);
    alarm_event_push(&q, ALARM_EVT_RINGING, 2, 9);
    const alarm_evt_queue_t snap = q;
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 3, 9);
    alarm_event_consume_sent(&q, snap.ev, snap.n);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_SNOOZED, q.ev[0].kind);
}

/* Full queue: the push after the snapshot dropped the OLDEST sent entry, so a
   count would take an unsent one with it. */
void test_consume_sent_survives_a_drop_oldest_between_snapshot_and_consume(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    for (uint32_t i = 1; i <= ALARM_EVT_QUEUE_DEPTH; i++)
        alarm_event_push(&q, ALARM_EVT_RINGING, i, 9);
    const alarm_evt_queue_t snap = q;              /* at = 1..4 */
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 5, 9); /* drops at=1: now 2,3,4,5 */
    alarm_event_consume_sent(&q, snap.ev, snap.n); /* all four were sent */
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT32(5, q.ev[0].at);
}

/* A partial drain (the broker dropped mid-way) leaves the unsent ones. */
void test_consume_sent_stops_at_the_first_unsent_entry(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1, 9);
    alarm_event_push(&q, ALARM_EVT_RINGING, 2, 9);
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 3, 9);
    const alarm_evt_queue_t snap = q;
    alarm_event_consume_sent(&q, snap.ev, 1);
    TEST_ASSERT_EQUAL_UINT8(2, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_RINGING, q.ev[0].kind);
}

void test_flush_due_only_for_a_fresh_newest_event(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000, 0));
    alarm_event_push(&q, ALARM_EVT_DISMISSED, 1000, 900);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1000, 0));
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1000 + ALARM_EVT_FLUSH_FRESH_SEC - 1, 0));
    /* A window that keeps failing must not be retried by every minute wake. */
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000 + ALARM_EVT_FLUSH_FRESH_SEC, 0));
}

void test_flush_due_follows_the_newest_not_the_oldest(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1000, 5000);
    alarm_event_push(&q, ALARM_EVT_RINGING, 5000, 5000);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 5100, 0));
}

/* |now - newest|: a clock stepped back must not extend freshness forever. */
void test_flush_due_does_not_trust_a_newest_event_far_ahead_of_the_clock(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_MISSED, 5000, 4000);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 5000 - ALARM_EVT_FLUSH_FRESH_SEC + 1, 0));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 5000 - ALARM_EVT_FLUSH_FRESH_SEC, 0));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 100, 0));
}

/* The previous window failed (the join-failure count the timer keeps): the
   trigger stays off, so a dead WiFi costs no window per minute wake. */
void test_flush_due_is_off_while_the_last_window_failed(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_DISMISSED, 1000, 900);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1000, 0));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000, 1));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000, 5));
}

/* Mutation round: a send is matched by time AND kind, the scans are bounded
   against a corrupt count, and a flush is "fresh" for exactly 10 minutes. */
void test_consume_sent_matches_the_kind_as_well_as_the_time(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 100, 9);
    const alarm_evt_queue_t snap = q;
    alarm_event_push(&q, ALARM_EVT_CHARGE_NAG, 100, 9); /* same second, other kind, not sent */
    alarm_event_consume_sent(&q, snap.ev, snap.n);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_CHARGE_NAG, q.ev[0].kind);
}

void test_consume_sent_matches_the_time_as_well_as_the_kind(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_RINGING, 1, 9);
    const alarm_evt_queue_t snap = q;
    alarm_event_push(&q, ALARM_EVT_RINGING, 2, 9); /* the re-ring, after the snapshot */
    alarm_event_consume_sent(&q, snap.ev, snap.n);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT32(2, q.ev[0].at);
}

void test_consume_sent_never_reads_past_the_snapshot(void) {
    /* exact-size heap block: ASan sees an overread of `sent` */
    alarm_evt_t *sent = malloc(sizeof(alarm_evt_t) * ALARM_EVT_QUEUE_DEPTH);
    for (unsigned i = 0; i < ALARM_EVT_QUEUE_DEPTH; i++)
        sent[i] = (alarm_evt_t){.at = i + 1, .alarm = 9, .kind = ALARM_EVT_RINGING};
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 99, 9); /* matches none: the scan covers all of `sent` */
    alarm_event_consume_sent(&q, sent, 7);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    free(sent);
}

void test_consume_sent_refuses_a_corrupt_queue_count(void) {
    /* an exact-size queue with a count past the depth: the scan must not walk
       off the end of ev[]; the corrupt queue is discarded */
    alarm_evt_queue_t *q = calloc(1, sizeof *q);
    q->n = 255;
    const alarm_evt_t sent[1] = {{.at = 0, .alarm = 0, .kind = 0}}; /* matches every zeroed entry */
    alarm_event_consume_sent(q, sent, 1);
    TEST_ASSERT_EQUAL_UINT8(0, q->n);
    free(q);
}

void test_flush_due_refuses_a_corrupt_count(void) {
    alarm_evt_queue_t *q = calloc(1, sizeof *q);
    q->n = 255;
    TEST_ASSERT_FALSE(alarm_event_flush_due(q, 1000, 0));
    free(q);
}

void test_the_flush_freshness_is_ten_minutes(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_DISMISSED, 1000, 900);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1599, 0));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1600, 0));
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 401, 0));
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 400, 0));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_consume_sent_matches_the_kind_as_well_as_the_time);
    RUN_TEST(test_consume_sent_matches_the_time_as_well_as_the_kind);
    RUN_TEST(test_consume_sent_never_reads_past_the_snapshot);
    RUN_TEST(test_consume_sent_refuses_a_corrupt_queue_count);
    RUN_TEST(test_flush_due_refuses_a_corrupt_count);
    RUN_TEST(test_the_flush_freshness_is_ten_minutes);
    RUN_TEST(test_names_are_the_five_states);
    RUN_TEST(test_push_keeps_order_oldest_first);
    RUN_TEST(test_event_queue_drops_oldest_when_full);
    RUN_TEST(test_consume_sent_drops_the_leading_entries_that_were_sent);
    RUN_TEST(test_consume_sent_keeps_an_event_pushed_after_the_snapshot);
    RUN_TEST(test_consume_sent_survives_a_drop_oldest_between_snapshot_and_consume);
    RUN_TEST(test_consume_sent_stops_at_the_first_unsent_entry);
    RUN_TEST(test_flush_due_only_for_a_fresh_newest_event);
    RUN_TEST(test_flush_due_follows_the_newest_not_the_oldest);
    RUN_TEST(test_flush_due_does_not_trust_a_newest_event_far_ahead_of_the_clock);
    RUN_TEST(test_flush_due_is_off_while_the_last_window_failed);
    return UNITY_END();
}
