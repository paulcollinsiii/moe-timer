#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <unity.h>

/* Single-TU compilation of the real layout math */
#include "../../main/display_layout.c"

void setUp(void) {}
void tearDown(void) {}

/* ---- display_bar_fill_px ---- */

void test_bar_full_when_remaining_equals_allocation(void) {
    TEST_ASSERT_EQUAL_UINT16(280, display_bar_fill_px(3600, 3600));
}

void test_bar_full_when_remaining_exceeds_allocation(void) {
    TEST_ASSERT_EQUAL_UINT16(280, display_bar_fill_px(4000, 3600));
}

void test_bar_zero_when_expired(void) {
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_fill_px(0, 3600));
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_fill_px(-1, 3600));
}

void test_bar_zero_when_allocation_zero(void) {
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_fill_px(60, 0));
}

void test_bar_half_fill(void) {
    /* 1800 / 3600 = 50% -> 140 px */
    TEST_ASSERT_EQUAL_UINT16(140, display_bar_fill_px(1800, 3600));
}

void test_bar_quarter_fill(void) {
    /* 900 / 3600 = 25% -> 70 px */
    TEST_ASSERT_EQUAL_UINT16(70, display_bar_fill_px(900, 3600));
}

void test_bar_just_expired(void) {
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_fill_px(-1, 3600));
}

/* ---- display_format_remaining: HH:MM:SS always ---- */

void test_format_hours_minutes_seconds(void) {
    char buf[64];
    display_format_remaining(buf, sizeof(buf), 3600); /* 1 h */
    TEST_ASSERT_EQUAL_STRING("01:00:00", buf);
    display_format_remaining(buf, sizeof(buf), 7325); /* 2 h 2 min 5 s */
    TEST_ASSERT_EQUAL_STRING("02:02:05", buf);
}

void test_format_minutes_and_seconds(void) {
    char buf[64];
    display_format_remaining(buf, sizeof(buf), 600);
    TEST_ASSERT_EQUAL_STRING("00:10:00", buf);
    display_format_remaining(buf, sizeof(buf), 299);
    TEST_ASSERT_EQUAL_STRING("00:04:59", buf);
    display_format_remaining(buf, sizeof(buf), 145);
    TEST_ASSERT_EQUAL_STRING("00:02:25", buf);
}

void test_format_shows_zero_when_expired(void) {
    char buf[64];
    display_format_remaining(buf, sizeof(buf), 0);
    TEST_ASSERT_EQUAL_STRING("00:00:00", buf);
    display_format_remaining(buf, sizeof(buf), -1);
    TEST_ASSERT_EQUAL_STRING("00:00:00", buf);
}

void test_format_1_min_30_sec(void) {
    char buf[64];
    display_format_remaining(buf, sizeof(buf), 90);
    TEST_ASSERT_EQUAL_STRING("00:01:30", buf);
}

/* ---- display_format_countdown: the break screen's big number ----
   m:ss / mm:ss under an hour, h:mm:ss from an hour, no leading zero on the
   leading unit. Breaks run to CFG_BOUND_BREAK_DUR_HI = 120 min. */

void test_countdown_under_an_hour_is_minutes_and_seconds(void) {
    char buf[16];
    display_format_countdown(buf, sizeof(buf), 700);
    TEST_ASSERT_EQUAL_STRING("11:40", buf);
    display_format_countdown(buf, sizeof(buf), 599);
    TEST_ASSERT_EQUAL_STRING("9:59", buf);
    display_format_countdown(buf, sizeof(buf), 60);
    TEST_ASSERT_EQUAL_STRING("1:00", buf);
    display_format_countdown(buf, sizeof(buf), 5);
    TEST_ASSERT_EQUAL_STRING("0:05", buf);
}

void test_countdown_switches_to_hours_exactly_at_one_hour(void) {
    char buf[16];
    display_format_countdown(buf, sizeof(buf), 3599);
    TEST_ASSERT_EQUAL_STRING("59:59", buf);
    display_format_countdown(buf, sizeof(buf), 3600);
    TEST_ASSERT_EQUAL_STRING("1:00:00", buf);
    display_format_countdown(buf, sizeof(buf), 3661);
    TEST_ASSERT_EQUAL_STRING("1:01:01", buf);
}

void test_countdown_covers_the_longest_break(void) {
    char buf[16];
    display_format_countdown(buf, sizeof(buf), 7199);
    TEST_ASSERT_EQUAL_STRING("1:59:59", buf);
    display_format_countdown(buf, sizeof(buf), 7200); /* 120 min */
    TEST_ASSERT_EQUAL_STRING("2:00:00", buf);
}

void test_countdown_clamps_at_zero_and_truncates_to_the_buffer(void) {
    char buf[16];
    display_format_countdown(buf, sizeof(buf), 0);
    TEST_ASSERT_EQUAL_STRING("0:00", buf);
    display_format_countdown(buf, sizeof(buf), -1);
    TEST_ASSERT_EQUAL_STRING("0:00", buf);
    char small[4];
    display_format_countdown(small, sizeof(small), 7200);
    TEST_ASSERT_EQUAL_STRING("2:0", small);
}

/* display_fb_invert_byte_cols: inverts byte columns [b0..b1] of every row —
   used to build the inverse pass of the ghost-cleaning double partial. */

void test_invert_byte_cols_middle_column(void) {
    uint8_t fb[2][4] = {{0x00, 0xFF, 0xA5, 0x00}, {0x11, 0x22, 0x33, 0x44}};
    display_fb_invert_byte_cols(&fb[0][0], 2, 4, 1, 2);
    TEST_ASSERT_EQUAL_HEX8(0x00, fb[0][0]); /* outside band untouched */
    TEST_ASSERT_EQUAL_HEX8(0x00, fb[0][1]);
    TEST_ASSERT_EQUAL_HEX8(0x5A, fb[0][2]);
    TEST_ASSERT_EQUAL_HEX8(0x00, fb[0][3]);
    TEST_ASSERT_EQUAL_HEX8(0x11, fb[1][0]);
    TEST_ASSERT_EQUAL_HEX8(0xDD, fb[1][1]);
    TEST_ASSERT_EQUAL_HEX8(0xCC, fb[1][2]);
    TEST_ASSERT_EQUAL_HEX8(0x44, fb[1][3]);
}

void test_invert_byte_cols_full_width(void) {
    uint8_t fb[1][2] = {{0x0F, 0xF0}};
    display_fb_invert_byte_cols(&fb[0][0], 1, 2, 0, 1);
    TEST_ASSERT_EQUAL_HEX8(0xF0, fb[0][0]);
    TEST_ASSERT_EQUAL_HEX8(0x0F, fb[0][1]);
}

void test_invert_byte_cols_clamps_out_of_range(void) {
    uint8_t fb[1][2] = {{0xAA, 0xBB}};
    display_fb_invert_byte_cols(&fb[0][0], 1, 2, -3, 7); /* clamps to 0..1 */
    TEST_ASSERT_EQUAL_HEX8(0x55, fb[0][0]);
    TEST_ASSERT_EQUAL_HEX8(0x44, fb[0][1]);
}

/* ---- display_battery_icon_level: 0=empty .. 4=full ---- */

void test_battery_icon_boundaries(void) {
    TEST_ASSERT_EQUAL_INT(0, display_battery_icon_level(0));
    TEST_ASSERT_EQUAL_INT(0, display_battery_icon_level(10));
    TEST_ASSERT_EQUAL_INT(1, display_battery_icon_level(11));
    TEST_ASSERT_EQUAL_INT(1, display_battery_icon_level(35));
    TEST_ASSERT_EQUAL_INT(2, display_battery_icon_level(36));
    TEST_ASSERT_EQUAL_INT(2, display_battery_icon_level(60));
    TEST_ASSERT_EQUAL_INT(3, display_battery_icon_level(61));
    TEST_ASSERT_EQUAL_INT(3, display_battery_icon_level(85));
    TEST_ASSERT_EQUAL_INT(4, display_battery_icon_level(86));
    TEST_ASSERT_EQUAL_INT(4, display_battery_icon_level(100));
}

/* ---- display_button_b_label: B shows the action a press will take ----

   One function, three inputs, exactly one label: the whole decision lives
   here rather than half here and half in the screen builder, because the
   builder has no unit test of its own (only goldens). Every leg below is
   a distinct row of the truth table, including the two "gate says no"
   legs that draw nothing. */

void test_button_b_shows_play_when_idle(void) {
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PLAY, display_button_b_label(TIMER_IDLE, true, false));
}

void test_button_b_shows_play_when_paused(void) {
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PLAY, display_button_b_label(TIMER_PAUSED, true, false));
}

void test_button_b_resumes_a_paused_reloadable_slot(void) {
    /* reload_available is the raw timer_reload_allowed() gate, which is
       true for a PAUSED reloadable slot — but B resumes it, it does not
       reload it. Only EXPIRED offers the reload. */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PLAY, display_button_b_label(TIMER_PAUSED, true, true));
}

void test_button_b_shows_play_on_the_screen_after_a_reload(void) {
    /* The screen painted one press AFTER a Reload. timer_reload() returns
       the slot to IDLE at full duration, and timer_reload_allowed() is
       still true there (not RUNNING, def still reloadable) — so this
       combination is not only reachable, it is what the device shows the
       instant a Reload lands. B must offer PLAY: leaving "Reload" on
       screen would advertise a press that no longer does anything.
       reload_available true does NOT imply EXPIRED; do not delete this as
       a duplicate of test_button_b_shows_play_when_idle. */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PLAY, display_button_b_label(TIMER_IDLE, true, true));
}

void test_button_b_hidden_when_idle_and_start_refused(void) {
    /* Screen Break, slot not break_eligible: a press would do nothing */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_NONE, display_button_b_label(TIMER_IDLE, false, false));
}

void test_button_b_hidden_when_paused_and_start_refused(void) {
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_NONE, display_button_b_label(TIMER_PAUSED, false, true));
}

void test_button_b_shows_pause_when_running(void) {
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PAUSE, display_button_b_label(TIMER_RUNNING, true, false));
}

void test_button_b_pause_is_never_gated(void) {
    /* A RUNNING slot during a break is break_eligible by construction, so
       start_available cannot legitimately be false here — but pausing is
       unconditional, and the label must not depend on the gate. */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_PAUSE, display_button_b_label(TIMER_RUNNING, false, false));
}

