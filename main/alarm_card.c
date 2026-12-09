#include "alarm_card.h"

#include <stdio.h>
#include <string.h>

#include "cJSON.h"
#include "nvs_config.h"

/* HA's weather condition states, as the card's "icon" field carries them. */
static const struct {
    const char *state;
    wx_icon_t icon;
} WX_STATES[] = {
    {"sunny", WX_CLEAR},
    {"clear-night", WX_CLEAR},
    {"partlycloudy", WX_PARTLY},
    {"cloudy", WX_CLOUDY},
    {"rainy", WX_RAIN},
    {"pouring", WX_RAIN},
    {"snowy", WX_SNOW},
    {"snowy-rainy", WX_SNOW},
    {"hail", WX_SNOW},
    {"lightning", WX_STORM},
    {"lightning-rainy", WX_STORM},
    {"exceptional", WX_STORM},
    {"fog", WX_FOG},
    {"windy", WX_WIND},
    {"windy-variant", WX_WIND},
};

static wx_icon_t icon_for(const cJSON *item) {
    if (!cJSON_IsString(item))
        return WX_NONE;
    for (unsigned i = 0; i < sizeof WX_STATES / sizeof WX_STATES[0]; i++) {
        if (strcmp(item->valuestring, WX_STATES[i].state) == 0)
            return WX_STATES[i].icon;
    }
    return WX_NONE;
}

/* Copy at most `max` bytes of `src`, never ending inside a UTF-8 character
   (a continuation byte is 10xxxxxx). */
static void clip_copy(char *dst, size_t max, const char *src) {
    size_t n = strlen(src);
    if (n > max) {
        n = max;
        while (n > 0 && ((unsigned char)src[n] & 0xC0) == 0x80)
            n--;
    }
    memcpy(dst, src, n);
    dst[n] = '\0';
}

bool alarm_card_parse(const char *json, uint32_t now, alarm_card_t *out) {
    if (json == NULL || out == NULL)
        return false;
    cJSON *root = cJSON_Parse(json);
    if (!cJSON_IsObject(root)) {
        cJSON_Delete(root);
        return false;
    }
    memset(out, 0, sizeof *out); /* the blob is written whole: no stray padding */
    const cJSON *title = cJSON_GetObjectItemCaseSensitive(root, "title");
    if (cJSON_IsString(title))
        clip_copy(out->title, ALARM_CARD_TITLE_MAX, title->valuestring);
    const cJSON *lines = cJSON_GetObjectItemCaseSensitive(root, "lines");
    const cJSON *line;
    cJSON_ArrayForEach(line, lines) {
        if (out->n_lines >= ALARM_CARD_LINES)
            break; /* the rest do not fit the screen */
        if (cJSON_IsString(line))
            clip_copy(out->lines[out->n_lines++], ALARM_CARD_LINE_MAX, line->valuestring);
    }
    out->icon = icon_for(cJSON_GetObjectItemCaseSensitive(root, "icon"));
    const cJSON *temp = cJSON_GetObjectItemCaseSensitive(root, "temp");
    if (cJSON_IsString(temp))
        clip_copy(out->temp, ALARM_CARD_TEMP_MAX, temp->valuestring);
    out->received = now;
    cJSON_Delete(root);
    return out->title[0] != '\0' || out->n_lines != 0;
}

/* No slack for a clock step, on purpose. alarm_prewake_due() passes only at or
   after the window's start, and the stamp is read inside the window, so a card
   fails this only if an NTP step moved the clock back by more than the time since
   the start. The cost is the built-in card for one morning: the harmless failure. */
bool alarm_card_fresh(const alarm_card_t *c, uint32_t prealarm_window_start) {
    return c->received != 0 && c->received >= prealarm_window_start;
}

void alarm_card_fallback(alarm_card_t *out, day_type_t dt, uint32_t alloc_min, uint8_t chores) {
    memset(out, 0, sizeof *out);
    snprintf(out->title, sizeof out->title, "Good morning");
    snprintf(out->lines[out->n_lines++], sizeof out->lines[0], "%s", schedule_day_type_name(dt));
    /* The hours are bounded (the allocation is a few hours at most) so the
       line provably fits its slot. */
    const unsigned h = (alloc_min / 60) % 1000;
    const unsigned m = alloc_min % 60;
    if (h == 0)
        snprintf(out->lines[out->n_lines++], sizeof out->lines[0], "Screen time %u min", m);
    else if (m == 0)
        snprintf(out->lines[out->n_lines++], sizeof out->lines[0], "Screen time %u h", h);
    else
        snprintf(out->lines[out->n_lines++], sizeof out->lines[0], "Screen time %u h %u min", h, m);
    if (chores != 0)
        snprintf(out->lines[out->n_lines++], sizeof out->lines[0], "%u chore%s to do", (unsigned)chores,
                 chores == 1 ? "" : "s");
}

bool alarm_card_store(const char *json, uint32_t now) {
    alarm_card_t c;
    if (!alarm_card_parse(json, now, &c))
        return false;
    /* The same card again (HA's retained one, delivered by every window) is not a
       new card: it keeps its old `received`, so yesterday's stays stale, and costs
       no flash write. Both blobs are written whole (memset), so the compare is
       over every field but `received`. */
    alarm_card_t old;
    if (alarm_card_load(&old)) {
        old.received = c.received;
        if (memcmp(&old, &c, sizeof c) == 0)
            return true;
    }
    return nvs_config_set_alarm_card(&c, sizeof c) == ESP_OK;
}

bool alarm_card_load(alarm_card_t *out) {
    size_t len = sizeof *out;
    if (nvs_config_get_alarm_card(out, &len) != ESP_OK || len != sizeof *out)
        return false;
    /* Right length is not proof of shape (flash this module did not just
       write): make it drawable. */
    out->title[ALARM_CARD_TITLE_MAX] = '\0';
    for (unsigned i = 0; i < ALARM_CARD_LINES; i++)
        out->lines[i][ALARM_CARD_LINE_MAX] = '\0';
    out->temp[ALARM_CARD_TEMP_MAX] = '\0';
    if (out->n_lines > ALARM_CARD_LINES)
        out->n_lines = ALARM_CARD_LINES;
    if ((unsigned)out->icon > (unsigned)WX_WIND)
        out->icon = WX_NONE;
    return true;
}
