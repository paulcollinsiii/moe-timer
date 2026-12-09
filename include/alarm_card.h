/* The Good-morning card: what HA publishes (retained, magtag/<id>/card), how
 * the device keeps it, and the built-in card it falls back to. Pure C, host-tested
 * (the NVS blob goes through nvs_config).
 *
 * Payload: {"title": "...", "lines": ["...", ...], "icon": "<HA condition>",
 * "temp": "..."}. A card is refused whole above ALARM_CARD_JSON_MAX bytes (the
 * window gives it its own receive slot of that size). Text is clipped to the
 * slot it is drawn in; lines past the fifth are dropped; an icon that is not an HA
 * weather condition draws no icon.
 *
 * A card is FRESH when it was received since today's pre-alarm window opened
 * (alarm_card_fresh). The broker re-delivers the retained card to every
 * window, so alarm_card_store() stamps `received` only when the content CHANGED
 * (every field but `received`): an unchanged card keeps its old stamp, stays
 * stale, and costs no flash write. HA has to publish a card that differs each
 * morning (docs/home_assistant/configuring.md). */
#ifndef ALARM_CARD_H
#define ALARM_CARD_H

#include <stdbool.h>
#include <stdint.h>

#include "schedule.h" /* day_type_t */

#define ALARM_CARD_JSON_MAX 512
#define ALARM_CARD_TITLE_MAX 24
#define ALARM_CARD_LINE_MAX 28
#define ALARM_CARD_LINES 5
#define ALARM_CARD_TEMP_MAX 7

typedef enum {
    WX_NONE = 0,
    WX_CLEAR,
    WX_PARTLY,
    WX_CLOUDY,
    WX_RAIN,
    WX_SNOW,
    WX_STORM,
    WX_FOG,
    WX_WIND,
} wx_icon_t;

/* Stored as the NVS blob al_card: a layout change is a new size (test pins it)
   and alarm_card_load() refuses a blob of any other length. */
typedef struct {
    char title[ALARM_CARD_TITLE_MAX + 1];
    char lines[ALARM_CARD_LINES][ALARM_CARD_LINE_MAX + 1];
    uint8_t n_lines;
    wx_icon_t icon;
    char temp[ALARM_CARD_TEMP_MAX + 1];
    uint32_t received; /* wall time the window took it, 0 = never */
} alarm_card_t;

/* Parse a card payload. False when it is not a JSON object, or has neither a
   title nor a line (an icon alone is nothing to show). `out` is then
   unspecified. */
bool alarm_card_parse(const char *json, uint32_t now, alarm_card_t *out);

/* Received at or after the moment today's pre-alarm window opened. */
bool alarm_card_fresh(const alarm_card_t *c, uint32_t prealarm_window_start);

/* The built-in card: day type, today's screen-time allowance and the chores
   to do (no line when there are none). */
void alarm_card_fallback(alarm_card_t *out, day_type_t dt, uint32_t alloc_min, uint8_t chores);

/* Parse `json` and keep it as the stored card (NVS). False, and the old card
   stays, when it does not parse or the write fails. */
bool alarm_card_store(const char *json, uint32_t now);

/* The stored card. False when there is none, or the blob is not this layout. A
   blob of the right length is made drawable (terminated, counts in range). */
bool alarm_card_load(alarm_card_t *out);

#endif