void test_button_b_shows_reload_when_expired_and_reloadable(void) {
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_RELOAD, display_button_b_label(TIMER_EXPIRED, true, true));
}

void test_button_b_reload_ignores_the_start_gate(void) {
    /* Reload is not a start: a break refusing to start this slot must not
       hide the reload it would still accept. */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_RELOAD, display_button_b_label(TIMER_EXPIRED, false, true));
}

void test_button_b_hidden_when_expired_and_not_reloadable(void) {
    /* The Screen slot has no def and is never reloadable — a press does
       nothing, so advertising one would mislead. */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_NONE, display_button_b_label(TIMER_EXPIRED, true, false));
}

void test_button_b_hidden_during_break(void) {
    /* Cannot resume early during an enforced break */
    TEST_ASSERT_EQUAL(DISPLAY_BTN_LABEL_NONE, display_button_b_label(TIMER_BREAK, true, true));
}

/* display_fb_invert_dirty_rows: inverts band bytes only in rows where the
   frame differs from the previous frame — so the cleaning flash covers just
   the changed characters, not the whole band. */

void test_invert_dirty_rows_only_touches_changed_rows(void) {
    uint8_t fb[3][4] = {{0x01, 0x02, 0x03, 0x04}, {0x11, 0x22, 0x33, 0x44}, {0xAA, 0xBB, 0xCC, 0xDD}};
    uint8_t prev[3][4] = {{0x01, 0x02, 0x03, 0x04},  /* row 0: identical */
                          {0x11, 0xFF, 0x33, 0x44},  /* row 1: differs in band */
                          {0xAA, 0xBB, 0xCC, 0x00}}; /* row 2: differs OUTSIDE band */
    int dirty = display_fb_invert_dirty_rows(&fb[0][0], &prev[0][0], 3, 4, 1, 2);
    TEST_ASSERT_EQUAL_INT(1, dirty);
    TEST_ASSERT_EQUAL_HEX8(0x02, fb[0][1]); /* clean row untouched */
    TEST_ASSERT_EQUAL_HEX8(0xDD, fb[1][1]); /* dirty row: band bytes inverted */
    TEST_ASSERT_EQUAL_HEX8(0xCC, fb[1][2]);
    TEST_ASSERT_EQUAL_HEX8(0x11, fb[1][0]); /* dirty row: outside band untouched */
    TEST_ASSERT_EQUAL_HEX8(0xBB, fb[2][1]); /* diff outside band = not dirty */
}

void test_invert_dirty_rows_clamps_range(void) {
    uint8_t fb[1][2] = {{0xAA, 0xBB}};
    uint8_t prev[1][2] = {{0xAA, 0x00}};
    int dirty = display_fb_invert_dirty_rows(&fb[0][0], &prev[0][0], 1, 2, -5, 9);
    TEST_ASSERT_EQUAL_INT(1, dirty);
    TEST_ASSERT_EQUAL_HEX8(0x55, fb[0][0]);
    TEST_ASSERT_EQUAL_HEX8(0x44, fb[0][1]);
}

void test_invert_dirty_rows_no_change_returns_zero(void) {
    uint8_t fb[2][2] = {{0x12, 0x34}, {0x56, 0x78}};
    uint8_t prev[2][2] = {{0x12, 0x34}, {0x56, 0x78}};
    int dirty = display_fb_invert_dirty_rows(&fb[0][0], &prev[0][0], 2, 2, 0, 1);
    TEST_ASSERT_EQUAL_INT(0, dirty);
    TEST_ASSERT_EQUAL_HEX8(0x12, fb[0][0]);
}

/* ---- display_format_mode_line (extra timers) ---- */

void test_mode_line_extra_timer_without_completions(void) {
    char buf[48];
    display_format_mode_line(buf, sizeof(buf), "Meditation", 0, true, 600, 0);
    TEST_ASSERT_EQUAL_STRING("Meditation - 10 min", buf);
}

void test_mode_line_extra_timer_with_completions(void) {
    char buf[48];
    display_format_mode_line(buf, sizeof(buf), "Meditation", 1, true, 600, 0);
    TEST_ASSERT_EQUAL_STRING("Meditation (x1) - 10 min", buf);
    display_format_mode_line(buf, sizeof(buf), "Meditation", 2, true, 600, 0);
    TEST_ASSERT_EQUAL_STRING("Meditation (x2) - 10 min", buf);
}

void test_mode_line_non_reloadable_never_shows_counter(void) {
    char buf[48];
    display_format_mode_line(buf, sizeof(buf), "Violin", 3, false, 900, 0);
    TEST_ASSERT_EQUAL_STRING("Violin - 15 min", buf);
}

void test_mode_line_truncates_cleanly_in_small_buffer(void) {
    /* Kconfig help asks for short names but cannot enforce it — a long
       name must truncate with a terminator, never overflow. Full text is
       "ExtraLongTimerName (x12) - 90 min". */
    char buf[20];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_mode_line(buf, sizeof(buf), "ExtraLongTimerName", 12, true, 5400, 0);
    TEST_ASSERT_EQUAL_UINT(19, strlen(buf));
    TEST_ASSERT_EQUAL_MEMORY("ExtraLongTimerName ", buf, 19);
}

/* An adjustment reaches the extra timers too (a cmd-topic grant can bank
   on any slot), through the same suffix the Screen day line uses. */
void test_mode_line_carries_the_days_adjustment(void) {
    char buf[64];
    display_format_mode_line(buf, sizeof(buf), "Piano", 0, false, 900, 600);
    TEST_ASSERT_EQUAL_STRING("Piano - 15 min (+10 min today)", buf);
    display_format_mode_line(buf, sizeof(buf), "Piano", 2, true, 900, -300);
    TEST_ASSERT_EQUAL_STRING("Piano (x2) - 15 min (-5 min today)", buf);
}

/* ---- display_format_day_line (Screen, slot 0) ----

   The line reports the DAY'S DEFAULT plus what today's adjustment did to
   it, separately. Folding the adjustment into the first number (which is
   what the allocation carried once the banked bonus was added to it) made
   a 60-minute weekday with -30 applied read "Weekday - 30 min" — a figure
   that is neither the day's default nor anything the family configured. */

void test_day_line_without_an_adjustment_is_unchanged(void) {
    /* The unadjusted line must stay byte-identical to the pre-feature
       one: it is the overwhelmingly common case, and the render goldens
       pin it. */
    char buf[64];
    display_format_day_line(buf, sizeof(buf), "Weekday", 3600, 0);
    TEST_ASSERT_EQUAL_STRING("Weekday - 60 min", buf);
}

void test_day_line_reports_a_deduction_against_the_days_default(void) {
    char buf[64];
    display_format_day_line(buf, sizeof(buf), "Weekday", 3600, -1800);
    TEST_ASSERT_EQUAL_STRING("Weekday - 60 min (-30 min today)", buf);
}

void test_day_line_reports_a_grant_with_an_explicit_plus(void) {
    /* The sign is the whole point of a SIGNED adjustment control: "15 min
       today" would not say which way it went. */
    char buf[64];
    display_format_day_line(buf, sizeof(buf), "Weekend", 7200, 900);
    TEST_ASSERT_EQUAL_STRING("Weekend - 120 min (+15 min today)", buf);
}

void test_day_line_never_renders_an_empty_parenthetical(void) {
    /* Sub-minute adjustments round away rather than printing "(+0 min
       today)". Every path that sets one works in whole minutes (HA's
       number and the cmd topic are both min * 60), so this is a
       floor, not a rounding policy. */
    char buf[64];
    display_format_day_line(buf, sizeof(buf), "Weekday", 3600, 30);
    TEST_ASSERT_EQUAL_STRING("Weekday - 60 min", buf);
    display_format_day_line(buf, sizeof(buf), "Weekday", 3600, -30);
    TEST_ASSERT_EQUAL_STRING("Weekday - 60 min", buf);
}

void test_day_line_truncates_cleanly_in_a_small_buffer(void) {
    /* Same contract as the mode line: a suffix that does not fit
       terminates, never overflows. Full text is
       "Weekday - 60 min (-30 min today)". */
    char buf[20];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_day_line(buf, sizeof(buf), "Weekday", 3600, -1800);
    TEST_ASSERT_EQUAL_UINT(19, strlen(buf));
    TEST_ASSERT_EQUAL_MEMORY("Weekday - 60 min (-", buf, 19);
}

void test_day_line_suffix_does_not_fit_at_all(void) {
    /* Exactly full before the suffix: nothing is appended, and nothing is
       written past the length the caller declared. The trailing canary is
       what makes the second half of that sentence a test rather than a
       claim — the head is 16 chars plus its NUL, so the suffix has a
       one-byte window to misuse. */
    char buf[32];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_day_line(buf, 17, "Weekday", 3600, -1800);
    TEST_ASSERT_EQUAL_STRING("Weekday - 60 min", buf);
    for (size_t i = 17; i < sizeof(buf); i++)
        TEST_ASSERT_EQUAL_HEX8_MESSAGE((char)0xAA, buf[i], "wrote past the declared length");
}

/* Both formatters accepted len == 0 before the adjustment suffix existed:
   snprintf writes nothing and returns. The suffix reintroduced an
   unconditional strlen(), which on a zero-length call reads a buffer
   nothing has written to — off the end of the allocation, and past
   whatever the caller actually owns. No in-tree caller passes 0, but the
   contract held before and has to keep holding. Heap-allocated and
   deliberately unterminated so the sanitizer sees the read. */
void test_format_lines_with_a_zero_length_buffer_touch_nothing(void) {
    char *buf = malloc(8);
    TEST_ASSERT_NOT_NULL(buf);
    memset(buf, 'x', 8);
    display_format_day_line(buf, 0, "Weekday", 3600, -1800);
    display_format_mode_line(buf, 0, "Piano", 0, false, 900, 600);
    for (size_t i = 0; i < 8; i++)
        TEST_ASSERT_EQUAL_HEX8_MESSAGE('x', buf[i], "a zero-length format wrote to the buffer");
    free(buf);
}

