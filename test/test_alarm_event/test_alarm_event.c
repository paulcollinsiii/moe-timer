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

void test_consume_drops_the_oldest_n(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1, 9);
    alarm_event_push(&q, ALARM_EVT_RINGING, 2, 9);
    alarm_event_push(&q, ALARM_EVT_SNOOZED, 3, 9);
    alarm_event_consume(&q, 2);
    TEST_ASSERT_EQUAL_UINT8(1, q.n);
    TEST_ASSERT_EQUAL_UINT8(ALARM_EVT_SNOOZED, q.ev[0].kind);
    alarm_event_consume(&q, 7); /* more than queued: empties, no underflow */
    TEST_ASSERT_EQUAL_UINT8(0, q.n);
}

void test_flush_due_only_for_a_fresh_newest_event(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000));
    alarm_event_push(&q, ALARM_EVT_DISMISSED, 1000, 900);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1000));
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 1000 + ALARM_EVT_FLUSH_FRESH_SEC - 1));
    /* A window that keeps failing must not be retried by every minute wake. */
    TEST_ASSERT_FALSE(alarm_event_flush_due(&q, 1000 + ALARM_EVT_FLUSH_FRESH_SEC));
}

void test_flush_due_follows_the_newest_not_the_oldest(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_PRE_ALARM, 1000, 5000);
    alarm_event_push(&q, ALARM_EVT_RINGING, 5000, 5000);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 5100));
}

void test_flush_due_tolerates_a_clock_step_back(void) {
    alarm_evt_queue_t q;
    memset(&q, 0, sizeof q);
    alarm_event_push(&q, ALARM_EVT_MISSED, 5000, 4000);
    TEST_ASSERT_TRUE(alarm_event_flush_due(&q, 100)); /* the event lies ahead of now */
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_names_are_the_five_states);
    RUN_TEST(test_push_keeps_order_oldest_first);
    RUN_TEST(test_event_queue_drops_oldest_when_full);
    RUN_TEST(test_consume_drops_the_oldest_n);
    RUN_TEST(test_flush_due_only_for_a_fresh_newest_event);
    RUN_TEST(test_flush_due_follows_the_newest_not_the_oldest);
    RUN_TEST(test_flush_due_tolerates_a_clock_step_back);
    return UNITY_END();
}
