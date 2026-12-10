#include <string.h>
#include <unity.h>

/* Single-TU compilation: alarm_card_store() / alarm_card_load() run over the
   real nvs_config.c and the mock NVS. */
#include "../../main/alarm_card.c"
#include "../../main/nvs_config.c"
#include "mock_hal_nvs.c"
#include "mock_hal_time.c"

void setUp(void) {
    mock_nvs_reset();
}
void tearDown(void) {}

void test_card_parse_full(void) {
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_parse(
        "{\"title\":\"Good morning!\",\"lines\":[\"School bus 7:40\",\"Piano at 4\",\"Bins out tonight\"],"
        "\"icon\":\"rainy\",\"temp\":\"12C\"}",
        1000, &c));
    TEST_ASSERT_EQUAL_STRING("Good morning!", c.title);
    TEST_ASSERT_EQUAL_UINT8(3, c.n_lines);
    TEST_ASSERT_EQUAL_STRING("School bus 7:40", c.lines[0]);
    TEST_ASSERT_EQUAL_STRING("Piano at 4", c.lines[1]);
    TEST_ASSERT_EQUAL_STRING("Bins out tonight", c.lines[2]);
    TEST_ASSERT_EQUAL_INT(WX_RAIN, c.icon);
    TEST_ASSERT_EQUAL_STRING("12C", c.temp);
    TEST_ASSERT_EQUAL_UINT32(1000, c.received);
}

void test_card_extra_lines_dropped(void) {
    alarm_card_t c;
    TEST_ASSERT_TRUE(
        alarm_card_parse("{\"title\":\"T\",\"lines\":[\"1\",\"2\",\"3\",\"4\",\"5\",\"6\",\"7\"]}", 5, &c));
    TEST_ASSERT_EQUAL_UINT8(5, c.n_lines);
    TEST_ASSERT_EQUAL_STRING("5", c.lines[4]);
}

void test_card_long_text_clipped_not_overrun(void) {
    alarm_card_t c;
    /* 40-char title, 40-char line, 20-char temp: all cut to their slots and
       NUL-terminated. */
    TEST_ASSERT_TRUE(
        alarm_card_parse("{\"title\":\"0123456789012345678901234567890123456789\","
                         "\"lines\":[\"abcdefghijabcdefghijabcdefghijabcdefghij\"],"
                         "\"temp\":\"12345678901234567890\"}",
                         1, &c));
    TEST_ASSERT_EQUAL_size_t(24, strlen(c.title));
    TEST_ASSERT_EQUAL_size_t(28, strlen(c.lines[0]));
    TEST_ASSERT_EQUAL_size_t(7, strlen(c.temp));
}

void test_card_clip_never_splits_a_utf8_character(void) {
    alarm_card_t c;
    /* 27 ASCII bytes then a 2-byte character: byte 28 would cut it in half. */
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\",\"lines\":[\"abcdefghijabcdefghijabcdefg\xc3\xa9z\"]}", 1, &c));
    TEST_ASSERT_EQUAL_size_t(27, strlen(c.lines[0]));
}

void test_card_unknown_icon_none(void) {
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\",\"icon\":\"tornado\"}", 1, &c));
    TEST_ASSERT_EQUAL_INT(WX_NONE, c.icon);
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\"}", 1, &c)); /* no icon at all */
    TEST_ASSERT_EQUAL_INT(WX_NONE, c.icon);
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\",\"icon\":7}", 1, &c)); /* not a string */
    TEST_ASSERT_EQUAL_INT(WX_NONE, c.icon);
}

static wx_icon_t icon_of(const char *state) {
    char json[96];
    snprintf(json, sizeof json, "{\"title\":\"T\",\"icon\":\"%s\"}", state);
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_parse(json, 1, &c));
    return c.icon;
}