/* ---- the bar against a BASE denominator ----

   The bar's denominator is now routinely the day's default rather than
   the effective limit, so remaining can legitimately sit ABOVE it (a
   grant) or at zero against a non-zero base (a deduction that emptied the
   day). Both ends were already clamped; these pin that they stay clamped,
   because the cases stopped being pathological. */

void test_bar_is_full_when_a_grant_pushes_remaining_past_the_base(void) {
    /* 75 min remaining against a 60 min base default. */
    TEST_ASSERT_EQUAL_UINT16(280, display_bar_fill_px(4500, 3600));
}

void test_bar_is_empty_when_a_deduction_emptied_the_day(void) {
    /* -60 applied to a 60 min day: nothing left, but the base is still 60. */
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_fill_px(0, 3600));
}

/* ---- display_format_break_chip: the header chip shown while a Screen
   Break runs behind another selected timer ---- */

void test_break_chip_is_minutes_and_seconds(void) {
    char buf[24];
    display_format_break_chip(buf, sizeof(buf), 754); /* 12 min 34 s */
    TEST_ASSERT_EQUAL_STRING("BREAK 12:34", buf);
    display_format_break_chip(buf, sizeof(buf), 59);
    TEST_ASSERT_EQUAL_STRING("BREAK 0:59", buf);
}

void test_break_chip_stays_in_minutes_past_an_hour(void) {
    /* Break durations are bounded (minutes, configured in HA) — rolling
       over to H:MM:SS would only cost width in a chip that has none. */
    char buf[24];
    display_format_break_chip(buf, sizeof(buf), 3600);
    TEST_ASSERT_EQUAL_STRING("BREAK 60:00", buf);
    display_format_break_chip(buf, sizeof(buf), 7200); /* the 120 min bound */
    TEST_ASSERT_EQUAL_STRING("BREAK 120:00", buf);
}

void test_break_chip_clamps_at_zero(void) {
    char buf[24];
    display_format_break_chip(buf, sizeof(buf), 0);
    TEST_ASSERT_EQUAL_STRING("BREAK 0:00", buf);
    display_format_break_chip(buf, sizeof(buf), -30);
    TEST_ASSERT_EQUAL_STRING("BREAK 0:00", buf);
}

/* ---- display_format_hm: the frozen screen time on the break screen.
   Seconds are dropped on purpose — the screen timer is frozen for the
   whole break, so they would never change, and the bottom row has to fit
   three 16 pt items. ---- */

void test_format_hm_drops_the_seconds(void) {
    char buf[16];
    display_format_hm(buf, sizeof(buf), 5400); /* 1 h 30 min */
    TEST_ASSERT_EQUAL_STRING("1:30", buf);
    display_format_hm(buf, sizeof(buf), 5459); /* truncates, never rounds up */
    TEST_ASSERT_EQUAL_STRING("1:30", buf);
    display_format_hm(buf, sizeof(buf), 600);
    TEST_ASSERT_EQUAL_STRING("0:10", buf);
}

void test_format_hm_clamps_at_zero(void) {
    char buf[16];
    display_format_hm(buf, sizeof(buf), 0);
    TEST_ASSERT_EQUAL_STRING("0:00", buf);
    display_format_hm(buf, sizeof(buf), -90);
    TEST_ASSERT_EQUAL_STRING("0:00", buf);
}

/* ---- display_format_swap_hint: Button C's label on the break screen ---- */

void test_swap_hint_truncates_to_the_width_budget(void) {
    /* The break screen's bottom row packs three 16 pt items; the name
       gets DISPLAY_SWAP_HINT_MAX chars and no more. */
    char buf[24];
    display_format_swap_hint(buf, sizeof(buf), "Meditation");
    TEST_ASSERT_EQUAL_STRING("Meditati", buf);
    TEST_ASSERT_EQUAL_UINT(DISPLAY_SWAP_HINT_MAX, strlen(buf));
}

void test_swap_hint_passes_short_names_through(void) {
    char buf[24];
    display_format_swap_hint(buf, sizeof(buf), "Piano");
    TEST_ASSERT_EQUAL_STRING("Piano", buf);
    display_format_swap_hint(buf, sizeof(buf), "Exercise"); /* exactly the budget */
    TEST_ASSERT_EQUAL_STRING("Exercise", buf);
}

void test_swap_hint_handles_no_name(void) {
    char buf[24];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_swap_hint(buf, sizeof(buf), NULL);
    TEST_ASSERT_EQUAL_STRING("", buf);
    display_format_swap_hint(buf, sizeof(buf), "");
    TEST_ASSERT_EQUAL_STRING("", buf);
}

void test_swap_hint_respects_a_small_buffer(void) {
    char buf[4];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_swap_hint(buf, sizeof(buf), "Meditation");
    TEST_ASSERT_EQUAL_STRING("Med", buf);
}

/* ---- display_format_version: the battery row and the update screen ---- */

/* Shares copy_bounded() with the swap hint, so these four cases mirror the
   four above deliberately: they are what would catch the shared helper
   being changed for one caller's benefit at the other's expense. */
void test_version_truncates_to_the_display_budget(void) {
    char buf[64];
    /* A real build-id version: 28 characters, well past the budget. */
    display_format_version(buf, sizeof(buf), "1.5.0-dirty-20260811-abcdef0");
    TEST_ASSERT_EQUAL_STRING("1.5.0-dirty-", buf);
    TEST_ASSERT_EQUAL_size_t(DISPLAY_VERSION_MAX, strlen(buf));
}

void test_version_passes_short_strings_through(void) {
    char buf[64];
    display_format_version(buf, sizeof(buf), "1.5.0");
    TEST_ASSERT_EQUAL_STRING("1.5.0", buf);
    display_format_version(buf, sizeof(buf), "10.20.30-rc4"); /* exactly the budget */
    TEST_ASSERT_EQUAL_STRING("10.20.30-rc4", buf);
}

void test_version_handles_no_version(void) {
    char buf[64];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_version(buf, sizeof(buf), NULL);
    TEST_ASSERT_EQUAL_STRING("", buf);
    display_format_version(buf, sizeof(buf), "");
    TEST_ASSERT_EQUAL_STRING("", buf);
}

void test_version_respects_a_small_buffer(void) {
    /* The buffer wins over the budget when it is the tighter of the two. */
    char buf[4];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_version(buf, sizeof(buf), "1.5.0-rc1");
    TEST_ASSERT_EQUAL_STRING("1.5", buf);
}

/* ---- display_screen_for: which full-screen layout a paint selects -------

   This is the whole precedence rule, and the golden suite cannot test it:
   the goldens call the three builders directly, so nothing over there ever
   exercises the dispatch. These do. ---- */

/* CHORES over BREAK, the fork M2-T4 had to settle. Design §2.6 puts an
   "A -> Chores" cell on the break screen and §4.2 lets chore mode in
   throughout a break (a BREAK is not RUNNING); if BREAK outranked CHORES,
   that press would repaint the break screen and the prompt would lead
   nowhere. */
void test_chore_mode_outranks_the_break_screen(void) {
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_CHORES, display_screen_for(TIMER_BREAK, APP_MODE_CHORES, 3));
    /* The negative control: the same break in Timers mode is still the
       break screen — the screen M2-T6 decorates. */
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_BREAK, display_screen_for(TIMER_BREAK, APP_MODE_TIMERS, 3));
}

/* §4.2: "you cannot tick off dishes away while the TV clock ticks". Falls
   back to the timer screen rather than painting a checklist whose Timers
   label sits on a button button_a_toggle_allowed() would refuse. */
void test_a_running_timer_falls_back_to_the_timer_screen(void) {
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_MAIN, display_screen_for(TIMER_RUNNING, APP_MODE_CHORES, 3));
    /* Every other state chore mode is reachable from still paints it, so
       the fallback is RUNNING's alone and not a blanket refusal. */
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_CHORES, display_screen_for(TIMER_IDLE, APP_MODE_CHORES, 3));
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_CHORES, display_screen_for(TIMER_PAUSED, APP_MODE_CHORES, 3));
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_CHORES, display_screen_for(TIMER_EXPIRED, APP_MODE_CHORES, 3));
}

/* Row C1's off switch. An emptied or unreadable list arrives here as
   count 0 (chore_store_load_names zeroes the count on any failure), and
   must degrade to the timer screen, not to an empty checklist. */
void test_no_configured_chores_never_paints_the_checklist(void) {
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_MAIN, display_screen_for(TIMER_IDLE, APP_MODE_CHORES, 0));
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_BREAK, display_screen_for(TIMER_BREAK, APP_MODE_CHORES, 0));
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_CHORES, display_screen_for(TIMER_IDLE, APP_MODE_CHORES, 1));
}

/* The stored mode byte is NOT clamped (app_mode_t, timer.h), so anything
   that is not APP_MODE_CHORES has to paint Timers rather than fall through
   a switch into the checklist. */
void test_an_out_of_range_mode_byte_paints_the_timer_screen(void) {
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_MAIN, display_screen_for(TIMER_IDLE, (app_mode_t)7, 3));
    TEST_ASSERT_EQUAL_INT(DISPLAY_SCREEN_BREAK, display_screen_for(TIMER_BREAK, (app_mode_t)7, 3));
}

/* ---- display_chore_row_ticked ---- */

void test_chore_rows_draw_their_own_ack_bits(void) {
    TEST_ASSERT_TRUE(display_chore_row_ticked(0x01, 3, 0));
    TEST_ASSERT_FALSE(display_chore_row_ticked(0x01, 3, 1));
    TEST_ASSERT_FALSE(display_chore_row_ticked(0x01, 3, 2));
    TEST_ASSERT_TRUE(display_chore_row_ticked(0x06, 3, 1));
    TEST_ASSERT_TRUE(display_chore_row_ticked(0x06, 3, 2));
}

/* THE trap this helper exists for: the stored mask keeps bits at and above
   the configured count RAW, so a list shortened from three to two leaves
   bit 2 set. Testing it directly would render a tick against a row that is
   not a chore any more. */
void test_a_stale_bit_above_the_count_never_draws_a_tick(void) {
    TEST_ASSERT_FALSE(display_chore_row_ticked(0x07, 2, 2));
    TEST_ASSERT_FALSE(display_chore_row_ticked(0x07, 0, 0));
    TEST_ASSERT_FALSE(display_chore_row_ticked(0xFF, 1, 1));
    /* and the rows that ARE configured still tick */
    TEST_ASSERT_TRUE(display_chore_row_ticked(0x07, 2, 0));
    TEST_ASSERT_TRUE(display_chore_row_ticked(0x07, 2, 1));
}

