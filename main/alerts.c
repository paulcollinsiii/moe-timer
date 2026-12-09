/* Audible alert engine, moved from main.c: one loop for every alert
   (expiry, break start, bed time, locate) — drain the press latch so
   only presses AFTER the alarm dismiss it, pulse the NeoPixels, run the
   audio pattern on its own short task, and poll for dismissal — latched
   taps of any length count, the level scan catches a button already held
   down through the drain. Alert-class, so it fires during quiet hours. */
#include "alerts.h"

#include <stddef.h>
#include <time.h>

#include "alarm_ramp.h"
#include "audio.h"
#include "buttons.h"
#include "neopixel.h"

#ifndef NATIVE
#include "esp_log.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"
#include "sdkconfig.h" /* the two alarm-length Kconfig ints below */
#else
/* The host build has no FreeRTOS and no sdkconfig.h. The three RTOS calls
   the alert loop makes are declared here and defined by the suite
   (test/test_alerts), which models them cooperatively; the two Kconfig
   ints arrive as -D from test/CMakeLists.txt.

   The log macros discard their varargs, so any function call made inside
   a log argument would be invisible to every host test. All six call
   sites in this file pass constants or already-computed values — keep it
   that way, or a side effect smuggled in as a %d argument would run on
   device and be unobservable here. */
typedef unsigned int TickType_t;
typedef void *TaskHandle_t;
typedef void (*TaskFunction_t)(void *);
#define pdPASS 1
#define pdMS_TO_TICKS(ms) (ms)
int xTaskCreate(TaskFunction_t fn, const char *name, unsigned int stack, void *arg, unsigned int prio,
                TaskHandle_t *created);
void vTaskDelay(TickType_t ticks);
void vTaskDelete(TaskHandle_t task);
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#endif

static const char *TAG = "alerts";

typedef struct {
    uint8_t r, g, b;        /* alert pulse colour */
    void (*audio_fn)(void); /* blocking beep pattern, stop-flag aware */
    int max_poll_iters;     /* 100 ms each; cap slightly past the audio */
    const char *task_name;
    const char *dismiss_log;
} alert_pattern_t;

static volatile bool s_audio_done;
static volatile bool s_audio_task_exited;
static const alert_pattern_t *s_alert_active; /* set before the task spawns */

static void alert_audio_task(void *arg) {
    (void)arg;
    s_alert_active->audio_fn();
    s_audio_done = true;
    /* Exit ack LAST: once set, the DAC is free and run_alert may spawn
       the next audio task (locate loops alerts back-to-back). */
    s_audio_task_exited = true;
    vTaskDelete(NULL);
}