void test_card_condition_mapping(void) {
    TEST_ASSERT_EQUAL_INT(WX_CLEAR, icon_of("sunny"));
    TEST_ASSERT_EQUAL_INT(WX_CLEAR, icon_of("clear-night"));
    TEST_ASSERT_EQUAL_INT(WX_PARTLY, icon_of("partlycloudy"));
    TEST_ASSERT_EQUAL_INT(WX_CLOUDY, icon_of("cloudy"));
    TEST_ASSERT_EQUAL_INT(WX_RAIN, icon_of("rainy"));
    TEST_ASSERT_EQUAL_INT(WX_RAIN, icon_of("pouring"));
    TEST_ASSERT_EQUAL_INT(WX_SNOW, icon_of("snowy"));
    TEST_ASSERT_EQUAL_INT(WX_SNOW, icon_of("snowy-rainy"));
    TEST_ASSERT_EQUAL_INT(WX_SNOW, icon_of("hail"));
    TEST_ASSERT_EQUAL_INT(WX_STORM, icon_of("lightning"));
    TEST_ASSERT_EQUAL_INT(WX_STORM, icon_of("lightning-rainy"));
    TEST_ASSERT_EQUAL_INT(WX_STORM, icon_of("exceptional"));
    TEST_ASSERT_EQUAL_INT(WX_FOG, icon_of("fog"));
    TEST_ASSERT_EQUAL_INT(WX_WIND, icon_of("windy"));
    TEST_ASSERT_EQUAL_INT(WX_WIND, icon_of("windy-variant"));
    TEST_ASSERT_EQUAL_INT(WX_NONE, icon_of("SUNNY")); /* HA's states are lower case */
    TEST_ASSERT_EQUAL_INT(WX_NONE, icon_of(""));
}

void test_card_parse_rejects_what_is_not_a_card(void) {
    alarm_card_t c;
    TEST_ASSERT_FALSE(alarm_card_parse("not json", 1, &c));
    TEST_ASSERT_FALSE(alarm_card_parse("[]", 1, &c));
    TEST_ASSERT_FALSE(alarm_card_parse("{}", 1, &c)); /* nothing to show */
    TEST_ASSERT_FALSE(alarm_card_parse("{\"title\":\"\",\"lines\":[],\"icon\":\"sunny\"}", 1, &c)); /* icon alone */
    TEST_ASSERT_FALSE(alarm_card_parse(NULL, 1, &c));
}

void test_card_parse_skips_non_string_lines(void) {
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_parse("{\"lines\":[\"a\",7,null,\"b\"]}", 1, &c)); /* lines alone is a card */
    TEST_ASSERT_EQUAL_UINT8(2, c.n_lines);
    TEST_ASSERT_EQUAL_STRING("b", c.lines[1]);
    TEST_ASSERT_EQUAL_STRING("", c.title);
}

void test_card_stale_before_window(void) {
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\"}", 5000, &c));
    TEST_ASSERT_TRUE(alarm_card_fresh(&c, 5000));  /* received in the window's first second */
    TEST_ASSERT_TRUE(alarm_card_fresh(&c, 4000));  /* received after it opened */
    TEST_ASSERT_FALSE(alarm_card_fresh(&c, 5001)); /* the window opened after: yesterday's */
    alarm_card_t none;
    memset(&none, 0, sizeof none);
    TEST_ASSERT_FALSE(alarm_card_fresh(&none, 0)); /* never received */
}

void test_card_fallback_text(void) {
    alarm_card_t c;
    alarm_card_fallback(&c, DAY_WEEKDAY, 150, 3);
    TEST_ASSERT_EQUAL_STRING("Good morning", c.title);
    TEST_ASSERT_EQUAL_UINT8(3, c.n_lines);
    TEST_ASSERT_EQUAL_STRING("Weekday", c.lines[0]);
    TEST_ASSERT_EQUAL_STRING("Screen time 2 h 30 min", c.lines[1]);
    TEST_ASSERT_EQUAL_STRING("3 chores to do", c.lines[2]);
    TEST_ASSERT_EQUAL_INT(WX_NONE, c.icon);
    TEST_ASSERT_EQUAL_STRING("", c.temp);

    alarm_card_fallback(&c, DAY_HOLIDAY, 45, 1);
    TEST_ASSERT_EQUAL_STRING("Holiday", c.lines[0]);
    TEST_ASSERT_EQUAL_STRING("Screen time 45 min", c.lines[1]);
    TEST_ASSERT_EQUAL_STRING("1 chore to do", c.lines[2]);

    alarm_card_fallback(&c, DAY_WEEKEND, 120, 0); /* no chores: no chores line */
    TEST_ASSERT_EQUAL_UINT8(2, c.n_lines);
    TEST_ASSERT_EQUAL_STRING("Screen time 2 h", c.lines[1]);
    TEST_ASSERT_EQUAL_STRING("", c.lines[2]);
}