void test_a_row_index_past_the_hardware_cap_is_refused(void) {
    TEST_ASSERT_FALSE(display_chore_row_ticked(0xFF, CHORE_MAX, CHORE_MAX));
    TEST_ASSERT_FALSE(display_chore_row_ticked(0xFF, 200, 200));
}

/* ---- display_format_chore_count ---- */

void test_chore_count_reads_n_of_the_configured_length(void) {
    char buf[16];
    display_format_chore_count(buf, sizeof(buf), 0x00, 3);
    TEST_ASSERT_EQUAL_STRING("0 of 3", buf);
    display_format_chore_count(buf, sizeof(buf), 0x01, 3);
    TEST_ASSERT_EQUAL_STRING("1 of 3", buf);
    display_format_chore_count(buf, sizeof(buf), 0x05, 3);
    TEST_ASSERT_EQUAL_STRING("2 of 3", buf);
    /* §2.4: on the last ack the header becomes "3 of 3". */
    display_format_chore_count(buf, sizeof(buf), 0x07, 3);
    TEST_ASSERT_EQUAL_STRING("3 of 3", buf);
}

void test_chore_count_follows_a_shorter_list(void) {
    char buf[16];
    display_format_chore_count(buf, sizeof(buf), 0x01, 2);
    TEST_ASSERT_EQUAL_STRING("1 of 2", buf);
    /* the stale high bit is not counted either — the header would
       otherwise read "2 of 2" over a screen showing one tick */
    display_format_chore_count(buf, sizeof(buf), 0x05, 2);
    TEST_ASSERT_EQUAL_STRING("1 of 2", buf);
}

void test_chore_count_with_a_zero_length_buffer_touches_nothing(void) {
    char buf[4];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_chore_count(buf, 0, 0x07, 3);
    TEST_ASSERT_EQUAL_HEX8((char)0xAA, buf[0]);
}

/* ---- display_format_chore_prompt: the break screen's line (§2.6) ---- */

/* THE DIRECTION OF THE FRACTION, which is the whole reason this formatter
   takes acked/count rather than chore_outstanding. Button A sends the
   reader from this line to a checklist headed "n of 3" counting what is
   DONE, so a prompt counting what is LEFT would put the same-looking
   fraction on two screens meaning opposite things — and every figure it
   produced would still be in range, so nothing but an exact string pins
   it. 0x03 of 3 is the case that separates the two: two bits set, one
   chore outstanding, so done and outstanding differ. */
void test_chore_prompt_counts_what_is_done_not_what_is_left(void) {
    char buf[16];
    display_format_chore_prompt(buf, sizeof(buf), 0x00, 3);
    TEST_ASSERT_EQUAL_STRING("Chores 0/3", buf);
    display_format_chore_prompt(buf, sizeof(buf), 0x01, 3);
    TEST_ASSERT_EQUAL_STRING("Chores 1/3", buf);
    /* §2.6's own sketch, and the asymmetric one: 2 done, 1 left. */
    display_format_chore_prompt(buf, sizeof(buf), 0x03, 3);
    TEST_ASSERT_EQUAL_STRING("Chores 2/3", buf);
}

/* The tick, and where it goes. It is LAST because a leading one would
   shift "Chores" rightwards the moment the list was finished, and a word
   that moves on e-ink reads as churn; the exact string is what holds the
   placement, since a leading tick is the same three glyphs in the wrong
   order and no length or content check would notice. DISPLAY_CHORE_TICK
   is checked against LV_SYMBOL_OK itself in test_display_render, which is
   the suite that links LVGL. */
void test_chore_prompt_ticks_after_the_word_when_the_list_is_finished(void) {
    char buf[16];
    display_format_chore_prompt(buf, sizeof(buf), 0x07, 3);
    TEST_ASSERT_EQUAL_STRING("Chores " DISPLAY_CHORE_TICK, buf);
    /* A shorter list finishes on its own length, not on CHORE_MAX. */
    display_format_chore_prompt(buf, sizeof(buf), 0x03, 2);
    TEST_ASSERT_EQUAL_STRING("Chores " DISPLAY_CHORE_TICK, buf);
}

/* A shorter list counts against its own length. A two-chore family sees
   "1/2", never "1/3" — the denominator is the configured count,
   the same one the checklist's own header uses. */
void test_chore_prompt_follows_a_shorter_list(void) {
    char buf[16];
    display_format_chore_prompt(buf, sizeof(buf), 0x01, 2);
    TEST_ASSERT_EQUAL_STRING("Chores 1/2", buf);
    /* A single chore, the boundary the display-side gate is written on. */
    display_format_chore_prompt(buf, sizeof(buf), 0x00, 1);
    TEST_ASSERT_EQUAL_STRING("Chores 0/1", buf);
    display_format_chore_prompt(buf, sizeof(buf), 0x01, 1);
    TEST_ASSERT_EQUAL_STRING("Chores " DISPLAY_CHORE_TICK, buf);
    /* A stale bit from a longer list is masked off, exactly as the ticks
       beside it are, so the fraction can never exceed its denominator. */
    display_format_chore_prompt(buf, sizeof(buf), 0x05, 2);
    TEST_ASSERT_EQUAL_STRING("Chores 1/2", buf);
}

/* AN EMPTY LIST IS NOT A FINISHED ONE. "done == configured" is true at
   0 == 0, so the tick branch needs the count > 0 guard or a device with
   no chores configured would claim a finished list. The break screen
   never calls it this way — the line is drawn only when chore_count > 0 —
   so nothing downstream would catch it; this is the formatter refusing to
   invent the state on its own. */
void test_chore_prompt_never_ticks_an_empty_list(void) {
    char buf[16];
    display_format_chore_prompt(buf, sizeof(buf), 0x00, 0);
    TEST_ASSERT_EQUAL_STRING("Chores 0/0", buf);
    display_format_chore_prompt(buf, sizeof(buf), 0x07, 0);
    TEST_ASSERT_EQUAL_STRING("Chores 0/0", buf);
}

/* chore_count is clamped by its store, so a larger figure is already a
   bug elsewhere; clamping here keeps the prompt reconcilable with the
   checklist A sends the reader to, which has only CHORE_MAX rows on it.
   Both halves of the fraction clamp, and the tick still lands when every
   row the checklist can show is ticked. */
void test_chore_prompt_clamps_a_list_the_checklist_could_not_show(void) {
    char buf[16];
    display_format_chore_prompt(buf, sizeof(buf), 0x01, CHORE_MAX + 1);
    TEST_ASSERT_EQUAL_STRING("Chores 1/3", buf);
    display_format_chore_prompt(buf, sizeof(buf), 0x00, 0xFF);
    TEST_ASSERT_EQUAL_STRING("Chores 0/3", buf);
    display_format_chore_prompt(buf, sizeof(buf), 0xFF, 0xFF);
    TEST_ASSERT_EQUAL_STRING("Chores " DISPLAY_CHORE_TICK, buf);
}

/* The longest output is "Chores 0/3" at 10 characters; the tick form
   is 10 bytes, its tick being 3 bytes of UTF-8 rather than 1. A 16-byte
   buffer holds either whole, and that is the size the screen builder must
   give it. Measured here rather than asserted as a comment, because the
   wording is what changes and the budget is what breaks. */
void test_chore_prompt_longest_output_fits_sixteen_bytes(void) {
    char buf[16];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_chore_prompt(buf, sizeof(buf), 0x00, 3);
    TEST_ASSERT_EQUAL_size_t(10, strlen(buf));
    TEST_ASSERT_EQUAL_HEX8('\0', buf[10]);

    memset(buf, (char)0xAA, sizeof(buf));
    display_format_chore_prompt(buf, sizeof(buf), 0x07, 3);
    TEST_ASSERT_EQUAL_size_t(10, strlen(buf));
    TEST_ASSERT_EQUAL_HEX8('\0', buf[10]);
}

void test_chore_prompt_with_a_zero_length_buffer_touches_nothing(void) {
    char buf[4];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_chore_prompt(buf, 0, 0x01, 3);
    TEST_ASSERT_EQUAL_HEX8((char)0xAA, buf[0]);
}

/* ---- display_chore_unlocked ---- */

void test_unlocked_on_the_last_ack_before_the_latch_is_written(void) {
    TEST_ASSERT_TRUE(display_chore_unlocked(0x07, 3, false));
    TEST_ASSERT_FALSE(display_chore_unlocked(0x03, 3, false));
    TEST_ASSERT_FALSE(display_chore_unlocked(0x00, 3, false));
}

/* C8: acks toggle, the release latches. Un-ticking a chore after the day
   released puts a row back outstanding while the screen time stays
   granted — the line must not claim the gate re-shut. */
void test_unlocked_stays_true_after_an_ack_is_toggled_back_off(void) {
    TEST_ASSERT_TRUE(display_chore_unlocked(0x03, 3, true));
    TEST_ASSERT_TRUE(display_chore_unlocked(0x00, 3, true));
}

/* With no chores nothing was ever locked, so nothing is unlocked — and a
   stale mask against an emptied list must not announce otherwise. */
void test_no_chores_is_never_unlocked(void) {
    TEST_ASSERT_FALSE(display_chore_unlocked(0x00, 0, false));
    TEST_ASSERT_FALSE(display_chore_unlocked(0x07, 0, false));
    TEST_ASSERT_FALSE(display_chore_unlocked(0x07, 0, true));
}

/* A shortened list: bits above the count are raw, so all-acked has to be
   decided over the configured rows only. */
void test_unlocked_ignores_bits_above_the_configured_count(void) {
    TEST_ASSERT_TRUE(display_chore_unlocked(0x07, 2, false)); /* both real rows acked */
    TEST_ASSERT_FALSE(display_chore_unlocked(0x04, 2, false));
}