/* Returns true when a button dismissed the alert (vs. audio running out). */
static bool run_alert(const alert_pattern_t *p) {
    s_alert_active = p;
    s_audio_done = false;
    s_audio_task_exited = false;
    buttons_take_pressed();                       /* drain: a press from BEFORE the alarm must not pre-dismiss it */
    neopixel_alert_pulse_begin(p->r, p->g, p->b); /* task + teardown owned by the module */
    /* DAC write path is deeper than the old LEDC one. On create failure
       the alert runs visual-only: the poll loop still caps the pulse and
       a button still dismisses it. */
    if (xTaskCreate(alert_audio_task, p->task_name, 3072, NULL, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "audio task create failed - visual-only alert");
        s_audio_task_exited = true; /* nothing to join below */
    }
    bool dismissed = false;
    for (int i = 0; i < p->max_poll_iters && !s_audio_done && !dismissed; i++) {
        dismissed = buttons_take_pressed() != 0 || buttons_scan_held() != 0;
        if (dismissed) {
            ESP_LOGI(TAG, "%s", p->dismiss_log);
            break;
        }
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    audio_stop();
    neopixel_alert_pulse_end();
    /* Join the audio task (bounded): a fixed grace raced the audio task's
       exit — locate loops back into run_alert immediately, and a stale
       task's s_audio_done = true would instantly end the NEXT alert while
       both tasks drive the DAC. The stop-flag-aware patterns exit within
       one beep segment; 2 s is generous. */
    for (int i = 0; i < 20 && !s_audio_task_exited; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!s_audio_task_exited) {
        ESP_LOGW(TAG, "audio task did not exit after stop");
    }
    return dismissed;
}

/* Expiry: red, self-terminates after the configured cycles (3 s each). */
static const alert_pattern_t ALERT_PAT_EXPIRY = {
    .r = 248,
    .g = 0,
    .b = 0,
    .audio_fn = audio_beep_sequence,
    .max_poll_iters = CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES * 30 + 10,
    .task_name = "beep",
    .dismiss_log = "Alert dismissed by button",
};

/* Break start: cyan — matches the BREAK identity (~2.2 s per cycle). */
static const alert_pattern_t ALERT_PAT_BREAK = {
    .r = 0,
    .g = 150,
    .b = 220,
    .audio_fn = audio_break_alarm,
    .max_poll_iters = CONFIG_MAGTAG_BREAK_ALARM_CYCLES * 22 + 10,
    .task_name = "brk_alarm",
    .dismiss_log = "Break alarm silenced by button",
};

/* Locate: red, one beep sequence per run_alert call — looped by
   alert_run_locate until dismissed or timed out. Classic beeps at max
   volume regardless of the configured tone/volume: it exists to be
   found. */
static const alert_pattern_t ALERT_PAT_LOCATE = {
    .r = 248,
    .g = 0,
    .b = 0,
    .audio_fn = audio_locate_alarm,
    .max_poll_iters = 40,
    .task_name = "locate",
    .dismiss_log = "Locate dismissed by button",
};

/* Bed time: purple, break-alarm length; only fires when the crossing
   interrupts a RUNNING timer or an in-progress BREAK. A button press
   silences the audio - the lock itself has nothing to dismiss (buttons
   are not wake sources afterwards). */
static const alert_pattern_t ALERT_PAT_BEDTIME = {
    .r = 120,
    .g = 0,
    .b = 200,
    .audio_fn = audio_bedtime_alarm,
    .max_poll_iters = CONFIG_MAGTAG_BREAK_ALARM_CYCLES * 50 + 10,
    .task_name = "bed_alarm",
    .dismiss_log = "Bed time alarm silenced by button",
};

bool alert_run(alert_kind_t kind) {
    switch (kind) {
        case ALERT_BREAK:
            return run_alert(&ALERT_PAT_BREAK);
        case ALERT_BEDTIME:
            return run_alert(&ALERT_PAT_BEDTIME);
        case ALERT_EXPIRY:
        default:
            return run_alert(&ALERT_PAT_EXPIRY);
    }
}

/* Installed once at boot by main.c, which owns the esp_timer handle
   behind it. NULL until then, and NULL for good if the install is ever
   dropped — hence the guard and the warning at each use, which is the only
   trace a forgotten install leaves. Used by locate and the alarm ring. */
static void (*s_extend_awake)(int seconds);

void alerts_set_extend_awake(void (*cb)(int seconds)) {
    s_extend_awake = cb;
}

/* ---- the alarm-clock ring -------------------------------------------------

   Its own loop rather than a run_alert pattern: it rings until a CAP
   (minutes, not a pattern length), restarts the tone each time it finishes,
   and tells B from D, where every other alert is dismissed by any button.
   It shares the audio task and the pulse teardown with run_alert. */

#define ALARM_POLL_MS 100
/* The awake failsafe is pushed out by the cap plus the ordinary awake budget:
   after a full ring (and its repaints, and the wake's tail) the wake still has
   what an ordinary wake has, rather than a minute. */
#define ALARM_EXTEND_MARGIN_SEC CONFIG_MAGTAG_MAX_AWAKE_SEC

#define ALARM_BREATH_PERIOD_MS 4000

static int s_alarm_tone;
/* The ramp volume at this poll, written by the poll loop (from the time since
   the RING began, so a restarted tone does not restart the ramp) and read by the
   audio task before every chunk. Static, not the caller's: an audio task that
   outlives a timed-out join must never read a dead frame. Only the alarm's own
   play is handed it; every other alert plays at the Alert volume. */
static volatile int s_alarm_vol;

/* One pass of the captured tone at the live ramp volume. Not the Alert volume:
   the alarm has its own ramp. */
static void alarm_audio_once(void) {
    audio_play_tone_live(s_alarm_tone, &s_alarm_vol);
}

/* Only the fields the ring reads are set (the colour is the look's, set at
   begin): the cap and the dismiss log are the loop's, not the pattern's. */
static const alert_pattern_t ALERT_PAT_ALARM = {
    .audio_fn = alarm_audio_once,
    .task_name = "alarm",
};

#define ALARM_BTN_ALL ((uint8_t)((1u << BTN_A) | (1u << BTN_B) | (1u << BTN_C) | (1u << BTN_D)))

/* Start one more pass of the tone. False when the task could not be created
   (the ring then continues visually only, and is not retried every poll). */
static bool alarm_spawn_audio(void) {
    s_audio_done = false;
    s_audio_task_exited = false;
    if (xTaskCreate(alert_audio_task, ALERT_PAT_ALARM.task_name, 3072, NULL, 5, NULL) != pdPASS) {
        ESP_LOGW(TAG, "alarm audio task create failed - visual-only ring");
        s_audio_task_exited = true;
        return false;
    }
    return true;
}

alarm_ring_result_t alert_run_alarm(int tone, uint32_t cap_ms, const alarm_look_t *look) {
    /* Before the first pulse, as in alert_run_locate: a ring the failsafe
       has already cut short cannot be rescued by extending it afterwards.
       s_extend_awake is installed by main.c; NULL is the same safe no-op. */
    if (s_extend_awake != NULL) {
        s_extend_awake((int)(cap_ms / 1000) + ALARM_EXTEND_MARGIN_SEC);
    } else {
        ESP_LOGW(TAG, "Alarm: no awake extender installed - ring may be cut short");
    }
    s_alarm_tone = tone;
    s_alarm_vol = alarm_ramp_volume(look->vol_start, look->vol_max, look->ramp_s, 0);
    s_alert_active = &ALERT_PAT_ALARM;
    buttons_take_pressed(); /* drain: a press from BEFORE the ring must not pre-answer it */
    neopixel_alert_pulse_begin((uint8_t)(look->led_rgb >> 16), (uint8_t)(look->led_rgb >> 8), (uint8_t)look->led_rgb);
    bool audio_ok = alarm_spawn_audio();
    alarm_ring_result_t result = ALARM_RES_TIMEOUT;
    for (uint32_t i = 0; i < cap_ms / ALARM_POLL_MS; i++) {
        const uint32_t elapsed_ms = i * ALARM_POLL_MS;
        s_alarm_vol = alarm_ramp_volume(look->vol_start, look->vol_max, look->ramp_s, elapsed_ms);
        neopixel_alert_pulse_level(alarm_led_level(look->vol_start, look->vol_max, look->ramp_s, elapsed_ms,
                                                   look->led_pct, ALARM_BREATH_PERIOD_MS));
        /* A and C are consumed here and dropped, so they neither answer the
           alarm nor stay latched for the next wake's drain. */
        uint8_t got = buttons_take_pressed_mask(ALARM_BTN_ALL);
        if (got & (1u << BTN_D)) {
            result = ALARM_RES_DISMISS;
            break;
        }
        if (got & (1u << BTN_B)) {
            result = ALARM_RES_SNOOZE;
            break;
        }
        /* The previous pass has fully exited (the DAC is free): start the next. */
        if (audio_ok && s_audio_done && s_audio_task_exited)
            audio_ok = alarm_spawn_audio();
        vTaskDelay(pdMS_TO_TICKS(ALARM_POLL_MS));
    }
    ESP_LOGI(TAG, "Alarm ring ended (result %d)", (int)result);
    audio_stop();
    neopixel_alert_pulse_end();
    /* Join the audio task (bounded), as run_alert does: the next ring or
       alert must not start while a stale task still drives the DAC. */
    for (int i = 0; i < 20 && !s_audio_task_exited; i++) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }
    if (!s_audio_task_exited) {
        ESP_LOGW(TAG, "alarm audio task did not exit after stop");
    }
    return result;
}

#define LOCATE_MAX_SEC 600

void alert_run_locate(void) {
    ESP_LOGI(TAG, "Locate: alarming until dismissed (<= %d s)", LOCATE_MAX_SEC);
    /* Before the first pulse, not after: an alarm the failsafe has already
       cut short cannot be rescued by extending it afterwards. */
    if (s_extend_awake != NULL) {
        s_extend_awake(LOCATE_MAX_SEC + 60);
    } else {
        ESP_LOGW(TAG, "Locate: no awake extender installed - alarm may be cut short");
    }
    int64_t start = (int64_t)time(NULL);
    bool dismissed = false;
    while (!dismissed && (int64_t)time(NULL) - start < LOCATE_MAX_SEC) {
        dismissed = run_alert(&ALERT_PAT_LOCATE);
    }
    neopixel_stop();
    ESP_LOGI(TAG, "Locate: %s", dismissed ? "dismissed" : "timed out");
}