void test_card_store_then_load_round_trips(void) {
    alarm_card_t c;
    TEST_ASSERT_FALSE(alarm_card_load(&c)); /* nothing stored */
    TEST_ASSERT_TRUE(alarm_card_store("{\"title\":\"Hi\",\"lines\":[\"x\"],\"icon\":\"fog\",\"temp\":\"3C\"}", 777));
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_EQUAL_STRING("Hi", c.title);
    TEST_ASSERT_EQUAL_INT(WX_FOG, c.icon);
    TEST_ASSERT_EQUAL_UINT32(777, c.received);
}

void test_card_store_refuses_a_bad_card_and_keeps_the_old_one(void) {
    TEST_ASSERT_TRUE(alarm_card_store("{\"title\":\"Old\"}", 10));
    TEST_ASSERT_FALSE(alarm_card_store("garbage", 20));
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_EQUAL_STRING("Old", c.title);
    TEST_ASSERT_EQUAL_UINT32(10, c.received);
}

/* A card is fresh when its CONTENT changed: the same card arriving again (the
   retained one, delivered at every window) keeps its old `received` and costs no
   flash write, so yesterday's card stays stale until HA publishes a new one. */
void test_card_store_of_identical_content_keeps_received_and_skips_the_write(void) {
    const char *json = "{\"title\":\"Hi\",\"lines\":[\"x\"],\"icon\":\"fog\",\"temp\":\"3C\"}";
    TEST_ASSERT_TRUE(alarm_card_store(json, 100));
    TEST_ASSERT_EQUAL_INT(1, mock_nvs_write_count(NVS_KEY_ALARM_CARD));

    TEST_ASSERT_TRUE(alarm_card_store(json, 90000)); /* a day later, the same retained card */
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_EQUAL_UINT32_MESSAGE(100, c.received, "an unchanged card was re-stamped as fresh");
    TEST_ASSERT_EQUAL_INT_MESSAGE(1, mock_nvs_write_count(NVS_KEY_ALARM_CARD), "an unchanged card was rewritten");
}

void test_card_store_of_changed_content_stamps_and_writes(void) {
    TEST_ASSERT_TRUE(alarm_card_store("{\"title\":\"Hi\",\"lines\":[\"x\"]}", 100));
    TEST_ASSERT_TRUE(alarm_card_store("{\"title\":\"Hi\",\"lines\":[\"y\"]}", 200)); /* one line differs */
    alarm_card_t c;
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_EQUAL_STRING("y", c.lines[0]);
    TEST_ASSERT_EQUAL_UINT32(200, c.received);
    TEST_ASSERT_EQUAL_INT(2, mock_nvs_write_count(NVS_KEY_ALARM_CARD));

    TEST_ASSERT_TRUE(alarm_card_store("{\"title\":\"Hi\",\"lines\":[\"y\"],\"icon\":\"fog\"}", 300)); /* icon only */
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_EQUAL_UINT32(300, c.received);
    TEST_ASSERT_EQUAL_INT(3, mock_nvs_write_count(NVS_KEY_ALARM_CARD));
}

void test_card_load_rejects_a_blob_of_another_size_or_shape(void) {
    char junk[16] = "short";
    hal_nvs_write_blob(NVS_KEY_ALARM_CARD, junk, sizeof junk);
    alarm_card_t c;
    TEST_ASSERT_FALSE(alarm_card_load(&c)); /* wrong length: an older layout */

    /* Right length, hostile content: unterminated text, a line count and an
       icon out of range. load() must hand back something drawable. */
    alarm_card_t bad;
    memset(&bad, 'A', sizeof bad);
    hal_nvs_write_blob(NVS_KEY_ALARM_CARD, &bad, sizeof bad);
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_TRUE(strlen(c.title) < sizeof c.title);
    TEST_ASSERT_TRUE(c.n_lines <= ALARM_CARD_LINES);
    TEST_ASSERT_TRUE(c.icon >= WX_NONE && c.icon <= WX_WIND);
    for (unsigned i = 0; i < ALARM_CARD_LINES; i++)
        TEST_ASSERT_TRUE(strlen(c.lines[i]) < sizeof c.lines[i]);
}