/* ---- display_bar_split: the locked block and the free tranche (§4.1) ----

   The worked example throughout is the design's own: a 60 min day
   (3600 s) with chore_free 20 min, so 2400 s are withheld and 1200 s are
   free. 2400 * 280 / 3600 = 186.67 -> a 186 px block, leaving 94 px of
   bar for a tranche worth 1200 s (93 px at the same rate, so one pixel of
   rounding headroom and never a pixel short). */

#define DAY 3600u
#define WITHHELD 2400u /* chore_free = 1200 */

/* THE invariant the plan's reviewer named: "px/sec must be uniform across
   the boundary; a rescaled free tranche silently changes the bar's
   meaning." Stated as the strongest form of it — a second is worth the
   same pixels whether it sits in the locked block or in the free tranche,
   for every second of the day. */
void test_a_second_is_worth_the_same_pixels_on_both_sides_of_the_boundary(void) {
    static const uint32_t SECS[] = {0, 1, 60, 300, 600, 900, 1200, 1799, 1800, 2400, 3000, 3599, 3600};
    for (size_t i = 0; i < sizeof(SECS) / sizeof(SECS[0]); i++) {
        char msg[80];
        snprintf(msg, sizeof(msg), "%u s converts differently in the block than in the fill", (unsigned)SECS[i]);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(display_bar_fill_px((int32_t)SECS[i], DAY),
                                         display_bar_split(0, DAY, SECS[i]).locked_px, msg);
    }
}

/* The rejection this test exists for: scaling the free tranche into its
   own width against the DAY's denominator — remaining * free_width /
   allocation — which compresses it and makes the bar mean two different
   things left and right of the divider. At 10 minutes left it draws 15 px
   where the bar's own rate says 46. */
void test_the_free_tranche_is_not_rescaled_to_its_own_width(void) {
    display_bar_split_t s = display_bar_split(600, DAY, WITHHELD);
    TEST_ASSERT_EQUAL_UINT16(186, s.locked_px);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(46, (uint16_t)(s.fill_end_px - s.locked_px),
                                     "the free tranche is not drawn at the bar's own rate");
    /* 600 * (280 - 186) / 3600 = 15: the rescale, named so the test says
       what it is refusing and not only what it wants. */
    TEST_ASSERT_NOT_EQUAL_UINT16(15, (uint16_t)(s.fill_end_px - s.locked_px));
}

/* Ten minutes of the free tranche spent, as in §4.1's worked screen: the
   block has not moved and only the fill has. */
void test_the_block_does_not_move_while_the_free_tranche_drains(void) {
    uint16_t prev = 0;
    for (int32_t remaining = 1200; remaining >= 0; remaining -= 120) {
        display_bar_split_t s = display_bar_split(remaining, DAY, WITHHELD);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(186, s.locked_px, "the locked block moved as the free tranche drained");
        if (remaining < 1200)
            TEST_ASSERT_TRUE_MESSAGE(s.fill_end_px < prev, "the fill did not drain");
        prev = s.fill_end_px;
    }
}

/* A freshly started gated day: the whole free tranche is left, so the fill
   reaches the far end of the bar (bar the one pixel the two truncations
   can cost between them) and the block holds the rest. */
void test_a_gated_day_that_has_spent_nothing_fills_to_the_end_of_the_bar(void) {
    display_bar_split_t s = display_bar_split(1200, DAY, WITHHELD);
    TEST_ASSERT_EQUAL_UINT16(186, s.locked_px);
    TEST_ASSERT_EQUAL_UINT16(279, s.fill_end_px);
    TEST_ASSERT_TRUE_MESSAGE(280 - s.fill_end_px <= 1, "more than a pixel of the bar went missing at the boundary");
}

/* S1's display half. On a gated IDLE day remaining is the day's WHOLE
   effective allocation (app_state.c sets remaining = effective), so the
   unsplit fill is the full 280 px. The free tranche is what is actually
   available to start, so the fill saturates at the boundary instead of
   painting over the block: 40 min locked, 20 min free and full, and the
   two still add up to the hour the big counter is showing. */
void test_an_idle_gated_day_fills_the_free_tranche_and_not_the_block(void) {
    display_bar_split_t s = display_bar_split(3600, DAY, WITHHELD);
    TEST_ASSERT_EQUAL_UINT16(186, s.locked_px);
    TEST_ASSERT_EQUAL_UINT16_MESSAGE(280, s.fill_end_px, "the free tranche is not full on an idle gated day");
    TEST_ASSERT_EQUAL_UINT16(94, (uint16_t)(s.fill_end_px - s.locked_px));
}

/* And the same saturation for any remaining above the free tranche — an
   idle day carrying a grant, or the model's own disagreement when a
   deduction leaves less in the day than the gate withholds. The fill can
   never reach left of the divider. */
void test_the_fill_never_reaches_into_the_locked_block(void) {
    static const int32_t REMAINING[] = {1201, 1800, 3000, 3600, 4500, 86400};
    for (size_t i = 0; i < sizeof(REMAINING) / sizeof(REMAINING[0]); i++) {
        display_bar_split_t s = display_bar_split(REMAINING[i], DAY, WITHHELD);
        char msg[80];
        snprintf(msg, sizeof(msg), "remaining %ld drew over the block", (long)REMAINING[i]);
        TEST_ASSERT_TRUE_MESSAGE(s.fill_end_px >= s.locked_px, msg);
        TEST_ASSERT_TRUE_MESSAGE(s.fill_end_px <= 280, msg);
    }
}

/* Row C1 and the released day: nothing withheld, so no block and a bar
   that is byte-for-byte the one that existed before the gate did. */
void test_nothing_withheld_leaves_the_bar_exactly_as_it_was(void) {
    static const int32_t REMAINING[] = {-1, 0, 900, 1800, 3600, 4500};
    for (size_t i = 0; i < sizeof(REMAINING) / sizeof(REMAINING[0]); i++) {
        display_bar_split_t s = display_bar_split(REMAINING[i], DAY, 0);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, s.locked_px, "a block was drawn with nothing withheld");
        TEST_ASSERT_EQUAL_UINT16(display_bar_fill_px(REMAINING[i], DAY), s.fill_end_px);
    }
}

/* The release: the caller stops withholding and the block vanishes, the
   bar going full width with the ordinary remaining/allocation fill. That
   jump is the feedback (§4.1), so it is the jump that gets pinned. */
void test_the_block_vanishes_when_the_day_releases(void) {
    display_bar_split_t shut = display_bar_split(1200, DAY, WITHHELD);
    display_bar_split_t open = display_bar_split(1200, DAY, 0);
    TEST_ASSERT_EQUAL_UINT16(186, shut.locked_px);
    TEST_ASSERT_EQUAL_UINT16(0, open.locked_px);
    TEST_ASSERT_EQUAL_UINT16(93, open.fill_end_px); /* 1200/3600 of the bar */
    TEST_ASSERT_TRUE_MESSAGE(open.fill_end_px < shut.fill_end_px, "the released bar did not redraw from the left");
}

/* chore_free == 0: the block is the whole bar, so there is no draining
   region at all and the screen builder has only the text to draw. */
void test_a_fully_gated_day_has_no_draining_region(void) {
    static const int32_t REMAINING[] = {0, 600, 3600};
    for (size_t i = 0; i < sizeof(REMAINING) / sizeof(REMAINING[0]); i++) {
        display_bar_split_t s = display_bar_split(REMAINING[i], DAY, DAY);
        TEST_ASSERT_EQUAL_UINT16(280, s.locked_px);
        TEST_ASSERT_EQUAL_UINT16_MESSAGE(0, (uint16_t)(s.fill_end_px - s.locked_px),
                                         "a fully gated day drew a draining region");
    }
}

/* chores_withheld_sec() saturates at the allocation, so this is a
   defensive clamp rather than a reachable state — but it is the one that
   would overrun the bar object if it ever stopped being. */
void test_withholding_past_the_day_cannot_overrun_the_bar(void) {
    display_bar_split_t s = display_bar_split(600, DAY, 7200);
    TEST_ASSERT_EQUAL_UINT16(280, s.locked_px);
    TEST_ASSERT_EQUAL_UINT16(280, s.fill_end_px);
}

void test_a_zero_allocation_splits_nothing(void) {
    display_bar_split_t s = display_bar_split(600, 0, 600);
    TEST_ASSERT_EQUAL_UINT16(0, s.locked_px);
    TEST_ASSERT_EQUAL_UINT16(0, s.fill_end_px);
}

/* Documented rather than special-cased: on a 24 h day five withheld
   minutes are worth less than one pixel, and the uniform rate is what
   says so. A minimum block width would buy visibility by breaking the
   very invariant this screen exists to keep. */
void test_a_sub_pixel_withholding_draws_no_block(void) {
    TEST_ASSERT_EQUAL_UINT16(0, display_bar_split(86400, 86400u, 300u).locked_px);
    TEST_ASSERT_EQUAL_UINT16(1, display_bar_split(86400, 86400u, 400u).locked_px);
}

/* ---- display_format_locked_block: the label the block holds ---- */

void test_the_locked_label_names_the_acks_and_the_withheld_minutes(void) {
    char buf[48];
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x00, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_STRING("0/3 Chores - 40 min", buf);
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x03, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_STRING("2/3 Chores - 40 min", buf);
}

/* The narrower rungs the painter drops to when §4.1's sentence will not
   fit the block whole (display_screens.c). Each drops CONTEXT and never
   precision: the same two figures, then the one the block's own width is
   a picture of. A rung that rounded, abbreviated or re-based a number
   would defeat the point of having rungs at all — the alternative to a
   short form here is a clipped long one, which is the thing that states
   a number the day does not have. */
void test_the_narrower_rungs_drop_words_and_never_figures(void) {
    char buf[48];
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_PAIR, 0x03, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_STRING("2/3 - 40 min", buf);
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_MINUTES, 0x03, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_STRING("40 min", buf);
    /* masking and the CHORE_MAX cap hold on every rung that shows acks */
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_PAIR, 0x07, 9, 1200u, DAY);
    TEST_ASSERT_EQUAL_STRING("3/3 - 20 min", buf);
}

/* The ladder is ordered widest first — the painter walks it by index, so
   the ORDER is the contract, not just the membership. Asserted on
   rendered length rather than on the enum values, because a reordering
   that kept the values would still break the painter. */
void test_the_rungs_are_ordered_widest_first(void) {
    char prev[48], cur[48];
    display_format_locked_block(prev, sizeof(prev), DISPLAY_LOCKED_FORM_FULL, 0x00, 3, WITHHELD, DAY);
    for (int f = DISPLAY_LOCKED_FORM_PAIR; f < DISPLAY_LOCKED_FORM_COUNT; f++) {
        display_format_locked_block(cur, sizeof(cur), (display_locked_form_t)f, 0x00, 3, WITHHELD, DAY);
        char msg[192]; /* both rungs are char[48], so 128 could truncate the message itself */
        snprintf(msg, sizeof(msg), "rung %d is \"%s\", no shorter than the rung above it (\"%s\")", f, cur, prev);
        TEST_ASSERT_TRUE_MESSAGE(strlen(cur) < strlen(prev), msg);
        memcpy(prev, cur, sizeof(prev));
    }
    /* Past the last rung there is no label at all, and the painter's loop
       must never reach a form that silently repeats the one before it. */
    display_format_locked_block(cur, sizeof(cur), (display_locked_form_t)DISPLAY_LOCKED_FORM_COUNT, 0x00, 3, WITHHELD,
                                DAY);
    TEST_ASSERT_EQUAL_STRING("", cur);
}

/* §4.1: with no draining region the bar is just the text, so the text has
   to carry what the gate is for — "to unlock", not a bare figure beside a
   bar that is not there. */
void test_a_fully_gated_day_says_what_the_chores_unlock(void) {
    char buf[48];
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x00, 3, DAY, DAY);
    TEST_ASSERT_EQUAL_STRING("0/3 Chores to unlock 60 min", buf);
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x01, 3, DAY, DAY);
    TEST_ASSERT_EQUAL_STRING("1/3 Chores to unlock 60 min", buf);
    /* Only FULL carries the wording; the narrow rungs have one form each
       and stay true on a fully gated day, where the figure IS the day. */
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_PAIR, 0x01, 3, DAY, DAY);
    TEST_ASSERT_EQUAL_STRING("1/3 - 60 min", buf);
}

/* The same masking rule as the checklist header: a bit left over from a
   longer list is not an ack of a row that exists. */
void test_the_locked_label_counts_only_configured_acks(void) {
    char buf[48];
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x05, 2, 1200u, DAY);
    TEST_ASSERT_EQUAL_STRING("1/2 Chores - 20 min", buf);
    /* and a count past the hardware cap reports the cap, not the count */
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x07, 9, 1200u, DAY);
    TEST_ASSERT_EQUAL_STRING("3/3 Chores - 20 min", buf);
}