void test_the_blob_layout_is_pinned(void) {
    /* An older blob of a different size is refused (above). Pin the size so a
       layout change is a deliberate edit here too. Re-measured: 188 B. */
    TEST_ASSERT_EQUAL_size_t(188, sizeof(alarm_card_t));
}

/* Mutation round: write failures, termination and clamping of a stored card. */
void test_card_store_reports_a_failed_write(void) {
    mock_nvs_fail_writes(1);
    TEST_ASSERT_FALSE(alarm_card_store("{\"title\":\"T\"}", 5));
}

void test_card_load_terminates_the_temperature(void) {
    alarm_card_t bad, c;
    memset(&bad, 'A', sizeof bad);
    hal_nvs_write_blob(NVS_KEY_ALARM_CARD, &bad, sizeof bad);
    TEST_ASSERT_TRUE(alarm_card_load(&c));
    TEST_ASSERT_TRUE(memchr(c.temp, '\0', sizeof c.temp) != NULL);
}

void test_card_load_clamps_an_icon_one_past_the_last(void) {
    alarm_card_t c, out;
    TEST_ASSERT_TRUE(alarm_card_parse("{\"title\":\"T\",\"icon\":\"windy\"}", 5, &c));
    hal_nvs_write_blob(NVS_KEY_ALARM_CARD, &c, sizeof c);
    TEST_ASSERT_TRUE(alarm_card_load(&out));
    TEST_ASSERT_EQUAL_INT(WX_WIND, out.icon);
    c.icon = (wx_icon_t)((unsigned)WX_WIND + 1);
    hal_nvs_write_blob(NVS_KEY_ALARM_CARD, &c, sizeof c);
    TEST_ASSERT_TRUE(alarm_card_load(&out));
    TEST_ASSERT_EQUAL_INT(WX_NONE, out.icon);
}

void test_card_fallback_one_hour(void) {
    alarm_card_t c;
    alarm_card_fallback(&c, DAY_WEEKDAY, 90, 0);
    TEST_ASSERT_EQUAL_STRING("Screen time 1 h 30 min", c.lines[1]);
    alarm_card_fallback(&c, DAY_WEEKDAY, 60, 0);
    TEST_ASSERT_EQUAL_STRING("Screen time 1 h", c.lines[1]);
    alarm_card_fallback(&c, DAY_WEEKDAY, 59, 0);
    TEST_ASSERT_EQUAL_STRING("Screen time 59 min", c.lines[1]);
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_card_store_reports_a_failed_write);
    RUN_TEST(test_card_load_terminates_the_temperature);
    RUN_TEST(test_card_load_clamps_an_icon_one_past_the_last);
    RUN_TEST(test_card_fallback_one_hour);
    RUN_TEST(test_card_parse_full);
    RUN_TEST(test_card_extra_lines_dropped);
    RUN_TEST(test_card_long_text_clipped_not_overrun);
    RUN_TEST(test_card_clip_never_splits_a_utf8_character);
    RUN_TEST(test_card_unknown_icon_none);
    RUN_TEST(test_card_condition_mapping);
    RUN_TEST(test_card_parse_rejects_what_is_not_a_card);
    RUN_TEST(test_card_parse_skips_non_string_lines);
    RUN_TEST(test_card_stale_before_window);
    RUN_TEST(test_card_fallback_text);
    RUN_TEST(test_card_store_then_load_round_trips);
    RUN_TEST(test_card_store_refuses_a_bad_card_and_keeps_the_old_one);
    RUN_TEST(test_card_store_of_identical_content_keeps_received_and_skips_the_write);
    RUN_TEST(test_card_store_of_changed_content_stamps_and_writes);
    RUN_TEST(test_card_load_rejects_a_blob_of_another_size_or_shape);
    RUN_TEST(test_the_blob_layout_is_pinned);
    return UNITY_END();
}