void test_the_locked_label_respects_a_small_buffer(void) {
    char buf[8];
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_locked_block(buf, sizeof(buf), DISPLAY_LOCKED_FORM_FULL, 0x00, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_STRING("0/3 Cho", buf);
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_locked_block(buf, 0, DISPLAY_LOCKED_FORM_FULL, 0x00, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE((char)0xAA, buf[0], "a zero-length buffer was written to");
    /* the empty rung past the ladder must not write a zero-length buffer
       either — it is the one branch that writes buf[0] by hand */
    memset(buf, (char)0xAA, sizeof(buf));
    display_format_locked_block(buf, 0, (display_locked_form_t)DISPLAY_LOCKED_FORM_COUNT, 0x00, 3, WITHHELD, DAY);
    TEST_ASSERT_EQUAL_HEX8_MESSAGE((char)0xAA, buf[0], "a zero-length buffer was written to");
}

#undef DAY
#undef WITHHELD

/* ---- display_refresh_plan: cadence and cleaning --------------------------

   Every case below drives the counter the way display.c does — one shared
   uint8_t carried across calls — because the cadence only means anything
   across a sequence of paints. Nothing here asserts whether a paint is
   partial or full at the CALLER's request; display_full_refresh() does not
   come through this function at all.

   NO SCREEN ARGUMENT, and so no per-screen or per-transition cases
   (M2-T15). M2-T9 exempted a CHORES -> CHORES partial from the cleaning
   pass and pinned that with nine cases over (screen, previous screen,
   previous known); the board showed the checklist ghosting without the
   pass, the exemption was undone, and the plan stopped taking the screens
   at all. That every screen gets the same answer is now the function's
   signature rather than a claim a case has to check. */

/* EVERY PARTIAL CLEANS, and every one counts toward the Nth full refresh.
   A mutation that turns the cleaning pass off for partials — which is
   what M2-T9's exemption did for a checklist that was already up — fails
   on the first paint. */
void test_every_partial_gets_the_ghost_clean_pass(void) {
    /* Explicit N, never the macro: at N = 1 there is no partial and a loop
       bounded by the macro would run zero times and pass on nothing. */
    const uint8_t figures[] = {2, 3, 10};
    for (size_t f = 0; f < sizeof figures; f++) {
        const uint8_t n = figures[f];
        uint8_t count = 0;
        for (int i = 1; i < n; i++) {
            display_refresh_plan_t plan = display_refresh_plan_every(&count, n);
            TEST_ASSERT_FALSE_MESSAGE(plan.full, "only the Nth paint is full");
            TEST_ASSERT_TRUE_MESSAGE(plan.ghost_clean, "every partial, the checklist's included, gets the double pass");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(i, count, "and every partial counts toward the full refresh");
        }
        display_refresh_plan_t nth = display_refresh_plan_every(&count, n);
        TEST_ASSERT_TRUE_MESSAGE(nth.full, "the Nth paint is the anti-ghosting full refresh");
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and it rearms the cadence");
    }
}

/* The default, pinned to the number and not only to the macro: a suite
   written entirely against DISPLAY_FULL_REFRESH_EVERY_N moves with it. Nine
   partials, then a full. Guarded, because a build that sets
   CONFIG_MAGTAG_FULL_REFRESH_EVERY_N (the firmware, or a host run with
   -D) legitimately has another figure; the host build sets nothing, so the
   header's fallback is what this reads. The firmware's Kconfig default is
   the same 10, and the two have no script keeping them equal. */
#ifndef CONFIG_MAGTAG_FULL_REFRESH_EVERY_N
void test_the_host_fallback_cadence_is_every_tenth_paint(void) {
    TEST_ASSERT_EQUAL_INT(10, DISPLAY_FULL_REFRESH_EVERY_N);
    uint8_t count = 0;
    for (int i = 0; i < 9; i++) {
        TEST_ASSERT_FALSE(display_refresh_plan(&count).full);
    }
    TEST_ASSERT_TRUE(display_refresh_plan(&count).full);
}
#endif

/* The wrapper display.c calls is the explicit-N plan fed the macro, and
   nothing else: the cadence follows the macro, not a literal. Two whole
   cycles, so the rearm is exercised and not only the first run. */
void test_the_plan_display_c_calls_follows_the_macro(void) {
    uint8_t count = 0;
    for (int cycle = 0; cycle < 2; cycle++) {
        for (int i = 1; i < DISPLAY_FULL_REFRESH_EVERY_N; i++) {
            TEST_ASSERT_FALSE(display_refresh_plan(&count).full);
        }
        TEST_ASSERT_TRUE(display_refresh_plan(&count).full);
        TEST_ASSERT_EQUAL_UINT8(0, count);
    }
}

/* The explicit-N plan at several figures, including both ends of the
   Kconfig range: N - 1 partials then a full, repeating, for any N. */
void test_the_cadence_is_n_minus_one_partials_then_a_full_for_any_n(void) {
    const uint8_t figures[] = {2, 3, 5, 10, 37, 100};
    for (size_t f = 0; f < sizeof figures; f++) {
        const uint8_t n = figures[f];
        uint8_t count = 0;
        for (int cycle = 0; cycle < 3; cycle++) {
            for (int i = 1; i < n; i++) {
                display_refresh_plan_t p = display_refresh_plan_every(&count, n);
                TEST_ASSERT_FALSE_MESSAGE(p.full, "a partial before the Nth");
                TEST_ASSERT_TRUE_MESSAGE(p.ghost_clean, "every partial cleans, at every N");
            }
            display_refresh_plan_t nth = display_refresh_plan_every(&count, n);
            TEST_ASSERT_TRUE_MESSAGE(nth.full, "the Nth paint is full");
            TEST_ASSERT_FALSE_MESSAGE(nth.ghost_clean, "and a full never also cleans");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and rearms to zero");
        }
    }
}

/* N = 1 is "every paint is full": no partial ever, no ghost-clean pass,
   and the counter never leaves zero. */
void test_n_of_one_makes_every_paint_full(void) {
    uint8_t count = 0;
    for (int i = 0; i < 5; i++) {
        display_refresh_plan_t p = display_refresh_plan_every(&count, 1);
        TEST_ASSERT_TRUE(p.full);
        TEST_ASSERT_FALSE(p.ghost_clean);
        TEST_ASSERT_EQUAL_UINT8(0, count);
    }
}

/* N = 0 is outside the Kconfig range and the header refuses it at compile
   time, but the function must not depend on that: it reads as 1, never as
   "a partial forever". */
void test_n_of_zero_reads_as_every_paint_full(void) {
    uint8_t count = 0;
    TEST_ASSERT_TRUE(display_refresh_plan_every(&count, 0).full);
    TEST_ASSERT_EQUAL_UINT8(0, count);
}

/* THE STALE-COUNTER EDGE. The counter is RTC_DATA_ATTR: it survives deep
   sleep, so a firmware whose N is smaller than the one that wrote the
   counter can wake with the counter mid-cycle and already at or past the
   new N. (In practice an update reboots, and a reboot zeroes RTC memory,
   so this is the function being total rather than a path seen on the
   device.) A counter at or above N-1
   must take the very next paint to a full refresh and rearm, for every N,
   at every value a uint8_t can hold. */
void test_a_counter_at_or_past_n_lands_on_a_full_and_rearms(void) {
    const uint8_t figures[] = {1, 2, 5, 10, 100};
    for (size_t f = 0; f < sizeof figures; f++) {
        const uint8_t n = figures[f];
        for (int start = (int)n - 1; start <= 254; start++) {
            uint8_t count = (uint8_t)start;
            display_refresh_plan_t p = display_refresh_plan_every(&count, n);
            TEST_ASSERT_TRUE_MESSAGE(p.full, "a counter at/after N must refresh, not wrap");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and rearm");
        }
    }
}

/* The edge at the top of the range: 255 increments to 0 in a uint8_t. A
   counter already saturated must still land on a full, not wrap to 0 and
   start a fresh N-paint cycle that skips it. Unreachable on the device (the
   counter stays at or below N - 1); this keeps the function total. */
void test_a_saturated_counter_does_not_wrap_past_the_full(void) {
    uint8_t count = 255;
    display_refresh_plan_t p = display_refresh_plan_every(&count, 10);
    TEST_ASSERT_TRUE_MESSAGE(p.full, "255 + 1 wraps to 0 in a uint8_t: that must still be a full");
    TEST_ASSERT_EQUAL_UINT8(0, count);
}

/* From zero the next full is exactly N paints away, so a forced full (which
   display_refresh_decide zeroes the counter for) restarts a whole cycle. */
void test_a_cadence_restarted_from_zero_runs_a_whole_cycle(void) {
    for (uint8_t n = 2; n <= 12; n++) {
        uint8_t count = 0;
        int paints = 0;
        bool full = false;
        while (!full && paints < 300) {
            full = display_refresh_plan_every(&count, n).full;
            paints++;
        }
        TEST_ASSERT_EQUAL_INT(n, paints);
    }
}

/* ---- display_refresh_decide: what display.c does with its two RTC bytes ----

   THE PIN FOR "A FORCED FULL IS INDEPENDENT OF N". display.c's counter and
   takeover flag used to be handled inline in each painter, which no host
   suite compiles, so deleting a reset there was invisible. The decision now
   lives here and display.c only calls it. Driven across every counter value
   at several N, because "whatever N is" is the claim. */

static const uint8_t DECIDE_FIGURES[] = {1, 2, 10, 100};

/* A forced full (display_full_refresh: mode toggle, screen-kind change,
   break boundary, lock screen on glass, Button D) is full with no cleaning
   pass, rearms the cadence and clears the takeover flag, at every N and
   from every counter. */
void test_a_forced_full_is_full_zeroes_the_count_and_clears_the_flag_at_any_n(void) {
    for (size_t f = 0; f < sizeof DECIDE_FIGURES; f++) {
        for (int start = 0; start <= 255; start++) {
            for (int flag = 0; flag <= 1; flag++) {
                uint8_t count = (uint8_t)start;
                bool takeover = flag != 0;
                display_refresh_plan_t p =
                    display_refresh_decide_every(DISPLAY_PAINT_FORCED_FULL, &count, &takeover, DECIDE_FIGURES[f]);
                TEST_ASSERT_TRUE_MESSAGE(p.full, "a forced full is full");
                TEST_ASSERT_FALSE_MESSAGE(p.ghost_clean, "and never also cleans");
                TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and restarts the cadence");
                TEST_ASSERT_FALSE_MESSAGE(takeover, "and clears the takeover flag");
            }
        }
    }
}

/* The takeover painters (TIME'S UP, Charge Me, sync failed, no clock,
   bedtime, config error, setup x3, OTA) rearm the cadence and leave the flag
   exactly as it was: display_ota() sets it itself, the rest never do. */
void test_a_takeover_paint_is_full_zeroes_the_count_and_leaves_the_flag_alone(void) {
    for (size_t f = 0; f < sizeof DECIDE_FIGURES; f++) {
        for (int start = 0; start <= 255; start++) {
            for (int flag = 0; flag <= 1; flag++) {
                uint8_t count = (uint8_t)start;
                bool takeover = flag != 0;
                display_refresh_plan_t p =
                    display_refresh_decide_every(DISPLAY_PAINT_TAKEOVER, &count, &takeover, DECIDE_FIGURES[f]);
                TEST_ASSERT_TRUE_MESSAGE(p.full, "a takeover is painted full");
                TEST_ASSERT_FALSE_MESSAGE(p.ghost_clean, "with no cleaning pass");
                TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and restarts the cadence");
                TEST_ASSERT_EQUAL_MESSAGE(flag != 0, takeover, "but does not touch the takeover flag");
            }
        }
    }
}

/* A cadence paint with a takeover on the glass is promoted to full whatever
   the counter says, and consumes the flag. */
void test_a_cadence_paint_over_a_takeover_is_full_and_consumes_the_flag(void) {
    for (size_t f = 0; f < sizeof DECIDE_FIGURES; f++) {
        for (int start = 0; start <= 255; start++) {
            uint8_t count = (uint8_t)start;
            bool takeover = true;
            display_refresh_plan_t p =
                display_refresh_decide_every(DISPLAY_PAINT_CADENCE, &count, &takeover, DECIDE_FIGURES[f]);
            TEST_ASSERT_TRUE_MESSAGE(p.full, "the paint over a takeover is full");
            TEST_ASSERT_FALSE_MESSAGE(p.ghost_clean, "with no cleaning pass");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(0, count, "and restarts the cadence");
            TEST_ASSERT_FALSE_MESSAGE(takeover, "and the flag is consumed");
        }
    }
}

/* With no takeover on the glass a cadence paint is exactly the plan, and the
   flag stays clear. */
void test_a_cadence_paint_with_no_takeover_is_exactly_the_plan(void) {
    for (size_t f = 0; f < sizeof DECIDE_FIGURES; f++) {
        for (int start = 0; start <= 255; start++) {
            uint8_t count = (uint8_t)start;
            uint8_t want_count = (uint8_t)start;
            bool takeover = false;
            display_refresh_plan_t p =
                display_refresh_decide_every(DISPLAY_PAINT_CADENCE, &count, &takeover, DECIDE_FIGURES[f]);
            display_refresh_plan_t want = display_refresh_plan_every(&want_count, DECIDE_FIGURES[f]);
            TEST_ASSERT_EQUAL_MESSAGE(want.full, p.full, "same full answer as the plan");
            TEST_ASSERT_EQUAL_MESSAGE(want.ghost_clean, p.ghost_clean, "same cleaning answer as the plan");
            TEST_ASSERT_EQUAL_UINT8_MESSAGE(want_count, count, "same counter as the plan");
            TEST_ASSERT_FALSE_MESSAGE(takeover, "and the flag stays clear");
        }
    }
}

/* The macro-fed entry display.c calls is the explicit-N one fed the macro
   (the same wiring test_the_plan_display_c_calls_follows_the_macro checks for
   the plan, which the N = 7 build of this suite makes able to fail). */
void test_the_decision_display_c_calls_follows_the_macro(void) {
    uint8_t count = 0;
    bool takeover = false;
    for (int i = 1; i < DISPLAY_FULL_REFRESH_EVERY_N; i++) {
        TEST_ASSERT_FALSE(display_refresh_decide(DISPLAY_PAINT_CADENCE, &count, &takeover).full);
    }
    TEST_ASSERT_TRUE(display_refresh_decide(DISPLAY_PAINT_CADENCE, &count, &takeover).full);
    TEST_ASSERT_EQUAL_UINT8(0, count);
}

/* A full refresh drives every pixel both ways by itself, so it never also
   asks for the double pass. */
void test_the_cadence_full_refresh_never_also_asks_to_ghost_clean(void) {
    uint8_t count = (uint8_t)(DISPLAY_FULL_REFRESH_EVERY_N - 1);
    display_refresh_plan_t plan = display_refresh_plan(&count);
    TEST_ASSERT_TRUE_MESSAGE(plan.full, "this paint completes the cadence");
    TEST_ASSERT_FALSE_MESSAGE(plan.ghost_clean, "a full refresh needs no double pass");
}
/* display.c's counter is RTC-persistent and comes back from deep sleep
   part-way through a cadence, so the function must be entered at an
   arbitrary count and not only at zero. */
void test_the_plan_resumes_a_cadence_already_part_way_through(void) {
    /* Explicit N: N - 2 is not a counter value at N = 1 (the Kconfig range
       allows it), so this is not written against the macro. */
    uint8_t count = 8;
    TEST_ASSERT_FALSE_MESSAGE(display_refresh_plan_every(&count, 10).full, "one paint short of the Nth");
    TEST_ASSERT_TRUE_MESSAGE(display_refresh_plan_every(&count, 10).full, "and this is the Nth");
    TEST_ASSERT_EQUAL_UINT8(0, count);
}

/* A counter that came back from RTC memory above the threshold — a
   shortened cadence, or a stale byte — must still land on a full refresh
   and rearm rather than wrapping past it. */
void test_a_counter_already_past_the_threshold_refreshes_and_rearms(void) {
    uint8_t count = 200;
    display_refresh_plan_t plan = display_refresh_plan(&count);
    TEST_ASSERT_TRUE_MESSAGE(plan.full, "an over-threshold counter must refresh, not wrap");
    TEST_ASSERT_EQUAL_UINT8(0, count);
}

/* ---- display_format_next_alarm: the timer screen's marker ---- */

void test_format_next_alarm(void) {
    char buf[16];
    setenv("TZ", "UTC0", 1);
    tzset();
    display_format_next_alarm(buf, sizeof(buf), 1767681900); /* Tue 2026-01-06 06:45 */
    TEST_ASSERT_EQUAL_STRING("Tue 6:45 AM", buf);
    display_format_next_alarm(buf, sizeof(buf), 1767657600); /* Tue 00:00 */
    TEST_ASSERT_EQUAL_STRING("Tue 12:00 AM", buf);
    display_format_next_alarm(buf, sizeof(buf), 1767700800); /* Tue 12:00 */
    TEST_ASSERT_EQUAL_STRING("Tue 12:00 PM", buf);
    display_format_next_alarm(buf, sizeof(buf), 1767737100); /* Tue 22:05 */
    TEST_ASSERT_EQUAL_STRING("Tue 10:05 PM", buf);
}

void test_format_next_alarm_zero_is_empty(void) {
    char buf[16] = "junk";
    display_format_next_alarm(buf, sizeof(buf), 0);
    TEST_ASSERT_EQUAL_STRING("", buf);
}

/* The one 12-hour formatter: the main header, the alarm screen and the marker
   all go through it. */
void test_format_clock_12h(void) {
    char buf[16];
    struct tm tm = {0};
    const struct {
        int h, m;
        const char *plain, *ampm;
    } C[] = {{0, 0, "12:00", "12:00 AM"},  {6, 45, "6:45", "6:45 AM"}, {11, 59, "11:59", "11:59 AM"},
             {12, 0, "12:00", "12:00 PM"}, {13, 5, "1:05", "1:05 PM"}, {23, 59, "11:59", "11:59 PM"}};
    for (unsigned i = 0; i < sizeof(C) / sizeof(C[0]); i++) {
        tm.tm_hour = C[i].h;
        tm.tm_min = C[i].m;
        display_format_clock_12h(buf, sizeof(buf), &tm, false);
        TEST_ASSERT_EQUAL_STRING(C[i].plain, buf);
        display_format_clock_12h(buf, sizeof(buf), &tm, true);
        TEST_ASSERT_EQUAL_STRING(C[i].ampm, buf);
    }
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_format_next_alarm);
    RUN_TEST(test_format_next_alarm_zero_is_empty);
    RUN_TEST(test_format_clock_12h);
    RUN_TEST(test_break_chip_is_minutes_and_seconds);
    RUN_TEST(test_break_chip_stays_in_minutes_past_an_hour);
    RUN_TEST(test_break_chip_clamps_at_zero);
    RUN_TEST(test_format_hm_drops_the_seconds);
    RUN_TEST(test_format_hm_clamps_at_zero);
    RUN_TEST(test_swap_hint_truncates_to_the_width_budget);
    RUN_TEST(test_swap_hint_passes_short_names_through);
    RUN_TEST(test_swap_hint_handles_no_name);
    RUN_TEST(test_swap_hint_respects_a_small_buffer);
    RUN_TEST(test_version_truncates_to_the_display_budget);
    RUN_TEST(test_version_passes_short_strings_through);
    RUN_TEST(test_version_handles_no_version);
    RUN_TEST(test_version_respects_a_small_buffer);
    RUN_TEST(test_mode_line_extra_timer_without_completions);
    RUN_TEST(test_mode_line_extra_timer_with_completions);
    RUN_TEST(test_mode_line_non_reloadable_never_shows_counter);
    RUN_TEST(test_mode_line_truncates_cleanly_in_small_buffer);
    RUN_TEST(test_mode_line_carries_the_days_adjustment);
    RUN_TEST(test_day_line_without_an_adjustment_is_unchanged);
    RUN_TEST(test_day_line_reports_a_deduction_against_the_days_default);
    RUN_TEST(test_day_line_reports_a_grant_with_an_explicit_plus);
    RUN_TEST(test_day_line_never_renders_an_empty_parenthetical);
    RUN_TEST(test_day_line_truncates_cleanly_in_a_small_buffer);
    RUN_TEST(test_day_line_suffix_does_not_fit_at_all);
    RUN_TEST(test_format_lines_with_a_zero_length_buffer_touch_nothing);
    RUN_TEST(test_bar_is_full_when_a_grant_pushes_remaining_past_the_base);
    RUN_TEST(test_bar_is_empty_when_a_deduction_emptied_the_day);
    RUN_TEST(test_bar_full_when_remaining_equals_allocation);
    RUN_TEST(test_bar_full_when_remaining_exceeds_allocation);
    RUN_TEST(test_bar_zero_when_expired);
    RUN_TEST(test_bar_zero_when_allocation_zero);
    RUN_TEST(test_bar_half_fill);
    RUN_TEST(test_bar_quarter_fill);
    RUN_TEST(test_bar_just_expired);
    RUN_TEST(test_format_hours_minutes_seconds);
    RUN_TEST(test_format_minutes_and_seconds);
    RUN_TEST(test_format_shows_zero_when_expired);
    RUN_TEST(test_format_1_min_30_sec);
    RUN_TEST(test_countdown_under_an_hour_is_minutes_and_seconds);
    RUN_TEST(test_countdown_switches_to_hours_exactly_at_one_hour);
    RUN_TEST(test_countdown_covers_the_longest_break);
    RUN_TEST(test_countdown_clamps_at_zero_and_truncates_to_the_buffer);
    RUN_TEST(test_invert_byte_cols_middle_column);
    RUN_TEST(test_invert_byte_cols_full_width);
    RUN_TEST(test_invert_byte_cols_clamps_out_of_range);
    RUN_TEST(test_battery_icon_boundaries);
    RUN_TEST(test_button_b_shows_play_when_idle);
    RUN_TEST(test_button_b_shows_play_when_paused);
    RUN_TEST(test_button_b_resumes_a_paused_reloadable_slot);
    RUN_TEST(test_button_b_shows_play_on_the_screen_after_a_reload);
    RUN_TEST(test_button_b_hidden_when_idle_and_start_refused);
    RUN_TEST(test_button_b_hidden_when_paused_and_start_refused);
    RUN_TEST(test_button_b_shows_pause_when_running);
    RUN_TEST(test_button_b_pause_is_never_gated);
    RUN_TEST(test_button_b_shows_reload_when_expired_and_reloadable);
    RUN_TEST(test_button_b_reload_ignores_the_start_gate);
    RUN_TEST(test_button_b_hidden_when_expired_and_not_reloadable);
    RUN_TEST(test_button_b_hidden_during_break);
    RUN_TEST(test_invert_dirty_rows_only_touches_changed_rows);
    RUN_TEST(test_invert_dirty_rows_clamps_range);
    RUN_TEST(test_invert_dirty_rows_no_change_returns_zero);
    RUN_TEST(test_chore_mode_outranks_the_break_screen);
    RUN_TEST(test_a_running_timer_falls_back_to_the_timer_screen);
    RUN_TEST(test_no_configured_chores_never_paints_the_checklist);
    RUN_TEST(test_an_out_of_range_mode_byte_paints_the_timer_screen);
    RUN_TEST(test_chore_rows_draw_their_own_ack_bits);
    RUN_TEST(test_a_stale_bit_above_the_count_never_draws_a_tick);
    RUN_TEST(test_a_row_index_past_the_hardware_cap_is_refused);
    RUN_TEST(test_chore_count_reads_n_of_the_configured_length);
    RUN_TEST(test_chore_count_follows_a_shorter_list);
    RUN_TEST(test_chore_count_with_a_zero_length_buffer_touches_nothing);
    RUN_TEST(test_chore_prompt_counts_what_is_done_not_what_is_left);
    RUN_TEST(test_chore_prompt_ticks_after_the_word_when_the_list_is_finished);
    RUN_TEST(test_chore_prompt_follows_a_shorter_list);
    RUN_TEST(test_chore_prompt_never_ticks_an_empty_list);
    RUN_TEST(test_chore_prompt_clamps_a_list_the_checklist_could_not_show);
    RUN_TEST(test_chore_prompt_longest_output_fits_sixteen_bytes);
    RUN_TEST(test_chore_prompt_with_a_zero_length_buffer_touches_nothing);
    RUN_TEST(test_unlocked_on_the_last_ack_before_the_latch_is_written);
    RUN_TEST(test_unlocked_stays_true_after_an_ack_is_toggled_back_off);
    RUN_TEST(test_no_chores_is_never_unlocked);
    RUN_TEST(test_unlocked_ignores_bits_above_the_configured_count);
    RUN_TEST(test_a_second_is_worth_the_same_pixels_on_both_sides_of_the_boundary);
    RUN_TEST(test_the_free_tranche_is_not_rescaled_to_its_own_width);
    RUN_TEST(test_the_block_does_not_move_while_the_free_tranche_drains);
    RUN_TEST(test_a_gated_day_that_has_spent_nothing_fills_to_the_end_of_the_bar);
    RUN_TEST(test_an_idle_gated_day_fills_the_free_tranche_and_not_the_block);
    RUN_TEST(test_the_fill_never_reaches_into_the_locked_block);
    RUN_TEST(test_nothing_withheld_leaves_the_bar_exactly_as_it_was);
    RUN_TEST(test_the_block_vanishes_when_the_day_releases);
    RUN_TEST(test_a_fully_gated_day_has_no_draining_region);
    RUN_TEST(test_withholding_past_the_day_cannot_overrun_the_bar);
    RUN_TEST(test_a_zero_allocation_splits_nothing);
    RUN_TEST(test_a_sub_pixel_withholding_draws_no_block);
    RUN_TEST(test_the_locked_label_names_the_acks_and_the_withheld_minutes);
    RUN_TEST(test_the_narrower_rungs_drop_words_and_never_figures);
    RUN_TEST(test_the_rungs_are_ordered_widest_first);
    RUN_TEST(test_a_fully_gated_day_says_what_the_chores_unlock);
    RUN_TEST(test_the_locked_label_counts_only_configured_acks);
    RUN_TEST(test_the_locked_label_respects_a_small_buffer);
    RUN_TEST(test_every_partial_gets_the_ghost_clean_pass);
#ifndef CONFIG_MAGTAG_FULL_REFRESH_EVERY_N
    RUN_TEST(test_the_host_fallback_cadence_is_every_tenth_paint);
#endif
    RUN_TEST(test_the_plan_display_c_calls_follows_the_macro);
    RUN_TEST(test_the_cadence_is_n_minus_one_partials_then_a_full_for_any_n);
    RUN_TEST(test_n_of_one_makes_every_paint_full);
    RUN_TEST(test_n_of_zero_reads_as_every_paint_full);
    RUN_TEST(test_a_counter_at_or_past_n_lands_on_a_full_and_rearms);
    RUN_TEST(test_a_saturated_counter_does_not_wrap_past_the_full);
    RUN_TEST(test_a_cadence_restarted_from_zero_runs_a_whole_cycle);
    RUN_TEST(test_a_forced_full_is_full_zeroes_the_count_and_clears_the_flag_at_any_n);
    RUN_TEST(test_a_takeover_paint_is_full_zeroes_the_count_and_leaves_the_flag_alone);
    RUN_TEST(test_a_cadence_paint_over_a_takeover_is_full_and_consumes_the_flag);
    RUN_TEST(test_a_cadence_paint_with_no_takeover_is_exactly_the_plan);
    RUN_TEST(test_the_decision_display_c_calls_follows_the_macro);
    RUN_TEST(test_the_cadence_full_refresh_never_also_asks_to_ghost_clean);
    RUN_TEST(test_the_plan_resumes_a_cadence_already_part_way_through);
    RUN_TEST(test_a_counter_already_past_the_threshold_refreshes_and_rearms);
    return UNITY_END();
}
