/* The wake orchestration, lifted out of main.c so its edges carry tests.
   What each entry point guarantees, and why, is in wake_flow.h; what
   lives here is the flow. */
#include "wake_flow.h"

#include "alarm_ring.h"
#include "alarm_sched.h"
#include "alerts.h"
#include "app_state.h"
#include "audio.h"
#include "batt_night.h"
#include "battery.h"
#include "bedtime.h"
#include "button_actions.h"
#include "button_latch.h"
#include "buttons.h"
#include "chore_store.h" /* chore_store_load_names(): the strip's row count */
#include "chores.h"      /* chores_is_acked(): the summary's chores_done */
#include "config_cache.h"
#include "display.h"
#include "hal_time.h"
#include "light.h"
#include "lock_gate.h"
#include "mqtt_ha.h"
#include "neopixel.h"
#include "net_apply.h"
#include "net_window.h"
#include "ntp.h" /* NTP_SYNC_TIMEOUT_MS: the event window's bound */
#include "nvs_config.h"
#include "nvs_defaults.h"
#include "ota_flow.h"
#include "ota_policy.h" /* OTA_ALARM_GUARD_SEC */
#include "ota_task.h"
#include "setup_screens.h" /* setup_screens_render_release_hint() */
#include "setup_session.h"
#include "setup_trigger.h"
#include "sleep_plan.h"
#include "status_led.h"
#include "time_util.h"
#include "timer.h"
#include "timer_persist.h"
#include "tones.h" /* REWARD_TONE_MAX_MS: the chime blocks inside the gesture */
#include "wake_policy.h"
#include "wifi_session.h" /* WIFI_SESSION_CONNECT_TIMEOUT_MS: the event window's bound */

#ifndef NATIVE
#include "esp_app_desc.h" /* esp_app_get_description(), for the stat snapshot */
#include "esp_attr.h"     /* RTC_DATA_ATTR */
#include "esp_bit_defs.h" /* BIT() */
#include "esp_log.h"
#include "esp_sleep.h"  /* esp_sleep_source_t, for the wake-cause decode */
#include "esp_system.h" /* esp_reset_reason() */
#else
/* The host build has no esp_system.h; wake_flow.h only pulls it in on
   device. The reset reason gates the render-grid wait, so the suite has
   to be able to answer it. */
esp_reset_reason_t esp_reset_reason(void);

/* Nor esp_app_desc.h. The stat snapshot publishes the running firmware
   version, so the suite has to be able to answer this too; the struct
   itself is the host shim in test/mocks/esp_compat.h, alongside the
   reset-reason enum, because the stub has to name the type before this
   file is included. */
const esp_app_desc_t *esp_app_get_description(void);

/* Wake causes, in ESP-IDF's declaration order so the bit positions match
   the real enum (esp_sleep.h) — the same arrangement esp_compat.h uses
   for the reset reasons. Trimmed to what the decode names; the causes
   this device cannot produce (touchpad, ULP, UART, BT) exist only on
   silicon and would land on the same tick arm there.

   Note what the suite can and cannot prove with these: the DECODE is
   tested here, but no test can catch a wrong VALUE, because it reads the
   constant from this same enum and drift moves both sides of the
   comparison together. That gap is closed by the _Static_assert below,
   not by a test — do not renumber these without reading it. */
typedef enum {
    ESP_SLEEP_WAKEUP_UNDEFINED = 0,
    ESP_SLEEP_WAKEUP_ALL,
    ESP_SLEEP_WAKEUP_EXT0,
    ESP_SLEEP_WAKEUP_EXT1,
    ESP_SLEEP_WAKEUP_TIMER,
} esp_sleep_source_t;
#define BIT(nr) (1UL << (nr))

/* These discard their varargs, which is only half the story: on DEVICE
   ESP_LOGx also wraps its arguments in a compile-time level guard, so a
   call left in a log argument stops being executed there too as soon as
   the level is compiled out. Host and device agree by accident, which is
   why no test and no differential sweep can see it.
   The census that used to live here — seven pure reads, maintained by
   hand, and never propagated to the other files that needed it — has been
   replaced by scripts/check-log-args.py, which refuses the whole class at
   pre-commit time and carries the allowlist. There is nothing to keep in
   step here any more: put a call in a log argument and the hook says so. */
#define ESP_LOGD(tag, ...) ((void)(tag))
#define ESP_LOGI(tag, ...) ((void)(tag))
#define ESP_LOGW(tag, ...) ((void)(tag))
#define ESP_LOGE(tag, ...) ((void)(tag))
#endif

/* Deliberately OUTSIDE the split above, which is what makes it a pin
   rather than a restatement: on device this checks the real esp_sleep.h,
   on host it checks the fallback, and both are held to the same numbers.
   The suite alone cannot catch a wrong constant — it takes
   BIT(ESP_SLEEP_WAKEUP_EXT1) from the same enum as the decode, so drift
   moves both sides of the comparison together and every wake-cause test
   keeps passing while asserting the inverse of what the silicon does.
   Values are esp_sleep.h's as of IDF 6.0.3. If IDF ever renumbers, the
   firmware build is where you want to find out. */
_Static_assert(ESP_SLEEP_WAKEUP_EXT1 == 3, "wake-cause decode assumes IDF's numbering; host fallback mirrors it");
_Static_assert(ESP_SLEEP_WAKEUP_TIMER == 4, "wake-cause decode assumes IDF's numbering; host fallback mirrors it");

/* IDLE shows only the clock — sync on the menuconfig cadence (default
   hourly) instead of every 10 min. The S2 has no crystal-backed RTC; its
   RC-oscillator timekeeping can drift minutes/day, so don't set this too
   long. The fallback matches the Kconfig default and only ever applies to
   the host build, which has no sdkconfig — same shape timer_defs.c uses
   for its slot definitions. */
#ifndef CONFIG_MAGTAG_IDLE_SYNC_INTERVAL_MIN
#define CONFIG_MAGTAG_IDLE_SYNC_INTERVAL_MIN 60
#endif
#define IDLE_SYNC_INTERVAL_SEC (CONFIG_MAGTAG_IDLE_SYNC_INTERVAL_MIN * 60)

static const char *TAG = "wake_flow";

/* The post-action render half, defined with the rest of the tail at the
   bottom of this file. Declared here because the break tail's press poll
   — which sits with the other guard-matrix entry points above it —
   reaches it after a dispatched press, and the tail in turn calls the
   expiry alert and the break-end drain that are declared further down.
   Returns the screen kind it built the frame for, which only the post-join
   re-render reads (finish_action_and_render_painting says why); the _as form is the
   chore tail's, which alone can know that a break end is already on the
   glass (wake_flow_repaint_chore_acks_until_quiet says why). */
static display_screen_t render_action_result(button_id_t btn, timer_state_t before, time_t now, bool selection_changed);
static display_screen_t render_action_result_as(button_id_t btn, timer_state_t before, time_t now,
                                                bool selection_changed, bool break_end_on_glass);

/* The Good-morning card, when this wake owes it: paints it (once) and says so.
   A button wake's render calls it in place of the timer screen. */
static bool wake_flow_card_paint_due(time_t now);
static bool wake_flow_card_holds_glass(time_t now);

/* The post-join repaint, shared by finish_action_and_render_painting and the owed
   publish window (both defined below). `shown` is the screen the paint
   before the join built its frame for, meaningful only when `have_shown`. */
static void wake_flow_repaint_after_join(timer_state_t painted, net_finish_t nf, bool have_shown,
                                         display_screen_t shown, bool force_full);
static bool wake_flow_mode_toggled_this_wake(void);

/* ---- one stats publish per timer event ---------------------------------

   (docs/planning/20261016.stats-publish-events.plan.md) The HA burndown
   charts move on pause, expiry, the chore-release edge and every start, and
   a publish is a network window whose stats snapshot is posted after the
   paint. The start and resume arm always opened such a window (before the
   paint, so the render has the corrected clock); everything else used to
   leave HA on its last sync, up to an hour stale.

   An event does not open a window where it happens. It marks the wake as
   OWING one, and a consumer opens it where that is safe: after the paint
   (radio TX must never overlap an e-ink refresh) and after any audio the
   event played (nor the amp — the expiry alert and the reward chime both
   block until the amp is off, and both run before the event is marked
   or before its consumer). A pause is therefore painted at once and
   published after.

   ONE EVENT, ONE WINDOW. The flag is a bool and not a count: two events
   in one wake (a pause and a release) share the first window that serves
   them, and a window that is ALREADY open when the consumer runs (the start
   arm's, a D-sync) is the publish — its snapshot is posted after the paint
   by the tail that opened it. Every consumer clears the flag before it
   looks at anything else, so a refusal cannot leave it owing into a later
   path of the same wake.

   REFUSALS STAND. A locked device (lock_gate_sleep_mode() != NORMAL) buys
   no event window — the lock gate owns the network there — and a spawn the
   platform refuses is fail-open exactly as the start arm's always was. */
static bool s_event_publish_owed;

static void wake_flow_owe_publish(void) {
    s_event_publish_owed = true;
}

/* The chore-release edge on a BUTTON wake is held back until the gesture's
   repaint-until-quiet loop has finished (wake_flow_repaint_chore_acks_until_quiet
   hands it over), so the release's window sits after the LAST paint of the
   gesture instead of between the first and the acks that follow it. Set by
   the button-wake handler only; every other wake owes the release at once. */
static bool s_gesture_defers_release_publish;
static bool s_release_publish_deferred;

/* End the deferral and owe what it held. Called by the gesture's last act
   and by the one path that sleeps before reaching it (the break branch of
   finish_or_break_painting). */
static void wake_flow_release_deferred_publish(void) {
    s_gesture_defers_release_publish = false;
    if (s_release_publish_deferred) {
        s_release_publish_deferred = false;
        wake_flow_owe_publish();
    }
}

/* THE COST OF ONE EVENT WINDOW, derived from the constants that bound it
   rather than restated: a working AP with SNTP unreachable spends the whole
   wifi connect and the whole SNTP wait (the NTP wait a release or start of
   a RUNNING timer blocks on is INSIDE this, not on top of it: both end when
   the task's sync settles), then the MQTT session: connect, the publish
   drain, the final drain, and the retained-message wait. At the shipped
   values that is 15 + 15 + 5 + 3 + 3 + 1.5 = 42.5 s. A dead AP costs
   WIFI_SESSION_CONNECT_TIMEOUT_MS and then nothing (the window ends there),
   which is why the figure above is the worst case and not wifi-down. */
#define WAKE_FLOW_EVENT_WINDOW_MS                                                             \
    ((uint32_t)WIFI_SESSION_CONNECT_TIMEOUT_MS + (uint32_t)NTP_SYNC_TIMEOUT_MS +              \
     (uint32_t)MQTT_HA_CONNECT_TIMEOUT_MS + 2u * (uint32_t)MQTT_HA_PUBLISH_DRAIN_TIMEOUT_MS + \
     (uint32_t)MQTT_HA_RETAINED_RX_TIMEOUT_MS)
/* A full refresh (~3 s, estimate) + the driver's 1 s minimum interval. */
#define WAKE_FLOW_WORST_PAINT_MS 4000u
/* The render-grid wait's bound (wake_flow_wait_for_render_grid's caller). */
#define WAKE_FLOW_GRID_WAIT_MAX_SEC 25
/* Windows one consumer may serve for one batch of debt: the window the event
   owes, plus ONE follow-up for what its own join raised (a B press in the
   join poll, an expiry alert the reconcile fired). Debt past that is left
   for the next sync. */
#define WAKE_FLOW_OWED_WINDOWS_MAX 2

/* When this wake began, so a follow-up window can ask whether the awake
   failsafe leaves it room (the first window is held to the budget asserts
   below; a follow-up is on top of them and admitted by headroom instead). */
static uint32_t s_wake_start_ms;

static bool wake_flow_headroom_for_window(void) {
    const uint32_t elapsed_ms = hal_time_now_ms() - s_wake_start_ms;
    return elapsed_ms + WAKE_FLOW_EVENT_WINDOW_MS + WAKE_FLOW_WORST_PAINT_MS <=
           (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u;
}

/* Open the window an event owes and, for a RUNNING timer, do what the
   start arm has always done once it is open: wait for the sync (seconds)
   and apply the measured step to the expiry, or leave the step for the
   finish when the sync settles late. A pause or an expiry has no countdown
   to correct and does not wait on NTP at all; ANY owed publish served while
   a timer is RUNNING (a chore release or a reload made next to a running
   extra, say) DOES wait, up to the sync's wifi + SNTP bound inside
   WAKE_FLOW_EVENT_WINDOW_MS, and shifts that timer's expiry.
   Shared by the start arm and by every owed publish, which is why a
   start's window and a start gap's window are the same code. */
static bool wake_flow_open_event_window(void) {
    if (!net_apply_open()) {
        return false;
    }
    if (timer_get_state() == TIMER_RUNNING) {
        if (net_window_wait_ntp()) {
            timer_shift_expiry(net_window_take_clock_step());
        } else {
            net_apply_note_start_unsynced();
        }
    }
    return true;
}

/* For a tail that posts the snapshot itself (finish_action_and_render_painting,
   the break-start branch of finish_or_break_painting): open the owed window, if any, so
   the tail's own post_stats / join serve it. */
static void wake_flow_open_owed_window(void) {
    if (!s_event_publish_owed) {
        return;
    }
    s_event_publish_owed = false;
    if (lock_gate_sleep_mode() != WAKE_SLEEP_NORMAL || net_window_active()) {
        return; /* a lock refuses; an open window is already the publish */
    }
    (void)wake_flow_open_event_window();
}

/* For a path with no tail of its own after the event: open, post, join —
   and then do what the tail does with the join's outcome, because the join
   runs the join poll and applies a config document, and both move the
   timer AFTER the paint this window followed. A B press in the poll or a
   config edit leaves the panel (and the LEDs) showing the old state, and
   the press raised a publish debt of its own that no consumer is left to
   serve. So: repaint when the state moved or the join says CHANGED (an
   ALERTED join already repainted, and must not fire twice), and serve the
   debt the join raised with a FOLLOW-UP window, at most
   WAKE_FLOW_OWED_WINDOWS_MAX - 1 of them and only while the awake failsafe
   leaves room. Debt left over (the cap, no headroom, a refused spawn or a
   lock) is not retried: it is cleared like every refusal, and the next
   sync's snapshot carries the state. */
static void wake_flow_publish_owed_window(void) {
    for (unsigned served = 0; served < WAKE_FLOW_OWED_WINDOWS_MAX; served++) {
        if (!s_event_publish_owed) {
            return;
        }
        s_event_publish_owed = false;
        if (served > 0 && !wake_flow_headroom_for_window()) {
            return;
        }
        if (lock_gate_sleep_mode() != WAKE_SLEEP_NORMAL || net_window_active()) {
            return;
        }
        if (!wake_flow_open_event_window()) {
            return;
        }
        wake_flow_post_stats_snapshot();
        const timer_state_t painted = timer_get_state();
        const net_finish_t nf = net_apply_finish();
        wake_flow_repaint_after_join(painted, nf, false, DISPLAY_SCREEN_MAIN, wake_flow_mode_toggled_this_wake());
    }
}

/* The NVS read is treated as "has one" on failure: a transient read error
   must not throw a provisioned device into a SoftAP session. Declared this
   early because the paint's status hint reads it too. */
static bool wake_flow_has_wifi_ssid(void) {
    char ssid[NVS_CONFIG_WIFI_SSID_BUF] = "";
    return nvs_config_get_wifi_ssid(ssid, sizeof ssid) != ESP_OK || ssid[0] != '\0';
}

/* The "WiFi failing" advice for a paint, or NULL. The SSID is read only once
   the failure count has crossed the threshold, so an ordinary paint pays no
   flash read for it. */
static const char *wake_flow_status_hint(void) {
    const uint32_t failures = timer_wifi_join_failures();
    if (!setup_trigger_wifi_failing_hint(failures))
        return NULL;
    return setup_trigger_status_hint(failures, wake_flow_has_wifi_ssid(), SETUP_TRIGGER_BOOT_WAKES_BUILD);
}

/* ---- the alarm clock's state and its one per-wake compute ---------------

   s_alarm is the ring state: its own struct, not rtc_state_t, so the day
   rollover's memset cannot reach a snoozed alarm. s_alarm_wake_wall is the next
   wall time the device must be awake for (0 = none): the sleep readings are
   gathered AFTER hal_nvs_close() and the settings live in NVS, so it is computed
   where NVS is still open and served to the planner as a plain value. RTC, so
   the sleep funnel, which also runs from the failsafe's esp_timer context, only
   ever reads it.

   s_alarm_cfg / s_alarm_next / s_alarm_day are the same compute's other
   outputs, for the ring decision (wake_flow_alarm_step). Plain statics: one
   wake is one boot, and the next wake computes again. */
static RTC_DATA_ATTR alarm_rtc_t s_alarm;
static RTC_DATA_ATTR uint32_t s_alarm_wake_wall;
/* The wake the SLEEP plans for: s_alarm_wake_wall, or the pre-alarm lead ahead
   of it (alarm_ring_plan_wall). Its own word because the OTA gate and the
   timer screen's marker must keep the alarm's instant, and the lead (a
   setting) is NVS, closed by the time the sleep is planned. */
static RTC_DATA_ATTR uint32_t s_alarm_plan_wall;
static alarm_cfg_t s_alarm_cfg;
static uint32_t s_alarm_next;
static alarm_day_cfg_t s_alarm_day;

/* Compute it. NVS must be open. The ring decision, the wake cache and the
   timer screen's marker all read what this stores; none of them computes
   again. A clock that was never set has no alarm (its "next" would be an
   instant in 1970), so it leaves no instance and an empty cache rather than a
   due instance nothing can ring: a gate that declines a due instance must
   never leave the wake planner aiming at it. */
static void wake_flow_alarm_refresh_wake(time_t now) {
    alarm_ring_guard(&s_alarm);
    alarm_cfg_load(&s_alarm_cfg);
    s_alarm_next = 0;
    if (time_util_clock_plausible(now)) {
        s_alarm_next =
            alarm_sched_next(&s_alarm_cfg, alarm_ring_sched_from(&s_alarm, now), schedule_get_day_type, &s_alarm_day);
    }
    s_alarm_wake_wall = alarm_ring_wake_wall(&s_alarm, s_alarm_next);
    s_alarm_plan_wall = alarm_ring_plan_wall(&s_alarm, s_alarm_wake_wall, s_alarm_cfg.lead_min, now);
    /* Bed Time stays off while an instance is unhandled: the snooze released it
       for the ring, and the next tick must not raise it over a snooze D has to
       dismiss. Every state change of the instance (a snooze, a dismissal, a drop)
       refreshes the compute, so this is the one place the hold is set. */
    lock_gate_bedtime_hold_for_alarm(s_alarm.phase == ALARM_PH_SNOOZED);
    /* The charge nag's inputs, from the same compute (the gate reads them; NVS
       is closed by the time it runs). */
    lock_gate_bedtime_nag_inputs(bedtime_alarm_soon(s_alarm_wake_wall, now), s_alarm_cfg.nag_pct,
                                 s_alarm_cfg.nag_chirp_min);
}

/* The pre-alarm headroom covers the window's own join bound (alarm_ring.h). */
_Static_assert(ALARM_PREWAKE_JOIN_SEC * 1000 >= NET_JOIN_TIMEOUT_MS, "pre-alarm headroom below the join bound");

/* Queue an event about the instance being handled. Never publishes: the radio
   must not overlap the sound, so a later window flushes the queue (the tick
   wake's sync block opens one for a fresh queue; wake_flow_on_config_applied
   drops what that window published). */
static void wake_flow_alarm_event(alarm_evt_kind_t kind, time_t at) {
    alarm_event_push(&s_alarm.evt, kind, (uint32_t)at, s_alarm.alarm_wall);
}

/* The OTA gates' alarm fact. An OTA commit reboots and a reboot zeroes RTC (the
   snooze, and last_handled_wall with it), so the gate is busy while any of these
   would be lost or rung twice:
     - an alarm is snoozed;
     - the cache names an instance at or before now + the guard, which is
       OTA_ALARM_GUARD_SEC or, with a pre-alarm lead, the whole lead plus the
       pre-alarm window's headroom if that is longer (a lead of 30 minutes must
       not let an OTA run between the pre-alarm and the ring). A past value
       means due and not yet rung: a handled instance never stays in the cache
       (alarm_ring_wake_wall), so there is no "already past, ignore" case;
     - the last instance was handled within the fire grace: the zeroed RTC would
       forget it, and the next wake's look-back (now - grace) would ring it again.
   Reads RTC only. */
static bool wake_flow_alarm_busy(time_t now) {
    if (s_alarm.phase == ALARM_PH_SNOOZED)
        return true;
    const int64_t lead_guard = (int64_t)s_alarm_cfg.lead_min * 60 + ALARM_PREWAKE_MIN_WINDOW_SEC;
    const int64_t guard = lead_guard > OTA_ALARM_GUARD_SEC ? lead_guard : OTA_ALARM_GUARD_SEC;
    if (s_alarm_wake_wall != 0 && (int64_t)s_alarm_wake_wall <= (int64_t)now + guard)
        return true;
    return s_alarm.last_handled_wall != 0 && (int64_t)now < (int64_t)s_alarm.last_handled_wall + ALARM_FIRE_GRACE_SEC;
}

/* Fed before every ota_flow_arm() and ota_task_run_apply(): the alarm can move
   between the two windows of a wake. */
static void wake_flow_note_alarm_for_ota(void) {
    ota_flow_set_alarm_busy(wake_flow_alarm_busy(hal_time_now()));
}

/* ---- the two renders this module used to reach through main.c ----------

   Both were seams declared in wake_flow.h and implemented in main.c, on
   the grounds that the battery ADC read at the bottom of them "has no
   host answer". The residency audit's review struck that reason: it is
   not one of the four the rule lists, and lock_gate.c already reads the
   same ADC and is host-tested (test_lock_gate stubs battery_read_mv).
   With that gone neither could name an admissible reason, so both moved
   here, where every other render in the module already lives.

   Both are static: nothing outside this file called either of them, and
   an exported symbol with no out-of-module caller is a seam that exists
   only to be stubbed. The suite reaches them the same way it reaches
   paint_break_started() — through the stubs one level down
   (battery_read_mv, app_state_display, display_full_refresh), which is
   what pushes them from "trusted" to "tested". */

/* The state assembly. main.c had this as make_state() plus a one-line
   make_display_state() thunk over it; with no ABI to adapt to on this
   side the thunk collapses into the body it wrapped.

   Only the battery ADC read is device-side — the assembly rules are
   app_state.c's and are host-tested there. Light and reset reason are
   stats-only and deliberately not read here: no extra ADC work per paint.
   fw_version is NOT in that category — the main screen renders it on the
   battery row, so it must be read on the paint path too. It is a cheap
   pointer into the app descriptor in flash, not a device read, so the
   "no extra work per paint" argument never applied to it. It was omitted
   here when the field was added and the version silently rendered blank
   on hardware; test_paint_carries_the_firmware_version pins it.

   Unchanged by the move APART FROM THE LOG TAG: the debug line below used
   to print under main.c's TAG="main" and now prints under "wake_flow".
   Serial output only.

   ONE assembly rule is this function's rather than app_state.c's, and it
   is the one that CAN WRITE: C16's emptied-list mode revert at the bottom.
   So this is no longer a pure assembly — on the wake where a chore list is
   emptied it stores an RTC byte. It lives here because app_state.c builds
   a state and owns no live state to correct, and because this is the one
   choke point every display_state_t in this module passes through; the
   argument in full is at the guard itself. It is a render selection and
   nothing more: the guard below is the ONLY read of st.app_mode in this
   module — callers of this function do branch on the state they are
   handed (the tick handler on TIMER_BREAK, for the countdown snap), but
   never on the mode — and no tick, expiry or sleep decision reads it. */
static display_state_t make_display_state(int32_t remaining, time_t now) {
    int mv = battery_read_mv();
    /* Hoisted out of the ESP_LOGD argument (HAZ-1). This one is the live
       case, not the hypothetical: CONFIG_LOG_MAXIMUM_LEVEL is INFO, so the
       call inside the argument list was already not running on the device.
       Hoisting makes the conversion happen unconditionally — a real
       behaviour change, in the safe direction (a pure integer map that now
       runs where it previously did not), and the only way the line means
       what it says at any log level. */
    const int batt_pct = battery_percent_from_mv(mv);
    (void)batt_pct; /* the host stub discards its varargs */
    ESP_LOGD(TAG, "battery: %d mV (%d%%)", mv, batt_pct);
    app_state_in_t in = {
        .batt_mv = mv,
        .fw_version = esp_app_get_description()->version,
        /* The wake's one alarm compute, never a second one. While snoozed it
           is alarm_ring_wake_wall's: the earliest upcoming ring. */
        .next_alarm_wall = s_alarm_wake_wall,
    };
    display_state_t st = app_state_display(&in, remaining, now);
    /* The "WiFi failing" advice rides every paint of the main header, set
       here for the same reason the mode guard below is: this is the one
       choke point every state in this module passes through. Only the hint
       is raised, never a trigger — repeated join failures must not turn
       wakes into SoftAP sessions (setup_trigger.h). */
    st.status_hint = wake_flow_status_hint();
    /* C16's third edge: chore mode is stored but the list is no longer
       configured, so there is nothing to paint a checklist from. Design
       4.2 asks for "a guard at paint time, not a stored revert" and the
       plan's M2-T2 row asks for a revert; this is both, and deliberately.

       PAINT TIME, because that is the only place that catches the edit
       that causes it. A list is emptied by an MQTT config payload
       (config_apply.c's apply_chores), which runs on the NETWORK task
       inside the same wake that may repaint afterwards — net_apply.c can
       drive a re-render off the join. A guard at wake entry would paint a
       chore screen with no chores on it exactly once, on the wake the edit
       arrived in. And every display_state_t this module builds comes
       through here, so one site covers every paint.

       STORED, because timer_mode() is what the mode button reads. A
       render-only fallback would leave the byte saying CHORES while the
       panel says Timers, and the first press of A would toggle from the
       stale value straight back to Timers — a button that visibly does
       nothing. Fixing the struct too, rather than re-reading, keeps the
       state handed to the painter equal to the state that was stored.

       Keyed on the COUNT, and on no other chore field. chore_outstanding
       == 0 and chore_released are what an "all done, back to timers"
       reading would test, and both are true on the final ack, which is
       explicitly NOT a revert (design 4.2): bouncing out on the last tick
       would make a mis-press cost a trip back through the mode button.

       The mode half of the test is not redundant with the count half.
       Without it the guard would still be behaviourally correct — it can
       only ever store the value already there — but it would put an RTC
       write in the path of every paint on every device with no chores
       configured, which today is all of them. The break-end revert in
       wake_flow_break_end() stores UNCONDITIONALLY and is right to: the
       frequency argument that pays for this test does not reach a site a
       break end gates. That comment carries the comparison.

       Not a control-flow branch: this changes which screen is selected and
       returns the same state to the same caller. Nothing above or below it
       is skipped. */
    if (st.app_mode == APP_MODE_CHORES && st.chore_count == 0) {
        timer_set_mode(APP_MODE_TIMERS);
        st.app_mode = APP_MODE_TIMERS;
    }
    return st;
}

/* Tick the timer and full-refresh the panel with the result. Reached by
   the break-end owner after it drains an edge, and by the expiry alert
   once the alarm has finished; the ORDER — drain first, then this — is
   the caller's and is tested at the caller.

   Character for character main.c's body, with one substitution: its
   `time(NULL)` is `hal_time_now()` here, which wraps time(NULL) in
   production (hal_time.c) and so is the same call on device. Every other
   clock read in this module already goes through it, and a raw time(NULL)
   in a host-built TU would read the real wall clock straight past the
   suite's injected one. timer_tick() stays exactly where it was: inside
   the assembly's argument, so the tick and the number painted cannot
   drift apart. */
static void paint_current_state_full(void) {
    time_t now = hal_time_now();
    display_state_t st = make_display_state(timer_tick(now), now);
    display_full_refresh(&st);
}

/* ---- the OTA seams ------------------------------------------------------ */

/* ota_flow_ops_t's `repaint`: a failed download owes the panel the normal
   screen back, and this is the same body the break-end and expiry-alert
   tails already reach.

   Exposed, and that is NOT a reversal of the residency decision recorded
   at the bottom of wake_flow.h. What that decision says is that main.c no
   longer IMPLEMENTS these seams — the four it names moved here and stay
   here. This is the other pattern that header already describes, for
   wake_flow_fire_expiry_alert and wake_flow_post_stats_snapshot: an entry
   point that is ADDRESS-TAKEN by a composition-root ops table and
   therefore has to have external linkage. paint_current_state_full stays
   static; main.c gets a name, not the paint.

   Runs on the OTA task rather than the main task (ota_task.c). Serialised
   rather than concurrent: the main task is blocked inside
   ota_task_run_apply for the whole attempt, so the tick, the ADC read and
   the panel flush underneath have the same single-owner guarantees they
   have everywhere else in this file. The timer_tick() is safe to repeat —
   it ticks to now — and enter_deep_sleep's timer_persist_save() still runs
   afterwards, on the main task, once the join has returned. */
void wake_flow_repaint_current_state(void) {
    paint_current_state_full();
}

/* State of charge for the OTA gates, with a failed ADC read kept distinct
   from a flat cell.

   battery.h documents <= 0 mV as a failed read, and battery_percent_from_mv
   maps everything at or below 3300 mV to 0 %. Passing that 0 to the gate
   would read as "below the battery floor" and would refuse every update
   check forever, silently, on a device whose ADC broke. ota_gate_in_t
   spells out the alternative it wants instead: batt_pct < 0 means
   "unreadable" and does NOT gate, because the charge lock is the real
   protection and a gate that cannot tell the two apart reports the wrong
   reason to Home Assistant. */
static int ota_batt_pct(void) {
    int mv = battery_read_mv();
    return (mv <= 0) ? -1 : battery_percent_from_mv(mv);
}

/* ALLOWLISTED in scripts/check-log-args.py — see the note on
   ota_policy_reason_str(). Must stay a pure enum -> string literal map.
   Note the allowlist covers THIS function only: esp_reset_reason(), which
   reads a hardware register, is hoisted at both of its log sites. */
const char *wake_flow_reset_reason_str(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_DEEPSLEEP:
            return "DEEPSLEEP";
        case ESP_RST_POWERON:
            return "POWERON";
        case ESP_RST_BROWNOUT:
            return "BROWNOUT";
        case ESP_RST_PANIC:
            return "PANIC";
        case ESP_RST_INT_WDT:
            return "INT_WDT";
        case ESP_RST_TASK_WDT:
            return "TASK_WDT";
        case ESP_RST_WDT:
            return "WDT";
        case ESP_RST_SW:
            return "SW";
        case ESP_RST_EXT:
            return "EXT";
        default:
            return "UNKNOWN";
    }
}

setup_trigger_reset_class_t wake_flow_reset_class(esp_reset_reason_t reason) {
    switch (reason) {
        case ESP_RST_DEEPSLEEP:
            return SETUP_TRIGGER_RESET_WAKE;
        case ESP_RST_POWERON:
        case ESP_RST_EXT:
        case ESP_RST_SW:
        case ESP_RST_USB:
            return SETUP_TRIGGER_RESET_COLD;
        default:
            return SETUP_TRIGGER_RESET_FAULT;
    }
}

/* How long to stay off the console after a panic. Long enough for a host
   port-open to complete against silence, short enough that a device stuck
   in a genuine panic loop still reboots visibly rather than looking
   dead. */
#define PANIC_QUIET_MS 2000

void wake_flow_boot_quiet_after_panic(void) {
    if (esp_reset_reason() != ESP_RST_PANIC) {
        return;
    }
    hal_delay_ms(PANIC_QUIET_MS);
}

/* ---- break end --------------------------------------------------------- */

/* A Screen Break runs on slot 0 and keeps running behind whatever timer
   is selected, so its end is an event in its own right: the panel changes
   (the BREAK chip vanishes, and a chiming end also snaps the selection
   back) without the active slot's state changing at all. Sticky for the
   whole wake — every render after it must be a full refresh. A plain
   static: the next wake is a fresh boot. */
static bool s_break_ended;

bool wake_flow_break_ended_this_wake(void) {
    return s_break_ended;
}

/* The day rolled over (or a same-day snapshot replaced the day) in THIS
   wake's prologue, so the timers under the glass are not the ones it was
   painted from. Only the counted-swap gesture reads it, to know that a
   lap which commits nothing still owes the panel a paint
   (wake_policy_swap_paint_owed). Set in wake_flow_handle_day_rollover, a
   plain static for the same reason as s_break_ended. */
static bool s_day_rolled;

/* The Timers/Chores toggle landed this wake, so the panel is about to swap
   one FULL-SCREEN LAYOUT for another (display_screen_for, display.h).

   Why this exists at all: the arm below returns true with
   *selection_changed false, and a toggle moves no timer, so `before` and
   `after` are the same state with no break end — and wake_policy_render's
   button leg then answers PARTIAL. That was harmless while both modes
   painted the same screen. Since M2-T4 it is precisely the hazard that
   function's own break-chip comment names: a partial diff across a
   whole-screen layout change ghosts the panel.

   It is NOT threaded through wake_policy_render as a fifth argument,
   deliberately. The policy's inputs are timer states, and the boundary
   this crosses is a MODE boundary that no timer state can express; the
   force_full channel beside it already exists for exactly this — "a real
   full refresh regardless of the render policy" — and is what Button D
   uses. Adding the parameter would also touch some fifty call sites whose
   answers do not change.

   Set only where the toggle actually APPLIED, never on a refusal: a
   refused press leaves the panel showing the screen it already showed, and
   the tail still paints it (test_c3_a_refused_button_a_wake_repaints_the_
   current_screen), so forcing a full refresh there would spend two seconds
   of panel time on a frame nobody changed.

   Wake-sticky for the same reason s_break_ended is, and by the same means:
   a plain static, because the next wake is a fresh boot. This was never
   M2-T9, which was about which ghost-CLEANING pass a chore-screen partial
   got (M2-T15 removed that choice: every partial cleans now); this is
   about the partial existing at all.

   Static, unlike its break-end neighbour: nothing outside this file needs
   the answer, because the only thing it feeds is the force_full channel in
   the two render tails below. */
static bool s_mode_toggled;

static bool wake_flow_mode_toggled_this_wake(void) {
    return s_mode_toggled;
}

/* A chore ack landed this wake, and design 2.5 makes an ack a PARTIAL:
   "an ack is a state change, so under today's policy each one is a full
   refresh — ~3 s, and ~9 s to tick three boxes", which is precisely what
   that section rejects. The panel is not the feedback channel for an ack;
   the NeoPixels are (M2-T7/T8).

   Left to itself the policy already answers PARTIAL for an ack — nothing
   an ack touches is an input to wake_policy_render — so this flag exists
   for exactly ONE button. Button D rides the force_full channel because
   it is the user-facing "refresh everything" button, and in chore mode D
   is ✓3; without this, the one ack button that is also the refresh button
   would spend a full refresh the other two do not.

   It is a SUPPRESSION and not a promotion, which is the opposite of its
   neighbour above, and the pair must not be folded together: a mode
   toggle swaps one whole-screen layout for another and needs the full
   refresh, while an ack redraws a tick mark inside the layout already on
   the glass.

   Wake-sticky by the same means as both of its neighbours — a plain
   static, because the next wake is a fresh boot. Not M2-T9 either: that
   one was about which ghost-CLEANING pass a chore-screen partial got, and
   M2-T15 retired it (every partial cleans); this is about the refresh
   staying partial at all. */
static bool s_chore_acked;

static bool wake_flow_chore_acked_this_wake(void) {
    return s_chore_acked;
}

/* ---- the checklist's four pixels (design §2.5) --------------------------

   THE CHECKLIST HAS CLAIMED THE STRIP FOR THIS WAKE. Wake-sticky by the
   same means as its three neighbours above — a plain static, because the
   next wake is a fresh boot — and set in exactly ONE place: the EXT1
   button-wake entry, while the stored mode says CHORES.

   ONE PLACE IS THE WHOLE OF ROW C17. §2.5's power discipline paragraph
   says the pixels light on a BUTTON wake and on no other, because chore
   mode otherwise lights four LEDs on every minute wake for nobody, on
   battery — and that failure is invisible: the screen looks identical
   either way and only a current meter or a flat cell ever says so. Keyed
   on the wake CAUSE and not on the mode, so a tick wake that paints the
   chore screen, or one that drains a latched ack out of a previous
   wake's tail, leaves the strip dark.

   NEVER CLEARED within a wake, and deliberately not when the mode moves
   off CHORES under it (a break end reverts the byte). The flag is not
   "the mode is chores", it is "these four pixels are showing chore
   colours right now" — which stays true until enter_deep_sleep()'s
   neopixel_stop_sync() darkens them, whatever the mode byte does in the
   meantime. Clearing it early would hand pixel 0 back to the timer
   painter with the other three still red and green. */
static bool s_chore_strip_lit;

/* Paint the strip from the LIVE chore state. Three reads, all of them
   deliberately re-taken rather than cached across the wake: two RTC
   bytes, and one NVS read for the row count.

   NOT CACHED because the count can move under this wake — a config
   payload arriving on the network task can empty the list mid-wake, and
   make_display_state()'s emptied-list guard is the panel's answer to
   that. A cached count would leave the pixels naming rows the panel had
   just stopped drawing. The traffic argument that pays for caching
   elsewhere in this file does not reach here: this runs on chore-mode
   BUTTON wakes only, a handful of times on a day somebody uses the
   feature, never on the tick wakes the whole fleet runs all day.

   `names` is read and discarded — the strip is a function of the COUNT
   and the mask, not of the text. chore_store_load_names() is the only
   accessor for the count, and it fills the rows on the way; 63 bytes of
   stack is cheaper than a second NVS accessor that could disagree with
   the one the painter uses. */
/* Is the CHECKLIST the screen right now — the painter's own answer, not a
   restatement of its three terms.

   THE ONE PLACE THAT QUESTION IS ANSWERED IN THIS FILE, and it is asked
   rather than re-derived because the mode byte alone is not the answer and
   reading it as though it were is what made two separate defects: the mode
   and the timer state are INDEPENDENT (button_actions.c gates an ack on the
   mode and the row count with no timer-state term, so acks apply while a
   timer runs), and display_screen_for() answers MAIN for a RUNNING timer
   whatever the mode says. Any local copy of those terms is a thing that can
   drift out of step with the painter; this cannot.

   THE MODE SHORT-CIRCUIT IS NOT A FOURTH TERM. `mode == APP_MODE_CHORES` is
   a NECESSARY condition of display_screen_for()'s CHORES answer, so
   answering false without asking is not a second opinion — it is the same
   opinion, reached without the flash read. It is here because this runs on
   every status paint on every wake, and today's whole fleet has no chore
   list: one RTC byte instead of an NVS read, up to three times per tick
   wake, all day, on every device. */
static bool wake_flow_chore_screen_now(void) {
    if (timer_mode() != APP_MODE_CHORES) {
        return false;
    }
    char names[CHORE_MAX][CHORE_NAME_BUF];
    uint8_t n = 0;
    (void)chore_store_load_names(names, &n); /* n stays 0 on any failure: the inert default */
    return display_screen_for(timer_get_state(), timer_mode(), n) == DISPLAY_SCREEN_CHORES;
}

static void wake_flow_paint_chore_strip(void) {
    char names[CHORE_MAX][CHORE_NAME_BUF];
    uint8_t n = 0;
    (void)chore_store_load_names(names, &n); /* n stays 0 on any failure: the inert default */
    chores_led_show(timer_chore_acked(), n, timer_chore_released());
}

/* THE ONLY CALLER of status_led_show_timer_state() in this file, and that
   is the invariant rather than an accident of how it reads — it is
   checkable by grep, which a list of "these sites are unreachable in
   chore mode" arguments is not, and those arguments rot. The grep is a
   pre-commit hook (scripts/check-status-led-wrapper.py), so the claim in
   the sentence above is enforced rather than merely made: reverting any
   one of the thirteen call sites to a raw call fails the commit. Before that
   hook existed ten of the twelve then in the file were unpinned — the wrapper was correct
   and nothing would have noticed it becoming incorrect.

   It exists because THE TWO PAINTERS COLLIDE ON PIXEL 0. status_led.c
   maps CHORE SLOT 2 — button D's row — to pixel 0, which is
   NP_STATE_PIXEL, the pixel the timer state is painted on. The GATE is
   pixel 3, not pixel 0: M2-HW2 inverted the strip on 2026-09-22 and the
   gate moved with the table. The collision is untouched by that, and for
   a reason worth stating rather than rediscovering — k_chore_pixel is a
   permutation of the WHOLE strip, so pixel 0 always belongs to some
   slot, and which slot it is never changes whether the two painters
   overlap. status_led.h states "not alongside
   status_led_show_timer_state()" as a contract chores_led_show() cannot
   enforce; this is where it is enforced. On a wake the checklist has
   claimed, every status paint repaints the checklist instead, so that
   row can never be overwritten with an amber or a white that means
   nothing on that screen.

   A no-op change on every wake that never claimed, which is every wake
   on every device with no chore list — so the eleven call sites this
   replaced behave exactly as they did.

   CARRIED HAZARD, MEASURED AND NOT FIXED: on a chore screen the wake did
   NOT claim, this still paints a timer colour into CHORE SLOT 2's pixel
   — button D's row, which is where pixel 0 lands under the mapping. It is
   reachable without anybody pressing anything at the time — the tick
   handler's latched-ack drain repaints the panel and then calls this with
   s_chore_strip_lit false, because the wake was the RTC alarm and row C17
   forbids claiming there. status_led_for_state()'s IDLE is {10,10,10}, so
   a white pixel sits under a checklist meaning nothing; BREAK's cyan and
   EXPIRED's red are worse, because they mean something false.
   THE RIGHT ANSWER IS DARK — cheaper than a paint, and C17 already wants
   the pixels dark on a wake nobody is watching, so it trades nothing. It
   is not done here because an early `return` when
   wake_flow_chore_screen_now() is true removes the EV_LED that
   test_wake_flow's flow_repaint_body_at() uses as its ONLY discriminator
   between paint_current_state_full() (tick, assemble, flush, nothing
   between) and render_action_result() (which puts the LED there) — 80
   assertions read that helper, and reworking it is a task, not a line.
   Whoever takes it should budget the harness change first. */
static void wake_flow_show_status_leds(void) {
    if (s_chore_strip_lit) {
        wake_flow_paint_chore_strip();
        return;
    }
    status_led_show_timer_state();
}

/* B, C or D ticking a checkbox instead of doing its timer job (design
   2.4). Returns whether the press APPLIED — false is a refusal (the row
   is not configured, or the mode moved under the press), and a refusal
   owes the caller nothing but the repaint every refused press already
   gets.

   THE THREE LINES AFTER THE REFUSAL ARE M2-T3's ARM, inherited whole, and
   for the identical reason: render_action_result() drains a pending break
   end before it paints and that drain stores APP_MODE_TIMERS
   unconditionally (wake_flow_break_end says why it is right to). An ack
   that left the drain to the tail would tick the box and then paint the
   TIMER screen — the press silently undone, which in the field is
   indistinguishable from a dead checkbox. Draining first only rotates the
   problem; apply, drain, then RE-ASSERT is what has neither failure, and
   the drain's other effects (the chime, the snap back, the wake-sticky
   full refresh) all stand.

   Re-asserting CHORES rather than reading the mode back, unlike the A
   arm: A's press CHOOSES a mode and has to report which one it chose,
   whereas an ack can only have been made in chore mode — the routing
   above and button_chore_ack_apply()'s own gate both say so.

   Overruling the break-end revert is not a quarrel with C16: design 4.2
   justifies it with "the kid did not press anything", and here the kid
   just did. Every other path into that revert is untouched.

   THE RESIDUAL is A's residual, unchanged and not worth new machinery: a
   caller that has ALREADY drained the break end before entering the
   dispatch (wake_flow_handle_button_wake and the tick-wake latch drain,
   both pinned) has already had the mode reverted to Timers under it, so
   the routing above sends the press to its TIMER action instead. The kid
   who meant ✓1 gets a start. It costs one press, in a wake where the
   break ended at the same moment as the press, and wake_flow_poll_break_
   buttons — the one caller with no prologue, and the one design 2.6 cares
   about — is fully protected. */
static bool wake_flow_apply_chore_ack(uint8_t idx, time_t now) {
    const btn_ack_action_t ack = button_chore_ack_apply(idx, now);
    if (ack == BTN_ACK_NONE) {
        /* Before the drain, so a refused ack leaves the break-end edge
           exactly where a refused A leaves it — latched, for a later
           consumer or the sleep safety net. A refusal must not consume an
           edge it then cannot get painted. */
        ESP_LOGI(TAG, "chore ack %u refused", (unsigned)idx);
        return false;
    }
    s_chore_acked = true;
    (void)wake_flow_break_end();
    timer_set_mode(APP_MODE_CHORES);
    ESP_LOGI(TAG, "chore ack %u applied", (unsigned)idx);

    /* THE ACKNOWLEDGEMENT (design §2.5), and it is the TRANSITION and not
       the colour: the strip has been showing the pre-press state since
       the wake, and this is the frame where the pressed row goes red ->
       green. The panel's partial runs behind it — a whole quiet window
       later (CHORE_PAINT_QUIET_MS), then ~0.8 s (estimated) of ghost-cleaned partial —
       which is the latency the pixels are here to cover, so this must stay AHEAD
       of the caller's render tail and not be folded into it.

       THERE IS NO PRE-PRESS HOLD: the flip is the frame straight after the
       apply, for every ack alike. The wake button's release bounce is
       rejected by BUTTON_LATCH_REFRACTORY_US (button_latch.h), which is why
       this path may poll for the next press at once.

       ONLY WHEN THE STRIP IS OURS. Row C17: a latched ack drained on an
       RTC-alarm wake applies, repaints the panel, and lights nothing — the
       wake was not a press and there is nobody in the room to show it to. */
    if (s_chore_strip_lit) {
        wake_flow_paint_chore_strip();
    }

    /* THE REWARD CHIME (docs/planning/20261015.chore-reward-chime.plan.md):
       the press that ticked the LAST chore. BTN_ACK_RELEASED is the edge
       and the only trigger, which is what makes every property below hold
       without a flag of its own:
         - once per day: `released` is latched, so un-ticking and re-ticking
           the last chore answers TOGGLED and never replays it;
         - on a day where chore_free already covers the allocation: the
           edge still fires (with a zero-second grant) — the reward is for
           the list, not the seconds;
         - never from a rollover, a config apply, a list change or a
           restore: none of them reach this function;
         - whether or not the strip is lit: a latched ack drained on a
           non-button wake still releases the day and the release is never
           replayed, so gating this on s_chore_strip_lit would lose the
           reward for good. Hence it sits OUTSIDE the guard above.
       AFTER the paint, so the pixels cover the panel's latency and the
       sound follows them. It is not gated on quiet hours or bed time, like
       the alarms (quiet hours dim only the pixels; design 9, decided
       2026-09-22): do not add a quiet-hours check. Off (the default) and volume 0 return
       inside the audio module. */
    if (ack == BTN_ACK_RELEASED) {
        audio_chores_done_chime();
        /* The release moves screen_remaining (the withheld block comes
           back), so HA is owed a publish. MARKED here, AFTER the chime
           (which blocks until the amp is off) and not opened here: the
           panel has not painted this ack yet, and the window must come
           after that paint too. See "one stats publish per timer event".
           On a button wake the mark is HELD until the whole gesture has
           painted (s_gesture_defers_release_publish), so one window serves
           the gesture and an ack made after the release never waits on it. */
        if (s_gesture_defers_release_publish) {
            s_release_publish_deferred = true;
        } else {
            wake_flow_owe_publish();
        }
    }
    return true;
}

/* ---- coalescing a burst of acks into one refresh (design §2.5) -----------

   THE DEFECT THIS EXISTS FOR, because the shape of it is not obvious from
   any one line: a SECOND chore ack in the same button wake used to be
   DISCARDED, not merely delayed. The EXT1 handler's tail took the latch
   with a bare `buttons_take_pressed();` whose return value went nowhere,
   and after that nothing on the path consumes an ack —
   wake_flow_wait_for_render_grid() polls the PAUSE button,
   wake_flow_watch_break_end() returns at its own `!timer_break_active()`
   guard, and button_latch's mask is plain BSS that deep sleep discards. So
   a press right after the first ack was eaten by that bare take, and a
   press during the panel refresh sat in the latch until sleep threw
   it away. Either way the box was never ticked and the child saw nothing:
   released before sleep there is no EXT1 level left to re-trigger on, and
   still held is swallowed by the still-held guard at the top of the
   handler. §2.5 clause 4 — "subsequent presses in the same awake window
   flip instantly" — was therefore true only on the break screen, where the
   break tail happens to poll, and even there the flip landed AFTER the
   panel refresh rather than ahead of it.

   §2.5 blesses the case explicitly: "Two chores can legitimately be ticked
   in one go — no homework today, and I just did the dishes." So the answer
   is to hold the panel work OPEN for the next press rather than to race it.

   THE WINDOW IS CHORE_PAINT_QUIET_MS, its own menuconfig knob
   (CONFIG_MAGTAG_CHORE_PAINT_QUIET_MS), because how long a child needs to
   get the next press in is a question only a board can answer. It is an
   IDLE window: it measures the quiet since the last ack that applied, so
   every press grants another full one and the gesture ends when the
   pressing does.

   It is how long the panel waits for the gesture to settle, so it wants to
   be long: a natural press-pause-press rhythm that outlasts it makes the panel
   paint mid-gesture, and the next press then lands during that paint and
   costs a second refresh (board, 2026-09-23). THE NEOPIXELS ARE THE FAST
   CHANNEL AND THE PANEL IS THE SLOW ONE: every press already gets its flip
   within a poll, so the panel can afford to wait — it needs to be settled,
   not quick. What that costs is stated plainly: a lone press reaches the
   glass one quiet window after it, and the wake is that much longer.

   POLLED AT THE DEBOUNCE WINDOW rather than taken once per idle window, and
   M2-T12 moved it there for two reasons that are not about feel.
   FIRST, THE RELEASE GATE. button_latch.h's gate learns that a button came
   back up from a LEVEL SAMPLE, and buttons.c takes that sample on every
   take — so how often anybody takes IS the gate's resolution, and at one
   take per (then 400 ms) idle window a person correcting a mis-press had to wait
   most of a second before the pad would even accept the second press.
   SECOND, IT IS WHAT MAKES THE GATE'S COST SMALL, which is not the same
   claim as "it is what keeps the latch a bitmask" — the sentence that stood
   here — and the difference is worth the words. The bitmask is sound at any
   cadence: two accepted edges on one button need a release observation
   between them, observations happen only inside takes, so no take can hold
   two (button_latch.h). What the cadence buys is that a press the gate
   REJECTS for want of an observation is a press LOST, and the window in
   which that can happen is exactly the gap between takes. At one take per
   400 ms idle window that gap covered most of a second; at the debounce
   window it is 50 ms. The per-button COUNTER this task was scoped to add
   would still have been a value no case could drive above one — but for the
   first reason and not the second.
   The flip therefore lands within a debounce window of the press instead of
   within an idle window, which is closer to what §2.5 clause 4 promises
   ("flip instantly"), and the polls add up to no more delay than the single
   delay they replaced (see the clamp at the loop).

   BOUNDED BY A TIME BUDGET, not by a count of windows, and that is the
   M2-T12 fix rather than a tidy-up. The old bound was CHORE_MAX windows
   because "a child ticking every box on a full list gets a window each" —
   which silently made CORRECTING one of those presses impossible, since the
   correction is the fourth press on a three-row list and the budget was
   already spent. Field report, M2-T12: "if I click a button, then click it
   again that should work. That'll happen if I misclick and want to put the
   state back."
   The original concern the count was carrying is real and is kept whole: a
   flaky pad, or a child leaning on a button, must not be able to hold a
   battery device awake by generating edges. A budget answers that strictly
   better than a count, because it bounds the thing that actually costs
   (awake milliseconds) rather than a proxy for it, and it does not shrink
   as the list gets longer. Whether the budget stays clear of the wake's own
   ceiling (CONFIG_MAGTAG_MAX_AWAKE_SEC, the failsafe that forces deep sleep
   mid-whatever-it-is-doing) depends on the knobs, not on the budget alone —
   the repaints it allows ride on top of it — so it is not asserted in prose
   here but by the _Static_assert on CHORE_WORST_GESTURE_MS below.

   WHAT THE BUDGET MEASURES, precisely, because M2-T15 made it span more
   than one window: the milliseconds the coalescer spends WAITING for a
   press, summed over every quiet window of the wake — the one before the
   first paint and each one the tail opens after a press made during a
   paint. It does NOT count the panel's time. There is no millisecond clock
   on this path to measure a refresh with (hal_time_now() is seconds), and
   there does not need to be: the tail repaints only after a quiet window,
   and a window is spent from this budget, so the number of repaints is
   bounded by it as well — see wake_flow_repaint_chore_acks_until_quiet().
   test_t15_the_burst_budget_does_not_count_panel_time pins the definition. */
#define CHORE_ACK_COALESCE_POLL_MS (BUTTON_LATCH_DEBOUNCE_US / 1000)

/* NO #ifndef FALLBACK, deliberately, and for the reason test/CMakeLists.txt
   gives for alerts.c's two alarm knobs: a renamed or deleted Kconfig symbol
   then breaks the FIRMWARE build loudly instead of silently compiling
   against a default nobody can see. test_wake_flow supplies both at values
   that are not the Kconfig defaults, so a literal left at the call site
   fails the suite rather than passing every relative assertion.

   The quiet window has no header fallback, and that is what stops it being
   written against some other figure. */
#define CHORE_ACK_COALESCE_BUDGET_MS CONFIG_MAGTAG_CHORE_ACK_BURST_MS
#define CHORE_PAINT_QUIET_MS CONFIG_MAGTAG_CHORE_PAINT_QUIET_MS

/* The tail loop's termination rests on these two: while budget remains,
   each repaint it makes is preceded by a window that spends at least
   min(window, what is left of the budget) — never zero — so the budget
   runs out, and once it has the loop stops.
   BOTH, not only the window: the window advances in steps of the POLL, and
   a debounce under one millisecond makes CHORE_ACK_COALESCE_POLL_MS zero —
   an integer division — so the step is zero, the idle and spent clocks
   never move, and the window spins forever in no time at all. That spin is
   not hypothetical: M2-T15's mutation run reached it by another route (the
   budget term dropped, so the clamp pinned the step at zero) and it hung
   the suite instead of failing it. Kconfig's range already refuses
   a zero window and button_latch.h owns the debounce; these hold every
   build to both. */
_Static_assert(CHORE_PAINT_QUIET_MS > 0, "a zero quiet window lets the tail repaint without spending the burst budget");
_Static_assert(CHORE_ACK_COALESCE_POLL_MS > 0,
               "a sub-millisecond debounce makes the coalescer's poll step zero, and the quiet window never closes");

/* THE WORST CASE THE TWO KNOBS ALLOW, held under the wake's failsafe.

   Kconfig's ranges cannot say this, because the danger is a RATIO: the
   paint count grows as budget / window, and every range is legal on its own.
   At the extremes (window 100 ms, budget 30000 ms) a pad that fires once
   per paint gets ~300 refreshes, each followed by the driver's minimum
   refresh interval, which is far past CONFIG_MAGTAG_MAX_AWAKE_SEC — the
   failsafe would then force deep sleep in the middle of a refresh. Tightening
   the ranges until no combination can do that would forbid sane settings (a
   short window with a modest budget) to rule out an insane one, so the
   ranges stay and the build refuses the combination instead.

   CHORE_WORST_PAINTS is the tail's own bound, stated on its comment: max(2,
   ceil(budget / window)) paints for a pad firing once per paint, plus one
   for Button A. CHORE_WORST_PAINT_MS charges each one as a FULL refresh
   (~3 s — an estimate, as every panel figure here is, not a board
   measurement) plus SSD1680_MIN_REFRESH_INTERVAL_SEC's 1 s, the gap the
   driver enforces between refreshes; a partial is cheaper, and the
   every-Nth cadence and a break end can each make one full, so full is the
   figure that cannot be undercut. The budget is charged whole. There is no
   pre-press hold term: the strip flips straight after the apply.

   HALF THE FAILSAFE, not all of it: the gesture shares its wake with a
   network window (the wake's own sync, or the rollover's) and possibly an
   expiry alert (~15 s), and a coalescer that could spend the whole ceiling
   on its own leaves them none. Half is a judgment, not a measurement. At
   the defaults (window 1200 / budget 8000) the worst case is 8000 + 8 x 4000
   + 1100 + 256 + 42500 = 83.856 s against 90 s, half the default 180 s
   failsafe (it was 84.256 s while the 400 ms hold was charged).

   The reward chime is the second-to-last term: audio_chores_done_chime()
   BLOCKS this task while it plays, after the final paint, so it is part of
   the gesture. REWARD_TONE_MAX_MS bounds the longest jingle's notes
   (test_tones asserts every jingle fits) and REWARD_TONE_DRAIN_MS is
   audio.c's DAC drain tail before the amp is cut. Charged whether or not a
   jingle is selected: the bound must hold for the setting an operator can
   choose.

   The last term is the release's own event window (stats-publish-events
   plan): the chime ends the amp's use, the final paint is done, and the
   release then owes HA one wifi+MQTT window before the wake can sleep.
   WAKE_FLOW_EVENT_WINDOW_MS is the window's WORST CASE, built from the
   timeouts that bound it (wifi connect, SNTP, the MQTT connect, drains and
   retained wait — see its comment): a working AP with SNTP unreachable,
   not the ~5-10 s a healthy window takes. It is NOT NET_JOIN_TIMEOUT_MS
   (90 s), which is the wedged-join backstop the awake failsafe exists for,
   and which no awake budget in this file charges. Charged whether or not
   the gesture ends in a release: the bound holds for the worst gesture
   there is. A follow-up window (owed-window chain) is not charged: it is
   admitted by wake_flow_headroom_for_window() instead. */
#define CHORE_WORST_PAINT_MS WAKE_FLOW_WORST_PAINT_MS
#define CHORE_WORST_EVENT_WINDOW_MS WAKE_FLOW_EVENT_WINDOW_MS
#define CHORE_BUDGET_WINDOWS \
    (((uint32_t)CHORE_ACK_COALESCE_BUDGET_MS + (uint32_t)CHORE_PAINT_QUIET_MS - 1u) / (uint32_t)CHORE_PAINT_QUIET_MS)
#define CHORE_WORST_PAINTS ((CHORE_BUDGET_WINDOWS > 2u ? CHORE_BUDGET_WINDOWS : 2u) + 1u)
#define CHORE_WORST_GESTURE_MS                                                            \
    ((uint32_t)CHORE_ACK_COALESCE_BUDGET_MS + CHORE_WORST_PAINTS * CHORE_WORST_PAINT_MS + \
     (uint32_t)REWARD_TONE_MAX_MS + (uint32_t)REWARD_TONE_DRAIN_MS + CHORE_WORST_EVENT_WINDOW_MS)
_Static_assert(CHORE_WORST_GESTURE_MS <= (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u / 2u,
               "MAGTAG_CHORE_ACK_BURST_MS / MAGTAG_CHORE_PAINT_QUIET_MS allow a chore gesture whose worst case "
               "(budget + every repaint it permits, each as a full refresh, the reward chime and the "
               "release's event window) exceeds half the awake failsafe");

/* THE FINAL-MINUTE WAKE, held under the same failsafe. It is the longest
   legitimate wake: the planner lands it SLEEP_PLAN_EVENT_LEAD_SEC before the
   expiry (plus the render-grid wait's bound for a late landing), the
   countdown runs to zero, the expiry alert plays out (its own poll bound:
   CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES * 30 + 10 iterations of 100 ms, as
   alerts.c sets it), and the expiry then owes one event window and the
   repaint its join may owe. Two paints are charged (the alert's own
   repaint and the join's), each as a full refresh. A follow-up window is
   NOT charged: at the defaults this leaves ~18 s, less than a window, so the
   follow-up's headroom test refuses it in exactly the worst case. All
   against the whole failsafe, not half: nothing else shares this wake.

   THE ALARM-AND-PAINT TERM IS THE LONGEST OF THREE PATHS, because a break
   due at the expiry instant takes the alarm (wake_flow_expire_or_break) and
   wake_flow_maybe_start_break then has two ways to go:
     expiry   - the expiry alert (CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES * 30 + 10
                iterations of 100 ms) and its two paints;
     break    - the break alarm (CONFIG_MAGTAG_BREAK_ALARM_CYCLES * 22 + 10)
                and the one paint of the break screen;
     bed time - a break that would cross bed time engages the lock instead
                (lock_gate_bedtime_engage): two display_bedtime() paints
                around ALERT_BEDTIME, whose bound is (BREAK_ALARM_CYCLES * 50
                + 10) * 100 ms (alerts.c), then lock_window()'s event window,
                which is the one window charged below.
   All three alarm lengths are Kconfig ranges 1..20, so none is always the
   longest. At the defaults (5 and 3 cycles) the expiry and bed-time alarms
   are both 16.0 s (160 iterations of 100 ms), so with two paints each the
   term is 24.0 s and the total 161.5 s of the 180 s failsafe (earlier
   prose said 15.1 s and 160.6 s: 5 * 30 + 10 is 160 iterations, 16.0 s).
   At 7 break cycles the bed-time path alone is 36.0 s + 8 s and the total
   181.5 s, which the assert now refuses; charging only the expiry and break
   alarms reads 161.5 s there (the break path is 16.4 s + one 4 s paint =
   20.4 s, under the expiry's 24.0 s, so the term does not move) and lets it
   through. */
#define WAKE_FLOW_MAX_U32(a, b) ((a) > (b) ? (a) : (b))
#define WAKE_FLOW_EXPIRY_ALERT_MS (((uint32_t)CONFIG_MAGTAG_EXPIRY_ALARM_CYCLES * 30u + 10u) * 100u)
#define WAKE_FLOW_BREAK_ALERT_MS (((uint32_t)CONFIG_MAGTAG_BREAK_ALARM_CYCLES * 22u + 10u) * 100u)
#define WAKE_FLOW_BEDTIME_ALERT_MS (((uint32_t)CONFIG_MAGTAG_BREAK_ALARM_CYCLES * 50u + 10u) * 100u)
#define WAKE_FLOW_FINAL_PATH_MS                                                                    \
    WAKE_FLOW_MAX_U32(WAKE_FLOW_MAX_U32(WAKE_FLOW_EXPIRY_ALERT_MS + 2u * WAKE_FLOW_WORST_PAINT_MS, \
                                        WAKE_FLOW_BREAK_ALERT_MS + 1u * WAKE_FLOW_WORST_PAINT_MS), \
                      WAKE_FLOW_BEDTIME_ALERT_MS + 2u * WAKE_FLOW_WORST_PAINT_MS)
#define WAKE_FLOW_FINAL_MINUTE_WORST_MS                                                                                \
    (((uint32_t)SLEEP_PLAN_EVENT_LEAD_SEC + (uint32_t)WAKE_FLOW_GRID_WAIT_MAX_SEC) * 1000u + WAKE_FLOW_FINAL_PATH_MS + \
     WAKE_FLOW_EVENT_WINDOW_MS)
_Static_assert(WAKE_FLOW_FINAL_MINUTE_WORST_MS <= (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u,
               "the final-minute wake (lead + grid wait, the longest of the expiry, break and bed-time paths "
               "with their paints, and the event window) exceeds the awake failsafe: raise MAGTAG_MAX_AWAKE_SEC "
               "or shorten the expiry or break alarm");

/* ---- Button C's counted clicks: the knobs and the worst case --------------

   QUIET WINDOW AND BUDGET are Kconfig (MAGTAG_SWAP_COUNT_QUIET_MS,
   MAGTAG_SWAP_COUNT_BUDGET_MS) with NO #ifndef fallback, exactly as the chore
   gesture's two are: a renamed or deleted symbol then breaks the firmware
   build instead of compiling against a figure nobody can see, and
   test/CMakeLists.txt supplies non-default values so a literal left at a call
   site fails test_wake_flow.

   THE POLL is not a knob. 20 ms, finer than the chore coalescer's 50: the
   release gate (button_latch.h) learns a pad came back up only from a level
   sample, and every take is one, so the poll is the gate's resolution — a
   press made before the sample that sees the release is LOST. Counting taps
   at 150-250 ms cannot afford the 50 ms that costs the checklist. It is
   cheap: one masked take (a critical section and four pad reads) per 20 ms,
   for at most the budget. */
#define SWAP_COUNT_POLL_MS 20u
#define SWAP_COUNT_QUIET_MS CONFIG_MAGTAG_SWAP_COUNT_QUIET_MS
#define SWAP_COUNT_BUDGET_MS CONFIG_MAGTAG_SWAP_COUNT_BUDGET_MS
_Static_assert(SWAP_COUNT_QUIET_MS > 0, "a zero quiet window commits before the second press can land");
_Static_assert(SWAP_COUNT_BUDGET_MS > 0, "a zero budget makes every swap commit without waiting for a count");
_Static_assert(SWAP_COUNT_POLL_MS * 1000u < BUTTON_LATCH_SWAP_REFRACTORY_US,
               "a poll as long as the short window would sample a pad less often than C may legally repeat");

/* THE WORST CASE THE BUDGET ALLOWS, in two layers. Every term is a bound and
   not an estimate of a typical wake, and the figures below are at the Kconfig
   defaults (quiet 1000 ms, budget 9000 ms, break alarm 3 cycles, one event
   window 42.5 s, one full paint 4 s). The test build overrides the swap knobs
   (410 / 1750), so it exercises the arithmetic but not these figures.

   LAYER ONE, THE GESTURE'S OWN COST, held under HALF the awake failsafe for the
   reason the chore gesture's is (the wake shares its ceiling with whatever
   came before it):
     budget          the gesture's WAITING, summed over every quiet window; the
                     loop leaves on whichever of window and budget comes first
                     and never overshoots either (the step is clamped), so the
                     last quiet window after the final press is INSIDE it;
     paints          the commit's paint and the repaint a network join can owe,
                     each as a FULL refresh plus the driver's 1 s gap
                     (WAKE_FLOW_WORST_PAINT_MS, 4 s) — a partial is cheaper and
                     full is the figure that cannot be undercut. The commit's
                     paint is the FINAL one, so this includes it. The other
                     shape the tail can take is the break START path, which
                     replaces the paints with the break alarm and its one paint,
                     so the term is the longer of the two;
     event window    the ONE window the tail serves (WAKE_FLOW_EVENT_WINDOW_MS,
                     the worst case of its timeouts); a swap raises no debt of
                     its own, but a B press in an earlier join poll can have.
   No chime term: a swap plays no sound. 9000 + 11600 + 42500 = 63.1 s against
   the 90 s half-failsafe.

   LAYER TWO, EACH ENTRY PATH WITH WHAT PRECEDES THE GESTURE ON IT, held under
   the WHOLE failsafe (nothing is left to share it with, because the terms are
   named):
     the EXT1 wake press   the rollover's own network window, which runs ahead
                           of it on the first press after midnight
                           (wake_flow_handle_day_rollover): 42.5 + 63.1 =
                           105.6 s;
     a latched C on a tick wake   the rollover's window and the wake's own sync
                           window (the rollover resets next_ntp_sync, so the
                           sync follows it), the render-grid wait
                           (WAKE_FLOW_GRID_WAIT_MAX_SEC) and the minute's own
                           paint, then the gesture: 42.5 + 42.5 + 25 + 4 + 63.1
                           = 177.1 s. This is the tightest of the three: at a
                           180 s failsafe it admits a budget of at most 11.9 s,
                           above the Kconfig range's 10 s ceiling.
   WHAT NEITHER LAYER CHARGES, stated so that nobody reads more into the assert
   than it says: the follow-up window of an owed-window chain (WAKE_FLOW_OWED_-
   WINDOWS_MAX is 2) is admitted by wake_flow_headroom_for_window() against the
   failsafe itself, so it cannot be the one that overruns; an expiry alert or a
   second owed window ahead of the drain on a tick wake (a timer that expired
   in this very tick, a B pressed in the sync's join poll), whose own worst
   case is the final-minute assert's above; an update check or download the
   rollover's window arms (ota_flow.c arms its own failsafe for it, ota_timing.h);
   and the event watch that follows
   the gesture (maybe_wait_for_event), bounded by SLEEP_PLAN_WATCH_SEC and the
   failsafe. A tick wake that stacks all of those is over the failsafe with or
   without a gesture — the failsafe is the arbiter there, and the gesture adds
   only its 9 s of waiting to it. */
#define SWAP_COUNT_WORST_TAIL_MS \
    WAKE_FLOW_MAX_U32(2u * WAKE_FLOW_WORST_PAINT_MS, WAKE_FLOW_BREAK_ALERT_MS + 1u * WAKE_FLOW_WORST_PAINT_MS)
#define SWAP_COUNT_WORST_GESTURE_MS \
    ((uint32_t)SWAP_COUNT_BUDGET_MS + SWAP_COUNT_WORST_TAIL_MS + (uint32_t)WAKE_FLOW_EVENT_WINDOW_MS)
#define SWAP_COUNT_WORST_EXT1_MS ((uint32_t)WAKE_FLOW_EVENT_WINDOW_MS + SWAP_COUNT_WORST_GESTURE_MS)
#define SWAP_COUNT_WORST_TICK_MS                                                                \
    (2u * (uint32_t)WAKE_FLOW_EVENT_WINDOW_MS + (uint32_t)WAKE_FLOW_GRID_WAIT_MAX_SEC * 1000u + \
     WAKE_FLOW_WORST_PAINT_MS + SWAP_COUNT_WORST_GESTURE_MS)
_Static_assert(SWAP_COUNT_WORST_GESTURE_MS <= (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u / 2u,
               "MAGTAG_SWAP_COUNT_BUDGET_MS allows a counted-swap gesture whose own worst case (the budget, the "
               "commit's paint and the join's repaint or the break alarm, and one event window) exceeds half the "
               "awake failsafe");
_Static_assert(SWAP_COUNT_WORST_EXT1_MS <= (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u,
               "MAGTAG_SWAP_COUNT_BUDGET_MS allows a counted swap on the EXT1 wake press whose worst case (the "
               "rollover's network window, then the gesture) exceeds the awake failsafe");
_Static_assert(SWAP_COUNT_WORST_TICK_MS <= (uint32_t)CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u,
               "MAGTAG_SWAP_COUNT_BUDGET_MS allows a counted swap on a tick wake whose worst case (the rollover's and "
               "the sync's network windows, the grid wait, the minute's paint, then the gesture) exceeds the awake "
               "failsafe");

/* The three ack buttons and the rows they tick, as a table rather than as
   `btn - BTN_B`: the arithmetic happens to work today only because the
   enum and BUTTON_CHORE_IDX_* run in step, which is a coincidence of two
   headers and not a fact either of them states. */
static const struct {
    button_id_t btn;
    uint8_t idx;
} k_chore_ack_buttons[] = {
    {BTN_B, BUTTON_CHORE_IDX_B},
    {BTN_C, BUTTON_CHORE_IDX_C},
    {BTN_D, BUTTON_CHORE_IDX_D},
};

/* Is a latched B/C/D THIS wake's to treat as an ack?

   All three terms are load bearing. s_chore_strip_lit is row C17 — only a
   wake a press caused claims the strip, so only such a wake spends real
   time waiting for another press. s_chore_acked narrows that to a wake in
   which an ack has ALREADY landed: that is what makes a window a
   continuation of a gesture rather than one CHORE_PAINT_QUIET_MS window
   of dead wake in front of a press nobody is making (the second site that
   called this "a quarter-second" and went stale when the knob moved off
   250; the window has since left that knob altogether, M2-T15). And
   timer_mode() is read LIVE because
   the mode can move under the wake (make_display_state()'s emptied-list
   guard reverts it when a config edit empties the list mid-wake), and a
   press consumed here that button_chore_ack_apply() would then refuse is a
   press destroyed — it mirrors that function's own gate rather than
   trusting the flag. In chore mode B, C and D are ALL acks (B's start is
   rebound, C no longer swaps, D is not the sync button), so consuming them
   cannot take a timer action away from anybody.

   WHICH OF THE THREE A CASE CAN ACTUALLY FAIL ON, measured rather than
   assumed, because "all three are load bearing" is the sort of claim this
   milestone keeps finding to be false. s_chore_acked and the mode read each
   die to one (a wake that acked nothing must spend no window; a mode
   reverted mid-wake must stop routing presses to acks). Deleting
   s_chore_strip_lit survives every case in the suite, and that is honest
   rather than a gap: both callers are inside the button handler, so row C17
   is enforced by WHERE this is called from, and the term is defence in depth
   against a future caller on a tick path. Keep it, and do not add a case for
   it — a case that cannot fail is worse than no case. */
static bool wake_flow_chore_acks_are_ours(void) {
    return s_chore_strip_lit && s_chore_acked && timer_mode() == APP_MODE_CHORES;
}

/* Apply EVERY ack sitting in the latch, and that is the point of taking a
   mask rather than asking button_latch_pick(): pick answers with ONE
   button, so the existing latch drains lose a simultaneous second press
   outright. Two boxes ticked within a poll of each other is precisely the
   case §2.5 names, so here each bit gets its own apply and therefore its
   own flip.

   MASKED, so A is left exactly where it was: the mode toggle is not an ack,
   and wake_flow_take_gesture_toggle() below is what takes it. (This said
   "the tail's own bare take still owns it" until M2-T15's fix pass, and
   that was the defect rather than a description: the bare take DISCARDS.)
   Returns whether anything applied — a refusal (a two-chore list and ✓3)
   consumes the press and reports nothing, which is what every other
   refusal on the ack paths already does. */
static bool wake_flow_take_chore_acks(time_t *now) {
    if (!wake_flow_chore_acks_are_ours()) {
        return false;
    }
    uint8_t mask = 0;
    for (size_t i = 0; i < sizeof k_chore_ack_buttons / sizeof k_chore_ack_buttons[0]; i++) {
        mask |= (uint8_t)(1u << (int)k_chore_ack_buttons[i].btn);
    }
    const uint8_t latched = buttons_take_pressed_mask(mask);
    if (latched == 0) {
        return false;
    }
    bool applied = false;
    for (size_t i = 0; i < sizeof k_chore_ack_buttons / sizeof k_chore_ack_buttons[0]; i++) {
        if ((latched & (uint8_t)(1u << (int)k_chore_ack_buttons[i].btn)) == 0) {
            continue;
        }
        *now = hal_time_now();
        if (wake_flow_apply_chore_ack(k_chore_ack_buttons[i].idx, *now)) {
            applied = true;
        }
    }
    return applied;
}

/* BUTTON A DURING A CHORE GESTURE — the press that ENDS it (M2-T15 fix
   pass). Returns whether the toggle APPLIED.

   THE DEFECT: nothing on the button-wake path took A once an ack had
   landed. A press made before the first paint was eaten by the handler's
   bare stale-edge drain, and one made during any later window or paint sat
   in the latch until deep sleep discarded it. So a child who ticked the last
   chore, saw the gate go green and pressed A a second later to go back to
   Timers got nothing at all — no toggle, no pixel, no repaint. M2-T15 made
   that dead zone a quiet window after every ack plus every paint, up to the
   whole burst.

   TAKEN HERE, WHERE IT LANDS, and dispatched through the same A arm every
   other caller uses, so button_a_toggle_allowed()'s refusal is untouched: a
   refused A is consumed and changes nothing, and the gesture goes on
   exactly as if it had not been pressed (it grants no window — the same
   rule as a refused ack).

   AN APPLIED A ENDS THE GESTURE, and it needs no flag of its own to do it:
   the mode is now TIMERS, so wake_flow_chore_acks_are_ours() answers false
   from here on, which closes the window, stops the tail after its paint,
   and stops this helper too — so A can apply at most ONCE per wake by this
   route. That last property is what keeps the paint bound (the tail's
   comment counts the one paint an A can add). The paint that follows is a
   FULL refresh by the ordinary route: the arm sets s_mode_toggled.

   B, C AND D PRESSED AFTER A are timer buttons again — the gesture is over
   and they no longer mean acks — and this wake treats them the way every
   Timers-mode button wake treats a press made during its own action: one
   before the paint is a stale edge the handler's drain drops, and one
   during or after the paint is not acted on. Acting on them instead would
   mean starting or swapping a timer from a press made before the Timers
   screen was even on the glass. That is the Timers-mode residual of M2-T12
   (a press made during a button wake's refresh), not a discard this code
   adds, and it is deferred with it.

   AFTER THE ACK TAKE IN EVERY POLL, never before: within one poll the two
   presses' order is unknowable, and an ack applied first is reversible (the
   same button again) where an ack routed to a timer action after the toggle
   is a start nobody asked for. */
static bool wake_flow_take_gesture_toggle(time_t *now) {
    if (!wake_flow_chore_acks_are_ours()) {
        return false;
    }
    if (buttons_take_pressed_mask((uint8_t)(1u << BTN_A)) == 0) {
        return false;
    }
    *now = hal_time_now();
    bool swapped = false; /* the A arm clears it; nothing here reads it */
    /* allow_net_window false: the A arm never consults it, and nothing on
       this path may open a window. */
    return wake_flow_dispatch_button_action(BTN_A, now, timer_get_state(), false, &swapped);
}

/* Everything a chore gesture can take from the latch in one go: the acks,
   then A. Returns whether either APPLIED, which is what owes the panel a
   repaint. Both helpers are always called — `|` and not `||` would read the
   same, but two statements say it without relying on anyone noticing. */
static bool wake_flow_take_chore_gesture(time_t *now) {
    const bool acked = wake_flow_take_chore_acks(now);
    const bool toggled = wake_flow_take_gesture_toggle(now);
    return acked || toggled;
}

/* ONE QUIET WINDOW: poll for acks until CHORE_PAINT_QUIET_MS passes with
   none applying, or the wake's burst budget is gone, whichever is first.
   Shared by the window before the first paint and every window the tail
   opens after one, which is what makes them one budget and one rule.

   TWO CLOCKS, and they are different questions. `idle_ms` is how long since
   an ack APPLIED, so it answers "is the person still pressing?" — that is
   the CHORE_PAINT_QUIET_MS window, and it being sliding is why a mis-press
   correction is not a special case.
   APPLIED AND NOT MERELY LANDED, which this said until M2-T12's fix pass and
   which the loop below has never done: a press the ack REFUSES (Button D on
   a two-row list, so there is no ✓3) is consumed and reports nothing, and
   granting it another full window would buy awake time on a battery for a
   press that cannot ever change anything — on the one screen where a child
   can sit pressing the same dead button. The refusal still costs the poll it
   arrived in, so a person who then presses a live row is inside the window
   that was already running; what it does not do is extend one.
   `*spent_ms` is the whole burst and never resets — it is the CALLER's, and
   carried across every window of the wake — so it answers "is this still a
   person?" — the flaky-pad bound, which is the one thing the old window
   COUNT was carrying that had to survive.

   THE STEP IS CLAMPED TO WHICHEVER BOUND IS NEARER so the loop cannot
   overshoot either one, which is what keeps one window's cost
   min(CHORE_PAINT_QUIET_MS, what is left of CHORE_ACK_COALESCE_BUDGET_MS)
   when nothing lands — never more — however the knobs are set relative to
   each other: a board can put the poll above the window, or the window
   above the budget, and neither becomes a silent extra delay.
   NOT "exactly one idle window whatever the knobs are": with the window
   above the budget the lone-ack cost IS the budget, the loop leaving on
   spent_ms rather than on idle_ms, and both Kconfig ranges reach it. The
   figure test_t15_a_lone_ack_waits_the_quiet_window_not_the_hold pins is
   the idle window because test_wake_flow is built with a budget well above
   it, which is the ordinary relation and not a guarantee of the clamp.

   A THIRD WAY OUT: Button A. An applied toggle ends the gesture (see
   wake_flow_take_gesture_toggle), and the first loop term is how — it is
   also what makes a call after A has already landed return at once, with
   nothing spent.

   C17 IS PRESERVED THROUGH ALL OF THIS. Nothing here paints: every flip
   goes through wake_flow_apply_chore_ack(), whose paint is guarded on
   s_chore_strip_lit, and that flag is still written in exactly one place. */
static void wake_flow_wait_for_chore_quiet(time_t *now, uint32_t *spent_ms) {
    uint32_t idle_ms = 0; /* since the last ack APPLIED — see the two clocks above */
    while (wake_flow_chore_acks_are_ours() && idle_ms < CHORE_PAINT_QUIET_MS &&
           *spent_ms < CHORE_ACK_COALESCE_BUDGET_MS) {
        uint32_t step = CHORE_ACK_COALESCE_POLL_MS;
        if (step > (uint32_t)CHORE_PAINT_QUIET_MS - idle_ms) {
            step = (uint32_t)CHORE_PAINT_QUIET_MS - idle_ms;
        }
        if (step > (uint32_t)CHORE_ACK_COALESCE_BUDGET_MS - *spent_ms) {
            step = (uint32_t)CHORE_ACK_COALESCE_BUDGET_MS - *spent_ms;
        }
        hal_delay_ms(step);
        idle_ms += step;
        *spent_ms += step;
        if (wake_flow_take_chore_acks(now)) {
            idle_ms = 0; /* another full window: the gesture is still going */
        }
        (void)wake_flow_take_gesture_toggle(now); /* applied: the loop's first term ends the window */
    }
}

/* Take what is latched now, then hold the panel open while presses keep
   landing. The window BEFORE the first paint.

   VOID, AND IT USED TO RETURN "whether any ack applied, which is the
   caller's cue that the panel owes a repaint" — a sentence that was false
   for as long as it stood. The one call site discards the value with a
   `(void)`, because the render below it is unconditional: every press that
   reaches this handler owes a repaint whether or not it was an ack. So the
   flag was tracked, returned, and dropped, and M2-T12 found it by mutating
   the assignment away and watching the whole suite pass. Keep it void: a
   value no caller reads is a value no case can pin, and the ONE consumed
   answer on this path — wake_flow_take_chore_gesture()'s in the tail loop
   below the render, where every further refresh hangs on it — is still a
   bool.

   THE FIRST TAKE PAYS NO WAIT, deliberately: it collects whatever was
   latched while the apply and the strip paint ran, so waiting first would
   only delay that press's flip. The OTHER first take — the one that collects a press
   made during the panel refresh — is wake_flow_repaint_chore_acks_until_-
   quiet()'s, below the render. */
static void wake_flow_coalesce_chore_acks(time_t *now, uint32_t *spent_ms) {
    (void)wake_flow_take_chore_gesture(now); /* an A made since the apply ends it here */
    if (!wake_flow_chore_acks_are_ours()) {
        return; /* not our strip, not our wake: no window to grant */
    }
    wake_flow_wait_for_chore_quiet(now, spent_ms);
}

/* THE TAIL: a press made during a paint re-opens the quiet window, and the
   panel paints again only once that window closes (M2-T15).

   The refresh holds the CPU with nothing polling, so a press made during it
   is latched and found by the take at the top of this loop. Before M2-T15
   that take was followed by an IMMEDIATE repaint, which is what split a
   natural press-pause-press gesture into two refreshes on the board: the
   pause outlasted the window, the panel started, the next press landed
   inside the paint, and the tail painted again the moment the first one
   finished. Now the press gets its flip at once (the pixels are the fast
   channel) and the panel waits for the gesture to settle again, however
   many presses that takes, before it paints the result once.

   IT ALSO RETIRES AN M2-T12 RESIDUAL: a press made during the SECOND
   refresh used to be latched and then thrown away at deep sleep, because
   there was only ever one take below the render. Here every paint is
   followed by a take while budget remains.

   BOUNDED HARD, because each iteration is an e-ink refresh — power, and
   panel wear. The budget (`*spent_ms`, shared with the window before the
   first paint) counts WAITING only; see its macro for why panel time is
   not counted and does not need to be. Two rules make it a bound on
   paints as well as on waiting:
     - while budget remains, every repaint is preceded by a window that
       spends min(quiet window, what is left) of it — never zero
       (_Static_assert at the macro) — so the budget runs out;
     - once it has, the loop paints the press it just took and STOPS. That
       one paint is owed: the ack already applied and flipped its pixel, and
       leaving it off the glass would put the panel and the strip in
       disagreement until the next wake. A press made during THAT paint is
       left in the latch for deep sleep to discard, which is the bound
       doing its job, not a regression — it can only happen after a gesture
       has already spent the whole budget.
   EXCEPT BUTTON A, which gets one take past the budget and the paint it
   owes. A is not a flaky pad's to use up: it ends the gesture, so it can
   apply at most once per wake (wake_flow_take_gesture_toggle), and dropping
   it after a long gesture would be exactly the dead mode button this fix
   pass exists to remove. One more paint, once, is what that costs.
   So a pad that fires once per paint and never otherwise gets
   max(2, ceil(budget / window)) paints — every window before a paint spends
   min(window, what is left), and a budget no larger than one window still
   pays the first paint and the owed one past it — plus at most ONE for A;
   a pad that fires continuously gets two (the window slides to the budget,
   then the post-budget repaint), again plus at most one for A. At the
   defaults that is 7 (8 with A). CHORE_WORST_PAINTS below states the bound
   and a _Static_assert holds the knobs to it.
   test_t15_the_burst_budget_does_not_count_panel_time and
   test_t15_a_continuous_pad_gets_one_paint_past_the_budget pin the two.

   ONLY THE FIRST REPAINT AFTER A BREAK END IS FULL, and that is why this
   calls render_action_result_as(). s_break_ended is wake-sticky, so through
   the plain render every repaint of this loop after a break end was a FULL
   refresh — up to the whole bound of them, ~3 s and a flash each, in one
   gesture, for a checklist whose layout had not moved since the first. The
   promotion exists to put the break end ON the glass; once a render has
   painted it, a later tick of a box is an ordinary partial. A break end
   drained BEFORE this loop has already been painted by the handler's render
   (finish_or_break_painting), and one drained inside it — by an ack, which re-asserts
   chore mode — is painted by the very next render, which is still promoted.
   Scoped to this loop because it is the only caller that paints the same
   layout repeatedly in one wake; the other callers keep the wake-sticky
   rule. test_t15_only_the_first_tail_repaint_after_a_break_end_is_full pins
   it. */
static void wake_flow_repaint_chore_acks_until_quiet(time_t *now, uint32_t *spent_ms) {
    bool break_end_on_glass = wake_flow_break_ended_this_wake(); /* the handler's render painted it */
    while (wake_flow_take_chore_gesture(now)) {
        wake_flow_wait_for_chore_quiet(now, spent_ms); /* returns at once when the budget is gone, or after A */
        render_action_result_as(BTN_NONE, timer_get_state(), *now, false, break_end_on_glass);
        break_end_on_glass = wake_flow_break_ended_this_wake();
        if (*spent_ms >= CHORE_ACK_COALESCE_BUDGET_MS) {
            /* The budget is spent: one paint past it, never more — but an A
               made during that paint still gets its toggle and its paint. */
            if (wake_flow_take_gesture_toggle(now)) {
                render_action_result_as(BTN_NONE, timer_get_state(), *now, false, break_end_on_glass);
            }
            break;
        }
    }
    /* The gesture's release, held back until now (button wakes), and any
       made by a press that landed during a paint: the tail's window was
       joined before this loop, so nothing downstream serves it. After the
       last paint (the loop's last act) and after the chime (which ran
       inside the ack that made it): ONE window for the whole gesture, so
       no ack waits on the radio. The budget below charges that one
       window. In chore mode the join poll refuses B and no timer runs, so
       the join raises no debt; the one way it can (an A that toggled the
       gesture back to Timers) gets the owed-window follow-up, which is
       admitted by awake headroom and not charged to the budget. */
    wake_flow_release_deferred_publish();
    wake_flow_publish_owed_window();
}

/* ---- BUTTON C'S COUNTED CLICKS ------------------------------------------

   The wake press on C, in Timers mode, opens a gesture instead of swapping
   once. The CANDIDATE starts at the timer after the one that is selected
   (timer_slot_after); every further C press inside a sliding quiet window
   moves it one more, wrapping through Screen, and each step shows the
   candidate's number on the strip in binary (status_led_swap_count_show:
   ordinal among enabled timers, Screen = 1, least significant bit on the
   leftmost pixel). When the window lapses — or the budget is spent — the
   candidate is committed ONCE (timer_select_slot) and the panel paints ONCE,
   through the render decision a single swap has always used, so the
   promotions to a full refresh (the break layout, a screen-kind change, a
   lock screen on the glass, the Nth paint) apply unchanged and nothing here
   forces one. The state is two locals and a counter: nothing is written, and
   no rtc_state_t field exists for it, until the commit.

   WHAT IS DECIDED WHERE. The step, the ordinal, the commit-or-nothing
   decision (a lap that lands home writes nothing: timer_select_slot refuses
   it), the strip's picture and whether a no-commit lap still owes a paint are
   all pure and tested where they live (test_timer, test_status_led,
   test_wake_policy). This function is the loop around them and the two
   strip/window side effects; test_wake_flow pins what the loop does.

   TWO PATHS OPEN ONE, through the one wake_flow_counted_swap: the EXT1 wake
   press, and a C latched while a tick wake was awake (a press in its sync,
   grid wait or render), which that wake's latch drain takes. Presses made
   before the drain are one bit in the latch and count once; the ones after it
   are counted. A C made in the break tail's poll is still one swap through
   wake_flow_dispatch_button_action: the tail ends its watch on the first
   applied press by design, and what the press repaints has already been
   joined. In Chores mode C is the second chore tick and the gesture is not
   consulted at all.

   THE SHORT REFRACTORY WINDOW belongs to the gesture and nothing else: it is
   installed here, after the mode is final for this wake (the break-end drain
   has run; the mode cannot change inside the gesture, because the only
   mode button, A, is not acted on while it runs), and put back before the
   commit on EVERY exit. The wake press that opened it was seeded into the latch
   at the default window when the buttons armed; installing the guard restamps
   it with the short window and the gesture's settle, so a tap 120 ms or more
   after arming counts. Its own release bounce is still refused, by the release
   gate and the settle exactly as for every counted tap
   (button_latch_restamp_running says why).

   WHAT HAPPENS TO OTHER BUTTONS: they are not taken here (the take is masked
   to C), so a B, D or A pressed mid-gesture stays latched for its whole
   length, does not end it, does not join it and does not stretch the window.
   Afterwards the handler's stale-edge drain (buttons_take_pressed, just below
   the dispatch) drops it, exactly as it drops a B made during any other
   Timers-mode button wake. Nothing acts on it.

   THE STRIP. The count owns all four pixels for the length of the gesture
   (status_led.h, the sixth claimant). Nothing else can claim it meanwhile: the
   gesture is entered only when the active timer is not RUNNING, so no
   countdown or expiry can be live, and no window opens inside it. On EVERY
   exit of a gesture that opened (a commit, a lap home, a spent budget) the
   strip is released the way the countdown releases it: wipe
   (neopixel_stop), then the state pixel through the one status wrapper.
   test_swap4 pins the order.

   ENDS ON WHICHEVER COMES FIRST of the quiet window and the budget, and the
   step is clamped to the nearer so neither overshoots (the chore coalescer's
   rule). The budget is waiting only, which is all that costs here: the paint
   that follows is charged by SWAP_COUNT_WORST_GESTURE_MS. */
typedef enum {
    SWAP_GESTURE_REFUSED = 0, /* a swap is not allowed (RUNNING, or no extras): no gesture opened */
    SWAP_GESTURE_COMMITTED,   /* the selection moved, once */
    SWAP_GESTURE_HOME,        /* the count came round to the timer it started on: nothing written */
} swap_gesture_t;

/* C's press guard for the gesture: the short refractory window AND the longer
   release settle, installed together when the gesture opens and put back
   together on the way out (button_latch.h says what each is for). One helper
   so the two can never be separated. Installing it also restamps the press
   already running on C (the seeded wake press, on a button wake) so the tap
   right after it meets the short window, not the seed's 300 ms. Putting it
   back does not restamp: the last counted tap keeps the guard it was counted
   under. */
static void wake_flow_swap_press_guard(bool counting) {
    buttons_set_refractory(BTN_C, counting ? BUTTON_LATCH_SWAP_REFRACTORY_US : BUTTON_LATCH_REFRACTORY_US);
    buttons_set_settle(BTN_C, counting ? BUTTON_LATCH_SWAP_SETTLE_US : BUTTON_LATCH_RELEASE_SETTLE_US);
    if (counting) {
        buttons_restamp_running(BTN_C);
    }
}

static swap_gesture_t wake_flow_swap_count_gesture(void) {
    if (!timer_swap_allowed()) {
        /* Today's refusal, with today's feedback: no strip, no wait, and the
           handler still paints once. */
        const timer_state_t state = timer_get_state();
        (void)state; /* only the log reads it, and the host build's log macro drops its arguments */
        ESP_LOGI(TAG, "button C swap unavailable (state %d)", (int)state);
        return SWAP_GESTURE_REFUSED;
    }
    int candidate = timer_slot_after(timer_active_slot());
    wake_flow_swap_press_guard(true);
    status_led_swap_count_show((uint8_t)timer_slot_ordinal(candidate));

    uint32_t idle_ms = 0;  /* since the last press counted: the sliding window */
    uint32_t spent_ms = 0; /* all of it: the hard bound */
    while (idle_ms < SWAP_COUNT_QUIET_MS && spent_ms < SWAP_COUNT_BUDGET_MS) {
        uint32_t step = SWAP_COUNT_POLL_MS;
        if (step > (uint32_t)SWAP_COUNT_QUIET_MS - idle_ms) {
            step = (uint32_t)SWAP_COUNT_QUIET_MS - idle_ms;
        }
        if (step > (uint32_t)SWAP_COUNT_BUDGET_MS - spent_ms) {
            step = (uint32_t)SWAP_COUNT_BUDGET_MS - spent_ms;
        }
        hal_delay_ms(step);
        idle_ms += step;
        spent_ms += step;
        if (buttons_take_pressed_mask((uint8_t)(1u << BTN_C)) != 0) {
            candidate = timer_slot_after(candidate);
            status_led_swap_count_show((uint8_t)timer_slot_ordinal(candidate));
            idle_ms = 0;
        }
    }

    wake_flow_swap_press_guard(false);
    const bool committed = timer_select_slot(candidate);
    neopixel_stop(); /* wipe the count; pixels 1-3 have no state painter to overwrite them */
    wake_flow_show_status_leds();
    ESP_LOGI(TAG, "button C: counted to slot %d, %s", candidate, committed ? "selected" : "back where it started");
    return committed ? SWAP_GESTURE_COMMITTED : SWAP_GESTURE_HOME;
}

bool wake_flow_break_end(void) {
    time_t now = hal_time_now();
    timer_break_tick(now);
    int32_t overdue = 0;
    if (!timer_break_take_ended(now, &overdue)) {
        return false;
    }
    s_break_ended = true;
    display_lock_art_end(SPRITE_LOCK_BREAK); /* the break's art episode is over */
    /* Design row C16's break-end revert, and it belongs HERE — inside the
       take, above the chime decision — for two separate reasons.
       INSIDE THE TAKE, because the take is what makes this a break END
       rather than merely a wake during a break. Hoisted above the
       `if (!...)` it would fire on every wake and chore mode could never
       survive one, which reads in the field as "the mode button does
       nothing".
       ABOVE THE CHIME, because the break is just as over when
       wake_policy_break_chime refuses (an extra is running, or the end was
       observed late) and that path returns early a few lines below. The
       wake-sticky flag set on the line above already forces a full refresh
       on both paths, so a revert hung off the chime would leave chore mode
       standing on exactly the repaint that has no other explanation.
       The mode is a render selector, so this changes the PAINT and nothing
       else: no tick, no expiry, no sleep plan reads it. The other two
       edges are timer_reset()'s memset (day rollover, which is why
       APP_MODE_TIMERS is 0 — timer.h) and the emptied-list guard in
       make_display_state(). The final ack is deliberately not an edge.

       AND IT IS UNCONDITIONAL — no `if (timer_mode() != APP_MODE_TIMERS)`
       — which is the opposite of how the emptied-list guard 150 lines up
       reasons, so the difference is written down rather than left to look
       like one of the two sites was not thought about.
       That guard tests the mode to keep an RTC write out of the path of
       EVERY PAINT ON EVERY DEVICE with no chores configured, which today
       is all of them: without the test it would store on a code path the
       whole fleet runs several times a day, forever. This site is the
       opposite shape. It is reached only by a break that has just ENDED —
       a handful of times on a day a break was earned, never on most days
       at all — so the write it saves is unmeasurable, while the test it
       would add is a branch no test can distinguish from its absence
       (the stored byte is identical either way). That is an unpinned
       guard, and an unpinned guard is the more expensive of the two.
       Frequency is the whole of the difference: where the cost argument
       bites, pay for it with a branch; where it does not, do not buy one.
       The two sites reason oppositely because their traffic differs by
       four orders of magnitude, not because the rule changed. */
    timer_set_mode(APP_MODE_TIMERS);

    bool extra_running = timer_any_extra_running();
    if (!wake_policy_break_chime(extra_running, overdue)) {
        ESP_LOGI(TAG, "Break ended silently (%s, %ld s late)", extra_running ? "timer running" : "observed late",
                 (long)overdue);
        return true;
    }

    audio_break_over_chime();
    /* The chime and the return are the same event: the break is over, so
       you go back to whatever it interrupted — which is not necessarily
       Screen, since a break can now be earned entirely by a non-eligible
       extra (rule 8). Cannot be refused here: a refusal means a RUNNING
       timer, which suppressed the chime above. */
    int interrupted = timer_break_interrupted_slot();
    if (timer_active_slot() != interrupted && timer_select_interrupted()) {
        /* Read AFTER the select — the log reports where selection landed,
           not where it started — and outside the argument list (HAZ-1). */
        const int selected = timer_active_slot();
        (void)selected;
        ESP_LOGI(TAG, "Break over: chimed, selection back to slot %d", selected);
    } else {
        ESP_LOGI(TAG, "Break over: chimed");
    }
    return true;
}

/* Deliberately a RAW take and not wake_flow_break_end(): by the time
   enter_deep_sleep() calls this the panel is done and the network task is
   gone, so every side effect the owner above performs — the tick, the
   chime, the snap back, the wake-sticky flag — would land after the last
   render and be seen by nobody. What is left is the report.

   Behaviour is unchanged by the move out of main.c APART FROM THE LOG
   TAG: this warning used to print under main.c's TAG="main" and now
   prints under "wake_flow". Serial output only — nothing parses it — but
   it is the one observable difference, so it is recorded here rather
   than left for someone to find while grepping a capture. */
bool wake_flow_report_undrained_break_end(void) {
    int32_t overdue = 0;
    if (!timer_break_take_ended(hal_time_now(), &overdue)) {
        return false;
    }
    /* The ONE exception to the raw-take rule in this function's header
       comment, and the exception is principled rather than convenient.
       Everything that rule refuses is an effect on THIS wake — a tick, a
       chime, a selection snap, the wake-sticky flag — all of which would
       land after the panel has finished and be seen by nobody. C16's mode
       is not in that category:
       it is an RTC byte the NEXT wake's paint reads, and the next wake is
       the earliest moment anything could act on it in any case.
       It has to be here because `take` CONSUMES. A break that ends after
       the last drain point in the wake — inside the pre-sleep event watch,
       or the second network window — is eaten by this safety net, and if
       only wake_flow_break_end() reverted, that edge would leave chore
       mode standing with nothing left to revert it, permanently. Both
       consumption sites revert, so "a consumed break end always leaves
       Timers" is one invariant rather than one-and-a-hole.
       Safe from the awake failsafe's esp_timer context, where the audio
       this function already refuses is not: a single-byte store into RTC
       memory takes no lock and allocates nothing. */
    timer_set_mode(APP_MODE_TIMERS);
    display_lock_art_end(SPRITE_LOCK_BREAK); /* same RTC-state reasoning: the NEXT wake's paint reads it */
    ESP_LOGW(TAG, "break end reached sleep undrained (%ld s late)", (long)overdue);
    return true;
}

bool wake_flow_break_end_repaint(void) {
    /* Drain BEFORE the paint, never after: the paint reads the ACTIVE
       slot, and a drain that snaps the selection back changes which slot
       that is. Painting first rendered the previous timer's remaining
       under the snapped-back timer's name and allocation. */
    if (!wake_flow_break_end()) {
        return false; /* nothing ended, or it was already consumed this wake */
    }
    paint_current_state_full();
    return true;
}

/* ---- the button guard matrix ------------------------------------------- */

/* What each entry point guarantees is in wake_flow.h — in particular why
   dispatch's signature is shaped the way it is, which is the part a
   future reader is most likely to want to "clean up". */

bool wake_flow_dispatch_button_action(button_id_t btn, time_t *now, timer_state_t before, bool allow_net_window,
                                      bool *selection_changed) {
    *selection_changed = false;
    switch (btn) {
        case BTN_A: {
            /* The Timers/Chores mode toggle (design 4.2, row C3). Reached
               from all three callers: the EXT1 decode below, the break
               tail poll, and the tick-wake latch drain — A is in both
               pick masks and in the wake mask (buttons_policy.c).

               THE THREE LINES AFTER THE REFUSAL ARE THE WHOLE ARM, and
               their order is the point. render_action_result() drains a
               pending break end before it paints, and that drain stores
               APP_MODE_TIMERS UNCONDITIONALLY (the long comment at
               wake_flow_break_end says why it is right to). So an arm that
               toggled and left the drain to the tail produces: toggle
               writes CHORES, drain writes TIMERS, panel paints Timers —
               the press silently undone, which in the field is
               indistinguishable from a dead mode button.

               Simply draining FIRST does not fix it, it only rotates it:
               the toggle would then flip from the reverted value, so a
               press made in chore mode would land back in chores. Both
               pure orderings have exactly one direction in which the panel
               ends up showing what it already showed. What has neither is
               apply, drain, then RE-ASSERT WHAT THE PRESS CHOSE, which is
               what these lines do — the drain's other effects (the chime,
               the snap back, the wake-sticky full refresh) all stand, and
               only its mode store is overruled.

               Overruling it is not a quarrel with C16. Design 4.2 justifies
               the break-end revert with "the kid did not press anything",
               and in this arm the kid just did. An explicit press beats an
               automatic revert; every other path into that revert is
               untouched.

               The drain has to happen HERE rather than being left to the
               tail, because re-asserting after the tail is not possible —
               the tail paints. Calling it twice is free: timer_break_take_ended
               is a consuming read, so the tail's call finds nothing.

               RESIDUAL, recorded rather than left to be found: it applies
               to any caller that has ALREADY drained the break end before
               entering the dispatch. Then the arm's own drain finds
               nothing, `chosen` was computed from the reverted mode, and a
               press made in chore mode during that one wake lands back in
               chores. It costs one more press, never a press that does
               nothing at all.

               There are TWO such callers, not one. Both are pinned:
                 - wake_flow_handle_button_wake (EXT1), which drains just
                   above its `before` capture. Pinned by
                   test_c3_an_ext1_wake_that_also_drains_a_break_end_toggles_from_timers.
                 - wake_flow_handle_timer_tick's latch drain, which is
                   reached only AFTER two unconditional wake_flow_break_end()
                   calls: the one just below its rollover + bedtime
                   prologue, and the one just below the render grid wait.
                   (Named by their neighbours rather than by line number:
                   this file moves, and the numbers that stood here —
                   ":1289 and :1343" — pointed into unrelated comment
                   blocks by the time anyone checked.) An earlier revision
                   of the comment at the EXT1 call site asserted this path
                   had no such prologue; it has one, and the residual is
                   therefore identical here. Pinned by
                   test_c3_a_tick_latch_drain_after_a_break_end_toggles_from_timers.

               wake_flow_poll_break_buttons is the only caller with no
               prologue, and so the only one the arm's ordering fully
               protects. Not fixed in either place: moving those drains is
               a change to B and C as well, since their position feeds
               `before`. */
            const btn_a_action_t act = button_a_apply();
            if (act == BTN_A_NONE) {
                /* A RUNNING active slot, or no chore list configured
                   (button_actions.h). Both are ordinarily kept off this
                   path by the wake mask, so an INFO line here is rare
                   rather than the per-mispress noise the unbound arm this
                   replaces was demoted to DEBUG for.

                   Returning before the drain, so a refused A leaves the
                   break-end edge exactly where a refused B leaves it —
                   latched, for a later consumer or the sleep safety net.
                   A refusal must not consume an edge it then cannot get
                   painted. */
                ESP_LOGI(TAG, "button A refused (state %d)", (int)before);
                return false;
            }
            const app_mode_t chosen = timer_mode(); /* read back, so the mapping has one home */
            (void)wake_flow_break_end();
            timer_set_mode(chosen);
            /* Past the refusal, so only an APPLIED toggle promotes the
               paint — see s_mode_toggled for why the promotion is needed
               and why it does not go through wake_policy_render. */
            s_mode_toggled = true;
            ESP_LOGI(TAG, "button A: %s",
                     (act == BTN_A_CHORES) ? "painting the chore checklist" : "back to the timer screen");
            return true;
        }
        case BTN_B:
            /* CHORE MODE REBINDS B TO ✓1 (design 2.4), and the branch sits
               ABOVE the break guard on purpose: 2.6 wants the checklist
               usable throughout a screen break, and that guard refuses a
               START, which is right for a start and wrong for a tick.

               `return` and not a fall-through, in BOTH directions. In
               chore mode B is the first ack button and nothing else, so a
               row that does not exist (a one-chore list has no ✓2, a
               two-chore list no ✓3) is a REFUSAL — not a quiet demotion
               to the timer action. A press that started the screen timer
               because a row happened to be missing is the ambiguity the
               three fixed rows exist to remove, arriving by a side door.

               Routed on the MODE ALONE here, while the apply re-checks the
               whole gate: the mode is one RTC byte and the row count is an
               NVS read, so the cheap half decides which action the press
               IS and the expensive half decides whether that action can
               run. */
            if (timer_mode() == APP_MODE_CHORES) {
                return wake_flow_apply_chore_ack(BUTTON_CHORE_IDX_B, *now);
            }
            /* THE break guard — a short circuit and a diagnostic, NOT a
               behavioural difference from the break gate inside
               button_b_apply(). Do not talk yourself into believing the
               painted and live states diverge here: all three production
               callers capture `before` from timer_get_state() on the line
               immediately before the dispatch call, with nothing in
               between (wake_flow_handle_button_wake,
               wake_flow_handle_timer_tick's latch drain, and
               wake_flow_poll_break_buttons). And when `before` is
               TIMER_BREAK the map refuses on every leg anyway
               (BTN_B_NONE), so dispatch returns false with or without
               this arm. What it buys is the INFO line naming the break as
               the reason — the map's refusal below cannot tell a break
               apart from an unreloadable expiry — and not walking into
               the map for a press that has nothing to do.

               `before` being by VALUE is load bearing all the same, just
               not here: it is the render policy's only account of the
               timer state the glass was painted from, which is what
               carries a C swap across a break (see wake_flow.h, and
               test_row4_a_swap_during_a_break_renders_full_end_to_end).
               Not the whole layout — that is display_screen_for()'s three
               terms, and the other two have their own records now.
               So the parameter stays, and so does keying this guard on it
               rather than on a second timer_get_state() call.

               It does NOT block the EXPIRED reload the map now performs
               during a break. TIMER_BREAK only ever lives on slot 0
               (timer.c writes it to screen_slot() and nowhere else), while
               `before` is the ACTIVE slot's state — so a break running
               behind a selected reloadable extra arrives here as
               TIMER_EXPIRED and walks straight through. The one case where
               `before` IS TIMER_BREAK is slot 0 selected, and slot 0 is
               Screen, which carries no def and can never reload anyway. */
            if (before == TIMER_BREAK) {
                ESP_LOGI(TAG, "button B ignored during screen break");
                return false;
            }
            /* Start/resume immediately — waiting on NTP first confused
               users. Sync runs after; any clock step is applied to the
               expiry via timer_shift_expiry (measured against the
               monotonic clock, which NTP cannot step). */
            switch (button_b_apply(*now)) {
                case BTN_B_STARTED:
                case BTN_B_RESUMED:
                    /* The strip flips straight after the apply, with NO
                       pre-press hold. The WHITE/AMBER -> GREEN transition
                       is the acknowledgement, and it is not delayed.
                       test_t8_neither_the_chore_ack_nor_button_bs_start_waits_before_the_strip
                       pins both paths. The wake button's release bounce is
                       BUTTON_LATCH_REFRACTORY_US's (button_latch.h). */
                    wake_flow_show_status_leds();

                    /* NTP-gated paint: wait only for the sync (seconds) so the
                       panel renders once, with the corrected clock and shifted
                       expiry. The MQTT phase is released AFTER the paint (the
                       snapshot post in the finish tail) and joined before
                       sleep. Fail-open: on sync failure the timer keeps
                       running on the uncorrected clock — remaining time is
                       still a consistent duration; only the shown clock may
                       be off. If the sync settles late (during the MQTT
                       tail), the finish applies the step instead.

                       A caller that declines the window (allow_net_window
                       false: the tick wake's latched press after its own
                       sync, and the break tail, whose window was joined
                       before the press) still owes HA this start. The
                       publish is marked and served by the caller's tail
                       AFTER the paint — it cannot be opened here, because
                       the paint it must follow has not happened. */
                    if (allow_net_window) {
                        (void)wake_flow_open_event_window();
                    } else {
                        wake_flow_owe_publish();
                    }
                    *now = hal_time_now();
                    return true;
                case BTN_B_PAUSED:
                    /* PAINTED FIRST, PUBLISHED AFTER: the pause must never
                       wait on a window, so this arm only marks the debt.
                       The caller's render runs, and its tail serves it. */
                    wake_flow_owe_publish();
                    return true;
                case BTN_B_RELOADED:
                    /* Bare, like the pause arm: the slot really did move
                       (EXPIRED -> IDLE at full duration), so the caller
                       owes it an LED and a repaint. This is where the old
                       direct-reset arm's job went — narrowed on the way,
                       from "any non-RUNNING reloadable slot" to EXPIRED
                       only, which is the state where B has no start,
                       pause or resume to do.

                       It owes a publish too: the reload moves
                       remaining_N from 0 to the full duration, which is
                       a chart point like a pause's. Marked, not opened,
                       for the same reason as the pause arm. */
                    wake_flow_owe_publish();
                    return true;
                default:
                    /* BTN_B_NONE: renders only (wake path). Two classes
                       reach here from production callers — an EXPIRED
                       slot the map cannot reload (Screen, which carries
                       no def, or an extra with `reloadable` off), and a
                       start the break gate refused because the selected
                       activity is not break-eligible. A PAINTED
                       TIMER_BREAK never gets this far; the guard above
                       logs that one and returns. Hence plain
                       "unavailable" rather than the old arm's "reset
                       unavailable": a refused start is not a refused
                       reset, and the state code carries the difference.

                       Logged because the direct-reset arm this leg
                       replaced logged its refusal, and because the
                       refusal is otherwise completely silent: Screen
                       expiring at the end of the day is the common case,
                       and this line is its only trace on the monitor. The
                       refusal itself is pinned on the host by
                       test_button_actions:test_expired_screen_never_reloads
                       and test_wake_flow:
                       test_button_b_on_a_non_reloadable_expired_slot_is_refused_by_the_map. */
                    ESP_LOGI(TAG, "button B unavailable (state %d)", (int)before);
                    return false;
            }
        case BTN_C:
            /* CHORE MODE REBINDS C TO ✓2 — the middle checkbox, and the
               one whose wake source had to be widened for it
               (buttons_policy.c). Same shape and same reasoning as B's
               branch above, with one thing extra riding on the `return`:
               a swap happening invisibly behind the checklist would move
               the selected timer with nothing on the panel to say so, and
               `selection_changed` is already false here, so the render
               would not even be promoted to a full refresh. */
            if (timer_mode() == APP_MODE_CHORES) {
                return wake_flow_apply_chore_ack(BUTTON_CHORE_IDX_C, *now);
            }
            /* Swap timer type; refused only while RUNNING (pause first).
               A Screen Break deliberately does NOT refuse — going and
               running Piano is what the break time is for.

               Report the swap instead of rewriting `before`: landing on
               an already-EXPIRED timer must not re-fire its alert, but
               `before` is also the render policy's only account of the
               timer state the glass was painted from, and both directions
               of a swap during a break cross the full-screen inversion.
               Overwriting it made those renders partial, which ghosts the
               panel. */
            if (timer_select_next()) {
                const int selected = timer_active_slot(); /* after the swap */
                (void)selected;
                ESP_LOGI(TAG, "button C: selected slot %d", selected);
                *selection_changed = true;
                return true;
            }
            ESP_LOGI(TAG, "button C swap unavailable (state %d)", (int)before);
            return false;
        default:
            return false;
    }
}

/* A LOCK SCREEN IS STILL ON THE GLASS: a handler's lock gate let go of a
   lock this wake (lock_gate_check_bedtime() returned true), and the panel
   is still holding Config Error or Bed Time until the wake's first paint
   replaces it. Set by BOTH handlers on a release, and it answers two
   questions until that paint lands.

   WHO OWNS A PRESS. Every press made while the lock screen is showing
   belongs to the lock, including the ones made AFTER the release — the
   gate let go inside its own window, but the person holding the device
   still sees Config Error. The B poll drops B while this is set
   (wake_flow_presses_are_the_locks), and the tick handler drains the
   latch once its render has landed, which is what stops a D pressed
   during the post-release sync or grid wait from ticking ✓3.

   WHETHER THE PAINT MUST BE FULL: a partial cannot clear a lock screen.
   The gate's own answer is lock_gate_promote_render(), and the tick
   handler asks it; the button path's render never did, so
   render_action_result_as() reads this instead. Before M3-T4 the button
   path got its full refresh only by coincidence — D forced one — and a D
   press in chore mode, whose ack suppresses exactly that, painted the
   checklist over Config Error as a partial.

   CLEARED BY THE PAINT THAT REPLACES THE LOCK SCREEN, and only by it:
   render_action_result_as() on the button path (read and cleared — a
   one-shot, so later renders in the wake, which paint over the normal
   screen, go back to the render policy), and the tick handler right after
   its render switch. A plain static, because the next wake is a fresh
   boot. */
static bool s_lock_screen_on_glass;

/* THE ALARM SCREEN (ringing or snoozed) IS ON THE GLASS, or was when the panel
   last changed: the next paint of the timer layout owes a FULL refresh, because
   a partial cannot clear a full-screen layout. RTC, unlike the flag above,
   because a snoozed screen outlives its wake: the minute tick that follows a
   snooze repaints over it. Set where display_alarm() paints, taken (read and
   cleared) by the paint that replaces it: wake_flow_alarm_glass_take(). */
static RTC_DATA_ATTR bool s_alarm_on_glass;

static bool wake_flow_alarm_glass_take(void) {
    const bool on_glass = s_alarm_on_glass;
    s_alarm_on_glass = false;
    return on_glass;
}

/* This wake rang the alarm (ring or snooze already ended in a dismissal or a
   miss): the wake's break start is suppressed and a timer that expires in the
   same wake folds into the ring. A plain static: one wake is one boot. */
static bool s_alarm_rang;

/* A press made now belongs to a lock rather than to the timers or the
   checklist: a lock is up (its own window, with the flag set) or a
   released lock's screen has not yet left the glass. */
static bool wake_flow_presses_are_the_locks(void) {
    return s_lock_screen_on_glass || lock_gate_sleep_mode() != WAKE_SLEEP_NORMAL;
}

/* THE ONE ENTRY INTO BUTTON C'S COUNTED CLICKS, for every path that opens the
   gesture: the EXT1 wake press (wake_flow_handle_button_wake) and a C latched
   while a tick wake was awake, taken by that wake's latch drain
   (wake_flow_handle_timer_tick). Callers have already established Timers mode;
   the gesture itself decides the rest (active timer not RUNNING, an extra
   timer to go to) and answers REFUSED when it does not open.

   `now` is re-read HERE, after the gesture, and is what the caller must paint
   with: the gesture waited 1 to 9 s, and a paint that carried the clock from
   before it would show the minute the press arrived in.

   `glass_current` is the tick wake: its minute render ran after the rollover
   and the break-end drain, so the glass already shows both and a lap home owes
   it nothing. On the button wake no render has happened yet, so a break that
   ended or a day that rolled is still owed a paint, which the swap's paint
   would have carried. `*paint` false is the only way a gesture owes the panel
   nothing. */
static swap_gesture_t wake_flow_counted_swap(time_t *now, bool glass_current, bool *paint) {
    const swap_gesture_t gesture = wake_flow_swap_count_gesture();
    *now = hal_time_now();
    *paint =
        wake_policy_swap_paint_owed(gesture == SWAP_GESTURE_HOME, !glass_current && wake_flow_break_ended_this_wake(),
                                    !glass_current && s_day_rolled);
    return gesture;
}

bool wake_flow_poll_pause_button(void) {
    /* Masked take: only the B bit is consumed — a latched C press stays in
       the latch for the tick-wake drain (a poll during the grid wait must
       not eat it).

       The take is unconditional and runs AHEAD of the state guard. That
       ordering is observable in exactly one direction: a B press made
       while the timer is not RUNNING is consumed here and thrown away,
       so nothing later in the wake can act on it.

       It is NOT what prevents a double pause. timer_pause() moves
       RUNNING -> PAUSED, so a second poll is turned away by its own
       state guard whichever order these two lines are in — guard-first
       pauses exactly once too. The only thing the shipped order buys is
       the discarded press above, and that is a known latent defect, not
       a feature: wake_flow_wait_for_render_grid() can poll for up to
       25 s, during which a B press while PAUSED/IDLE/EXPIRED does
       nothing at all. Left exactly as it shipped and pinned by
       test_row6_b_press_while_not_running_is_eaten_KNOWN_BUG (BUG-2 in
       docs/planning/refactor.bugdiscoveries.md); fixing it is a behaviour
       change and belongs in its own commit, which must flip that test
       deliberately. */
    bool b_pressed = buttons_take_pressed_mask(1u << BTN_B) != 0;
    if (timer_get_state() != TIMER_RUNNING || !b_pressed)
        return false;
    time_t now = hal_time_now();
    timer_pause(now);
    ESP_LOGI(TAG, "button B while awake: paused");
    /* Marked, not opened: this poll runs inside waits that paint right
       after it (the grid wait's render, the final-minute watch's refresh),
       and the window comes after that paint. The caller's consumer serves
       it. */
    wake_flow_owe_publish();
    return true;
}

bool wake_flow_poll_button_b_action(void) {
    /* UNDER A LOCK THE PRESS IS THE LOCK'S, and is taken and thrown away.
       Every lock runs a network window with its flag already set (the
       charge and bed-time engages, the bed-time and config re-wakes, and
       the rollover window of a wake that starts locked), and that window's
       join polls here. Acting on B there would RESUME the timer the lock
       has just paused, behind a lock screen, and the device would then
       sleep locked with a timer burning. Taken rather than left, unlike
       the chore-mode refusal below, and AHEAD of it so the answer is the
       same in either mode: nothing later in a locked wake may act on it,
       and a release drains the latch anyway (wake_flow_handle_button_wake,
       wake_flow_handle_timer_tick).
       AND AFTER A RELEASE, until the lock screen leaves the glass: the
       tick handler's regular sync can run between the gate letting go and
       the repaint, with Config Error or Bed Time still showing, and its
       join polls here too (s_lock_screen_on_glass). Three RTC reads per
       poll on an ordinary wake.
       The grid wait's pause poll needs no such guard: it takes B whatever
       happens and acts only on a RUNNING timer, and no lock lets go of
       one — each pauses the timer when it engages (lock_gate.c), and
       a B press is the only way to run one again. */
    if (wake_flow_presses_are_the_locks()) {
        (void)buttons_take_pressed_mask(1u << BTN_B);
        return false;
    }
    /* AHEAD OF THE TAKE, so the press is left in the latch rather than
       eaten. In chore mode B is ✓1 and not a start, and this poll cannot
       paint one — it runs inside the MQTT join, after the render — so
       acking here would tick a box nobody sees. Leaving the edge latched
       is the honest answer: a later consumer in the same wake can act on
       it, and if none does it evaporates at sleep exactly as every other
       press the join swallows does.
       What this must NOT do is apply B's TIMER action: that would start
       the screen timer from the chore screen, which is the one outcome
       design 4.2 rules out by only letting the device into chore mode
       when nothing is running. */
    if (timer_mode() == APP_MODE_CHORES)
        return false;
    if (buttons_take_pressed_mask(1u << BTN_B) == 0)
        return false;
    timer_state_t st = timer_get_state();
    /* The log line below is st's only reader, and it compiles away on the
       host — where this module, unlike main.c, IS built. Explicitly
       consumed rather than deleted: on device it is the pre-apply half of
       "state %d -> %d", which is how a mis-mapped press is diagnosed. */
    (void)st;
    if (button_b_apply(hal_time_now()) == BTN_B_NONE)
        return false;
    const timer_state_t after = timer_get_state(); /* post-apply half of the pair */
    (void)after;
    ESP_LOGI(TAG, "button B during join: state %d -> %d", (int)st, (int)after);
    wake_flow_show_status_leds();
    /* This window's snapshot is already posted (or about to be) and says
       the state from before the press, so the press owes its own publish.
       Served after the join, by whichever consumer the calling wake has. */
    wake_flow_owe_publish();
    return true;
}

/* ---- the latch drains' shared pick + routing ----------------------------

   TWO CALLERS, and they were copies of each other until D acquired a
   chore binding: wake_flow_poll_break_buttons (the break tail) and
   wake_flow_handle_timer_tick's drain. Both take the WHOLE latch — they
   are the last consumers before sleep on their paths, so anything left
   behind is discarded anyway — and both then ask button_latch_pick for
   the one press to act on.

   A IS IN THE CANDIDATES, and the break tail is where that matters most:
   2.6 wants the chore checklist reachable throughout a screen break, and
   a press made during one has no other consumer. Admitting A cannot
   swallow a real press — button_latch_pick runs B > C > D > A, so a B or
   C press latched alongside it still wins. That priority table is what
   made admitting A safe.

   D IS IN THE CANDIDATES ONLY IN CHORE MODE, which is M2-T4b and the
   thing this pair of helpers exists for. T4a bound D to ✓3 in the EXT1
   decode alone, so ✓1 and ✓2 were honoured from both drains and ✓3 was
   silently dropped — including through the ~250 ms break-tail poll, which
   is precisely the window §2.6 wants the checklist live in. The kid ticks
   two boxes during the break and the third does nothing.

   The mode test is what keeps D's EXCLUSION honest rather than deleting
   it. The stated reason D was kept out is that its timer action opens a
   network window, and a D that merely rode in on somebody else's wake
   must not buy one; in chore mode D is ✓3 and has no network leg at all,
   so that reason simply does not apply there. Outside chore mode D is
   still taken and thrown away, exactly as before
   (test_c4b_a_latched_d_press_outside_chore_mode_is_still_dropped).

   NEITHER MASK BECAME LOAD BEARING. The two facts the old mask comments
   rested on are both still true: the dispatch has no BTN_D arm (pinned by
   test_button_d_and_button_none_are_inert_in_the_dispatch), and a D that
   reached these helpers with the mode byte NOT saying CHORES would route
   to button_chore_ack_apply(), whose own first line refuses on that same
   mode byte (button_actions.c). Inert, and it costs what the arm it
   replaces costs: the dispatch's default arm for D is a bare `return
   false`, and the refusal above it returns on one RTC byte, ahead of the
   names-blob read. Neither reaches flash. What the mask now decides is
   whether ✓3 works, not whether something unsafe happens.

   One RTC byte, read once per drain. Deliberately NOT button_chore_ack_-
   allowed(), which would add a names-blob read to every latch drain on
   every wake to answer a question the apply re-asks anyway. */
static int wake_flow_pick_latched_press(void) {
    uint8_t allowed = (uint8_t)((1u << BTN_A) | (1u << BTN_B) | (1u << BTN_C));
    if (timer_mode() == APP_MODE_CHORES) {
        allowed |= (uint8_t)(1u << BTN_D);
    }
    return button_latch_pick(buttons_take_pressed(), allowed);
}

/* The dispatch for a LATCHED press: wake_flow_dispatch_button_action for
   every button that has an arm there, and ✓3 for the one that does not.

   Routing D HERE rather than adding an arm to the shared dispatch is the
   whole point — the dispatch is also the EXT1 decode's path, where D is
   still the sync button, so an arm there would have to re-derive which
   caller it was serving. The EXT1 decode keeps its own ✓3 binding for the
   same reason it always had one.

   `selection_changed` is cleared on the D leg for the same reason every
   other arm clears it: the caller reads it unconditionally, and an ack
   moves no selection. */
static bool wake_flow_dispatch_latched_press(button_id_t btn, time_t *now, timer_state_t before, bool allow_net_window,
                                             bool *selection_changed) {
    if (btn == BTN_D) {
        *selection_changed = false;
        return wake_flow_apply_chore_ack(BUTTON_CHORE_IDX_D, *now);
    }
    return wake_flow_dispatch_button_action(btn, now, before, allow_net_window, selection_changed);
}

bool wake_flow_poll_break_buttons(void) {
    int pick = wake_flow_pick_latched_press();
    if (pick < 0)
        return false;
    time_t now = hal_time_now();
    timer_state_t before = timer_get_state();
    bool swapped = false;
    if (!wake_flow_dispatch_latched_press((button_id_t)pick, &now, before, false, &swapped))
        return false;
    wake_flow_show_status_leds();
    render_action_result((button_id_t)pick, before, now, swapped);
    /* The render half only (the window was joined before this poll runs),
       so nothing downstream serves what the press owes: a start, a pause
       or a chore release made in the break tail. Painted above, published
       here. */
    wake_flow_publish_owed_window();
    return true;
}

/* ---- the eye-rest break gate -------------------------------------------- */

/* The break screen's paint, and the ORDER is the point: the LED is lit
   BETWEEN the state assembly and the flush, which is what holds the panel
   blue for the whole multi-second e-paper refresh instead of only after
   it. Lit after the refresh it would be a blink nobody sees; that is
   behaviour, not formatting, so it is pinned by a test here.

   Lived in main.c until the residency audit moved it: the battery ADC
   read underneath admits a device CALL in the composition root, but not
   an ordering, and an ordering is a decision. make_display_state() —
   which followed it out of main.c when the audit's own review found that
   the ADC admitted nothing either — is how this reaches the read, exactly
   as the five other renders in this file do.

   Deliberately not paint_current_state_full() with an argument. That one
   re-reads the wall clock, where a starting break must paint against the
   instant it started — the gate's callers do not agree on which instant
   they mean, and two of them are ~15 s stale by the time they ask. */
static void paint_break_started(time_t now) {
    display_state_t st = make_display_state(timer_tick(now), now);
    wake_flow_show_status_leds(); /* blue during the refresh */
    display_full_refresh(&st);    /* inverted SCREEN BREAK layout */
}

/* Returns true when a break was started, painted and alarmed. Persists BREAK
   before the alarm, same rationale as the EXPIRED at-transition save.

   WHAT THE CALLER DOES NEXT IS ITS OWN: the per-wake and post-action gates
   go straight to sleep through the break, but the final-minute watch
   returns to its caller and the expiry sites (wake_flow_expire_or_break)
   carry on with the wake. All that holds on every path is that the break
   screen is on the glass and its alarm has finished. The bed-time branch
   never returns.

   A break started over a RUNNING slot already past its expiry wall expires
   that slot at the wall (timer_start_break reports it): the expiry is then
   swallowed here, no TIME'S UP is owed now or at the break's end, and HA is
   owed the event, marked here for whichever consumer the caller has. */
bool wake_flow_maybe_start_break(time_t now) {
    /* The alarm rang this wake: a break is not started over it (the balance stays
       owed and the next wake starts it). */
    if (s_alarm_rang)
        return false;
    uint16_t interval_min = NVS_DEFAULT_BREAK_INTERVAL_MIN, duration_min = NVS_DEFAULT_BREAK_DURATION_MIN;
    nvs_config_get_break_interval_min(&interval_min);
    nvs_config_get_break_duration_min(&duration_min);
    if (interval_min == 0) /* eye-rest breaks disabled */
        return false;
    if (!timer_break_due(now, (int32_t)interval_min * 60))
        return false;
    /* A break that would still be running at bedtime is pointless - the
       device would lock mid-break. Skip it and go straight to Bed Time,
       audibly (this is the one alerting path that starts before the
       threshold itself is reached).

       Not on a clock that was never set (BUG-11): this is the only path
       besides lock_gate_check_bedtime() that raises the bed-time flag, and
       that gate holds the flag on an unset clock, so an engage here would
       stand until NTP worked. The break just starts instead. */
    if (time_util_clock_plausible(now) && !lock_gate_bedtime_held() &&
        bedtime_break_would_cross(time_util_minutes_of_day(now), (int)duration_min, config_cache_bedtime_minutes())) {
        ESP_LOGW(TAG, "Screen break due but would cross bed time");
        lock_gate_bedtime_engage(now, true); /* no return */
    }
    /* Before timer_start_break() rebases the balance, and outside the log
       argument list (HAZ-1). */
    const int32_t accum = timer_run_accum(now);
    (void)accum;
    ESP_LOGI(TAG, "Screen break due (accum %ld s)", (long)accum);
    const bool swallowed_expiry = timer_start_break(now, (int32_t)duration_min * 60);
    /* C16's revert, break-START half, and it is the same argument
       wake_flow_break_end() makes a few hundred lines up, applied to the
       other edge of the same event: the kid did not press anything, the
       repaint that follows is a full refresh with an alarm behind it, and
       the whole point of that repaint is to show the new situation.

       WITHOUT IT THE BREAK NEVER ANNOUNCES ITSELF. display_screen_for()
       puts CHORES above BREAK unconditionally, and paint_break_started()
       renders through that same choice — so a break that starts while the
       stored mode is CHORES paints the checklist: no SCREEN BREAK title,
       no countdown, no bar. The alarm sounds and the panel never says
       why. Widened by M2-T4a, because the ack arm re-asserts
       APP_MODE_CHORES after the break-end drain, so the checklist now
       survives a break end as well as a mode toggle — this site is after
       every one of those re-asserts, because the dispatch that performs
       them has returned by the time finish_or_break_painting() gets here.

       Fixing it HERE and not by reordering display_screen_for(): design
       4.2 wants chore mode reachable throughout a break ("BREAK is not
       RUNNING ... exactly where 2.6 wants it"), and a BREAK that outranked
       CHORES would make Button A do nothing visible for the whole break.
       Nothing is lost by reverting — 2.6's break screen carries its own
       "A → Chores" prompt and the outstanding count, so the way back in
       is one press and is the press 2.6 asks for.

       Unconditional, on wake_flow_break_end()'s reasoning verbatim: this
       is a site a break start gates, so the write cannot reach a paint
       path the whole fleet runs. */
    timer_set_mode(APP_MODE_TIMERS);
    /* A new break is a new art episode, whatever became of the last one: a
       day rollover wipes a break without an end edge. */
    display_lock_art_end(SPRITE_LOCK_BREAK);
    timer_persist_save();
    paint_break_started(now); /* blue LED through the inverted SCREEN BREAK refresh */
    alert_run(ALERT_BREAK);   /* pulse end darkens the pixels */
    if (swallowed_expiry)
        wake_flow_owe_publish(); /* the slot expired under the break: HA is owed it, after the alarm */
    return true;                 /* the caller decides what follows (see above) */
}

/* ---- the expiry alert --------------------------------------------------- */

void wake_flow_fire_expiry_alert(void) {
    /* Persist EXPIRED before the ~15 s alert + redraw, not at the eventual
       enter_deep_sleep: an EN reset or power cut mid-alert would otherwise
       restore the stale RUNNING snapshot and replay the final minute. */
    timer_persist_save();
    /* An expiry in the wake the alarm clock rang folds into that ring: no second
       sound and no takeover screen; the repaint below still shows the timer
       expired and the publish is still owed. */
    if (!s_alarm_rang) {
        display_timesup();
        alert_run(ALERT_EXPIRY);
    }
    /* THE ALARM OWNED EVERY PIXEL AND CLEARED ALL FOUR ON ITS WAY OUT
       (neopixel.h: the pulse end darkens the strip and drops the power
       gate), so whatever the checklist had painted is gone — and unlike
       the break alarm, this one RETURNS and the wake carries on. Left
       alone, the checklist would sit on the glass with a dead strip under
       it until sleep.

       Reachable in chore mode by the post-join re-render: a config edit
       arriving in the window can move the active slot to EXPIRED under
       the press, and wake_policy_render answers EXPIRY_ALERT for any
       transition INTO expired, not only from RUNNING.

       Deliberately not wake_flow_show_status_leds(): that would add a
       timer-pixel paint after every expiry alert in every other mode,
       which is a behaviour change to a path this task has no business
       touching. Guarded, so it is a no-op on every wake that never
       claimed the strip. */
    if (s_chore_strip_lit) {
        wake_flow_paint_chore_strip();
    }
    /* Back to the main layout. The tail is character for character the
       break-end repaint's paint half — re-read the clock, tick, full
       refresh — so it reaches the panel through that same seam instead of
       carrying a second copy of it. */
    paint_current_state_full();
    /* The TIME'S UP screen is replaced: each expiry alert is its own art
       episode, so the next one draws afresh. */
    display_lock_art_end(SPRITE_LOCK_TIMESUP);
    /* The last publish HA saw says RUNNING with N seconds left; the chart
       is owed the expiry. Marked here, after the alarm and the repaint
       (the amp is off and the panel is done), and served by whichever
       consumer the calling path has: the tail's window, the tick
       handler's post-render publish, or the final-minute watch's own. */
    wake_flow_owe_publish();
}

/* THE EXPIRY SITES' ENTRY: one alarm when the timer runs out and a screen
   break falls due at that same instant, and it is the break's.

   Owner decision 2026-10-19 (docs/planning/20261019.break-swallows-expiry.
   plan.md). With the allocation equal to the break interval, run_accum
   reaches the interval in the very second the expiry wall is reached, so
   the final-minute loop (which only asks while the expiry is still ahead)
   exits first and the expiry alarm played; timer_break_due() does not
   require RUNNING, so the break stayed owed and the NEXT wake played its
   alarm a minute later. Two alarms for one moment.

   The decision is simply whether wake_flow_maybe_start_break() accepts the
   instant: it declines when breaks are disabled and when the balance is
   short of the interval, which are exactly the cases that keep today's
   behaviour (the near misses: a break due EARLIER in the final minute was
   already started by the watch's loop, one due only AFTER the expiry is not
   pulled forward). It is the single place the choice is made, called by the
   four sites that find a RUNNING -> EXPIRED transition; the tests drive each.

   WHAT A SWALLOW LEAVES BEHIND, and why none of it needs more code:
     - Slot 0 is EXPIRED underneath and the break returns it there
       (timer.c I7), so no TIME'S UP is owed afterwards; wake_policy_render
       does not read that return (BREAK -> EXPIRED) as a transition.
     - BREAK is on flash before the alarm (wake_flow_maybe_start_break
       persists it), and a snapshot of it restores BREAK over EXPIRED, so a
       reset mid-alarm replays neither the final minute nor the alarm.
     - The bed-time branch inside maybe_start_break (a break that would
       cross bed time engages the lock and never returns) swallows the
       expiry as well. Accepted: the device goes to bed audibly either way.
     - The timer did expire, so HA is owed the event exactly as the alert
       owes it, and by the same marker: served by the caller's own consumer
       after the break's paint and alarm (the amp is off by then).

   The caller carries on afterwards exactly as it does after the expiry
   alert; a break just started is a BREAK state the tails already handle.

   NOT THE net_apply HOOK. main.c points on_active_expired_alert straight at
   wake_flow_fire_expiry_alert (and main.c takes no line), and that hook also
   runs inside the lock gates' windows, where a break must never start. A
   config edit that expires the active timer mid-window is a different
   moment from the tie this serves, and keeps the plain alert. */
static void wake_flow_expire_or_break(void) {
    if (wake_flow_maybe_start_break(hal_time_now())) {
        wake_flow_owe_publish();
        return;
    }
    wake_flow_fire_expiry_alert();
}

/* ---- day rollover ------------------------------------------------------- */

/* Yesterday's usage numbers for HA, captured BEFORE the rollover resets
   the slots; published by the rollover's own network window.

   The chore acks too, and the ordering matters as much for them: the
   window below can apply a config document whose chore-list edit
   reconciles the acks (config_apply.c), a same-day restore rewrites them,
   and timer_reset()'s memset zeroes them. Only here, first, are they
   still the finished day's. Counted exactly as the live chores_done is
   (app_state_stats): acks among the CONFIGURED chores only, so a stale
   bit above the count is not a chore done. */
static void queue_rollover_summary(void) {
    /* Cold boot / restored-from-nothing ("") has no day to report, and a
       day an unset clock opened ("1970-01-01", BUG-14) is not a day
       either: its usage was never saved and the rollover about to run
       discards it for today's snapshot. HA gets no summary for it. */
    if (!time_util_day_plausible(timer_current_date())) {
        return;
    }
    int32_t used = timer_screen_used_sec(hal_time_now());
    uint16_t comp[TIMER_EXTRA_SLOTS];
    for (int i = 0; i < TIMER_EXTRA_SLOTS; i++) {
        comp[i] = timer_slot_completions(1 + i);
    }
    char names[CHORE_MAX][CHORE_NAME_BUF];
    uint8_t n = 0;
    const esp_err_t names_ret = chore_store_load_names(names, &n);
    if (!chore_store_names_known(names_ret)) {
        /* The read failed and the list is unknown (n = 0 is not the
           truth): leave the chore fields out, so HA records the day as
           unknown rather than a permanent "0 chores done". A list that
           is known to be empty still reports 0 of 0 below. */
        mqtt_ha_queue_summary(timer_current_date(), used, comp, 0, STATS_JSON_CHORES_UNKNOWN);
        return;
    }
    const uint8_t acked = timer_chore_acked();
    uint8_t done = 0;
    for (uint8_t i = 0; i < CHORE_MAX; i++) {
        if (chores_is_acked(acked, i, n)) {
            done++;
        }
    }
    mqtt_ha_queue_summary(timer_current_date(), used, comp, done, (n > CHORE_MAX) ? CHORE_MAX : n);
}

void wake_flow_handle_day_rollover(time_t *now) {
    if (!timer_is_new_day(*now))
        return;
    /* NOT A ROLLOVER BEHIND THE NO-CLOCK LOCK (BUG-14). The day RAM holds
       is the stand-in an unset clock dated, and its "midnight" (24 h
       locked, or a clock set between wakes) closes out nothing: no
       summary, no bonus clear, no update check (the gate needs a set
       clock). The lock's gate, next in this wake, owns the day: it runs
       the retry window with the day settled BEFORE the MQTT phase, and
       queues the bonus clear only when that day starts fresh. Rolled
       here instead, the window would run on the stand-in (holding every
       day-scoped command) and the reset after it would leave the old
       day's retained bonus target to land on the new one. */
    if (lock_gate_clock_locked() && !time_util_day_plausible(timer_current_date())) {
        ESP_LOGW(TAG, "Day rollover skipped: the no-clock lock settles the day");
        return;
    }
    /* last_date + wall time in the log: if a rollover ever fires when the
       date has NOT actually changed, this pinpoints why (bad stored date
       vs. stepped clock). */
    const char *last_date = timer_current_date();
    (void)last_date;
    ESP_LOGW(TAG, "Day rollover (last_date='%s', now=%lld)", last_date, (long long)*now);
    queue_rollover_summary();    /* yesterday's stats, before any reset */
    mqtt_ha_queue_bonus_clear(); /* clear the retained HA bonus target this window */
    /* The update check rides the window opened on the next line, so the
       arm has to precede it: ota_flow_check runs on the network task and
       reads what is sampled here. The rollover is THE checking trigger —
       the device is already awake, already opening a radio session, and
       nobody is waiting on the panel.

       Battery and charge-lock are sampled on this (the main) task
       because the network task must not touch the ADC or the lock gate.
       They gate the check only; the download re-samples its own. */
    wake_flow_note_alarm_for_ota(); /* a snoozed or near alarm keeps OTA off: a reboot loses it */
    ota_flow_arm(OTA_TRIGGER_ROLLOVER, ota_batt_pct(), lock_gate_charge_locked());
    /* Read before the window can step the clock: a window that runs on an
       unset clock posts a no_clock snapshot, which refuses the clear
       queued above and consumes it (ha_day_publish_clear). */
    const bool clock_was_unset = !time_util_clock_plausible(*now);
    /* Fail-open: reset to IDLE with today's allocation even if sync fails */
    net_apply_try_window();
    *now = hal_time_now();
    /* A ROLLOVER THE SYNCED CLOCK TAKES BACK. The RTC runs fast through
       deep sleep, so a wake planned for midnight can land at ~23:59:30
       real time with the clock already past midnight. The window's NTP
       then steps it back onto the day RAM still holds. Resetting here
       would wipe the last minute's counts and record the same date again,
       and the real midnight would send a second summary for that date
       with every count at zero. HA's per-day sensors (state_class total,
       last_reset unchanged) record that as a drop of -N. Keep the day
       instead. The real midnight rolls it over and sends the date's final
       counts, which never go below the ones already sent. The summary,
       bonus clear and update check above already ran in the window, and
       that does no harm. A window that never synced leaves the clock
       alone, so this cannot fire on it. */
    if (!timer_is_new_day(*now)) {
        const char *kept_date = timer_current_date();
        (void)kept_date;
        ESP_LOGW(TAG, "Day rollover withdrawn: the synced clock is still on '%s'", kept_date);
        return;
    }
    /* Power cycling must not refund the allocation: with the clock now
       corrected, a same-day NVS snapshot beats a reset. Only a genuine
       date change resets the day. That includes the wake that first
       syncs after a power-on without NTP (BUG-14): the day RAM holds was
       dated by the unset clock, try_restore does not count it as intact,
       and today's snapshot comes back. */
    s_day_rolled = true; /* either way the timers changed under the glass */
    if (timer_persist_try_restore(*now)) {
        return;
    }
    timer_reset();
    timer_record_date(*now);
    /* A power-on whose NTP landed late (after the window's stats post, before
       its join) starts a fresh day here with the clear already refused and
       consumed, and no lock to release and re-queue it (BUG-14, cycle-3
       review MAJOR-1). Queue it again for this fresh day. A power-on is
       always a tick wake and the reset above wiped next_ntp_sync, so the
       tick's sync block opens the window that carries it: no extra window.
       Only when the window set the clock:
         - a rollover that ran on a set clock published its clear, and a
           second one would drop a target the parent sets for the new day
           in the next window (ha_day_bonus_fate);
         - a window that never synced left the stand-in date recorded just
           above, and the lock's gate owns that day. Its release queues the
           clear when the day starts fresh and must NOT find one pending when
           it restores today's snapshot, or the restored day's target would
           be dropped (owner decision Q-A).
       A power-on whose NTP landed BEFORE the stats post published its clear
       too, and cannot be told apart from here; it gets a second retained
       "0" in the tick's window, seconds later. Harmless: the retained target
       is already 0, so only a target set in those seconds would drop. */
    if (clock_was_unset && time_util_clock_plausible(*now)) {
        mqtt_ha_queue_bonus_clear();
    }
}

/* ---- the awake watches -------------------------------------------------- */

/* The planner lands the pre-event wake ~SLEEP_PLAN_EVENT_LEAD_SEC out;
   any wake inside SLEEP_PLAN_WATCH_SEC stays awake so the expiry (TIME'S
   UP) or break end (chime + PAUSED) fires within a tick of wall time. */

/* Absorb the wake residue so the render lands on the state's grid:
   RUNNING/BREAK on the countdown's round minute (the display truly reads
   1:11:00), clock-only states on the wall :00. Bounded — wakes that are
   legitimately off-grid (event watch handoff, slow sync) render where
   they are and self-correct next cycle. Aborts early on a pause press
   (the caller then renders PAUSED, off-grid but honest). */
void wake_flow_wait_for_render_grid(int max_wait_sec) {
    time_t now = hal_time_now();
    timer_state_t st = timer_get_state();
    int32_t event_remaining = 0;
    if (st == TIMER_RUNNING) {
        event_remaining = (int32_t)(timer_expiry_wall() - (int64_t)now);
    } else if (st == TIMER_BREAK) {
        event_remaining = timer_break_remaining(now);
    }
    int32_t to = wake_policy_grid_wait_sec(st, event_remaining, (int)(now % 60), max_wait_sec);
    for (int32_t i = 0; i < to * 10; i++) {
        if (wake_flow_poll_pause_button())
            return;
        hal_delay_ms(100);
    }
}

/* BREAK tail: stay awake through the last seconds so the end (chime +
   repaint, and the snap back to Screen) lands within a tick of wall time.
   Keyed on slot 0, so it covers a break running behind another selected
   timer just as well as the break screen itself. */
/* The tail's press poll is wake_flow_poll_break_buttons: a press it
   accepts has already repainted, so the watch stops there and the sleep
   planner re-schedules the break end — or, if the press started an
   eligible extra, the end is suppressed and there is nothing left to wait
   for, exactly as the top-of-watch guard below decides. */
void wake_flow_watch_break_end(void) {
    if (!timer_break_active())
        return;
    if (timer_any_extra_running()) {
        /* Suppressed end: no chime, no snap — there is nothing to wait
           for. The chip simply disappears at the next tick wake. */
        return;
    }
    int32_t brem = timer_break_remaining(hal_time_now());
    if (brem > SLEEP_PLAN_WATCH_SEC)
        return; /* not our tail; the planner will wake us closer */
    if (brem > 0) {
        ESP_LOGI(TAG, "Break ends in %ld s: staying awake", (long)brem);
        wake_flow_show_status_leds();
        while (timer_break_remaining(hal_time_now()) > 0) {
            if (wake_flow_poll_break_buttons())
                return; /* repainted; the planner owns the end from here */
            hal_delay_ms(250);
        }
    }
    wake_flow_break_end_repaint(); /* chime + snap back, then repaint */
}

/* RUNNING tail: own the final minute — countdown partials, binary LEDs,
   the pause poll, and the expiry alert at zero. */
void wake_flow_watch_final_minute(void) {
    time_t now = hal_time_now();
    int64_t remaining = timer_expiry_wall() - (int64_t)now;
    if (remaining <= 0 || remaining > SLEEP_PLAN_WATCH_SEC)
        return;

    ESP_LOGI(TAG, "Final minute: staying awake (%lld s remaining)", (long long)remaining);
    buttons_take_pressed(); /* only presses made DURING the watch may pause */
    /* Expiry is a wall time, so a clock step here directly sharpens the
       moment the alert fires. Skip when recently synced or when the sync
       itself (~5-9 s) would blow past the expiry. */
    if (timer_needs_ntp_sync(now) && remaining > 15) {
        net_apply_try_window();
        /* The window's reconcile may have reset/expired the timer (config
           edit); the alert (if any) already fired — don't watch a countdown
           that no longer exists, and never double-fire the alert below. */
        if (timer_get_state() != TIMER_RUNNING) {
            wake_flow_publish_owed_window(); /* a press in the join poll moved it */
            return;
        }
    }
    wake_flow_show_status_leds();

    /* Break config read once — the loop below spins at 250 ms. Short
       allocations can put break-due INSIDE this watch (e.g. 3 min screen
       with a 2 min interval: due lands at exactly 60 s remaining); the
       per-wake check in the handlers has already passed by then, so the
       loop must keep checking or the break is silently swallowed by the
       expiry. */
    uint16_t break_interval_min = NVS_DEFAULT_BREAK_INTERVAL_MIN;
    nvs_config_get_break_interval_min(&break_interval_min);

    /* Countdown: partial display steps at the quarter-minute marks (the
       step schedule lives in wake_policy — a late wake skips passed
       marks), and the last 15 s on the pixels as a binary count (status
       class: light green, brightness-scaled, muted by quiet hours). */
    int64_t rem = timer_expiry_wall() - (int64_t)hal_time_now();
    int next_step = wake_policy_first_countdown_step((int32_t)rem);
    int32_t leds_shown = -1;
    while ((rem = timer_expiry_wall() - (int64_t)hal_time_now()) > 0) {
        /* The event watch owns the whole final minute — without this poll
           a pause press here would be lost and the expiry unavoidable. */
        if (wake_flow_poll_pause_button()) {
            neopixel_stop(); /* clear the binary-countdown pixels */
            time_t pnow = hal_time_now();
            display_state_t st = make_display_state(timer_tick(pnow), pnow);
            wake_flow_show_status_leds(); /* amber through the refresh until sleep */
            display_full_refresh(&st);
            wake_flow_publish_owed_window(); /* the pause, after its refresh */
            return;
        }
        if (break_interval_min != 0 && timer_break_due(hal_time_now(), (int32_t)break_interval_min * 60)) {
            neopixel_stop(); /* clear the binary-countdown pixels */
            /* Back-to-back renders are safe: display.c absorbs the
               driver's refresh-rate guard interval instead of letting the
               frame be dropped. */
            if (wake_flow_maybe_start_break(hal_time_now())) {
                return; /* BREAK painted + alarm run; caller sleeps through it */
            }
        }
        if (next_step < WAKE_COUNTDOWN_STEPS && rem <= (int64_t)wake_policy_countdown_step(next_step)) {
            time_t step_now = hal_time_now();
            display_state_t st = make_display_state(wake_policy_countdown_step(next_step), step_now);
            display_update(&st); /* partial; ~2-3 s, well under the 15 s spacing */
            next_step++;
        }
        if (rem <= 15 && (int32_t)rem != leds_shown) {
            neopixel_status_binary4((uint8_t)rem, 20, 60, 20); /* light green */
            leds_shown = (int32_t)rem;
        }
        hal_delay_ms(250);
    }
    timer_tick(hal_time_now()); /* RUNNING -> EXPIRED */
    /* The loop's last write may have left a binary-countdown pixel lit. The
       expiry alert takes the strip over, but a break started below paints
       with it still on: the in-loop break path clears it, so this does too. */
    neopixel_stop();
    /* A break due at this very instant (allocation == interval) takes the
       alarm; the loop above only asks while the expiry is still ahead. */
    wake_flow_expire_or_break();
    wake_flow_publish_owed_window(); /* the expiry, after the alarm and the repaint */
}

/* ---- the post-action tail ----------------------------------------------- */

/* What each of these guarantees is on the declarations in wake_flow.h for
   the two that have one; the three statics below are reached only through
   the wake handlers at the bottom of this file. */

/* Fill a stat snapshot for the HA session: gather the four device reads
   the assembly cannot make for itself and hand them to app_state.c, where
   the assembly rules are host-tested. Deliberately side-effect free — no
   timer_tick, because a stat read must never transition the state
   machine; whether to collect at all is the caller's branch, below.

   Was main.c's, declared in wake_flow.h and called only from here, which
   made main.c implement a seam its own code never used. It claimed
   residency reason 3 on esp_app_get_description() and esp_reset_reason(),
   and neither is a HANDLE — the reason as written admits handles, so the
   claim was dead and the rule says such code moves. It did NOT move to
   app_state.c: that module takes batt_mv and light_mv as INPUTS and never
   reads an ADC, and pushing the reads down there would force its suite to
   grow device stubs, inverting a seam that is deliberate.

   Character for character main.c's body, with one substitution: its
   `time(NULL)` is `hal_time_now()` here, for the same reason as
   paint_current_state_full above — every clock read in this module goes
   through it, and a raw time(NULL) in a host-built TU would read the real
   wall clock straight past the suite's injected one. */
/* The queue as the window was handed it. The join hook matches what the window
   sent against THIS, not against the live queue, which may have moved. */
static alarm_evt_queue_t s_evt_posted;

static void stats_collect(stats_snapshot_t *out) {
    app_state_in_t in = {
        .batt_mv = battery_read_mv(),
        .light_mv = light_read_mv(),
        .charge_locked = lock_gate_charge_locked(),
        .fw_version = esp_app_get_description()->version,
        .reset_reason = wake_flow_reset_reason_str(esp_reset_reason()),
        .next_alarm_wall = s_alarm_wake_wall, /* the marker's value: the wake's one alarm compute */
    };
    app_state_stats(&in, hal_time_now(), out);
    (void)batt_night_history(&out->drain);
    /* The charge nag's one event, queued here (pulled, so the lock gate never
       calls up into this module) so the window being built carries it. */
    uint32_t nag_at = 0;
    if (lock_gate_bedtime_nag_event_take(&nag_at)) /* about the upcoming alarm, not the last handled one */
        alarm_event_push(&s_alarm.evt, ALARM_EVT_CHARGE_NAG, nag_at, s_alarm_wake_wall);
    out->alarm_evt = s_alarm.evt; /* a copy: the window publishes it, the join hook drops what it sent */
    s_evt_posted = out->alarm_evt;
}

/* Collect and hand off the stats snapshot (no-op without a window). */
void wake_flow_post_stats_snapshot(void) {
    if (!net_window_active())
        return;
    stats_snapshot_t snap;
    stats_collect(&snap);
    net_window_post_snapshot(&snap);
}

/* Render half of the post-action tail, with no network work: drain a
   break end, tick, and paint the result under the render policy. Shared
   with the break-tail poll above, which runs after the window has already
   been joined and so must not touch the MQTT phase — which is why the
   render is its own half rather than the top of the function below. */
static display_screen_t render_action_result(button_id_t btn, timer_state_t before, time_t now,
                                             bool selection_changed) {
    return render_action_result_as(btn, before, now, selection_changed, false);
}

/* `break_end_on_glass`: the wake's break end, if it has one, has ALREADY
   been painted by an earlier render of this wake, so it no longer promotes
   this one. Every caller but the chore tail passes false, which is the
   wake-sticky promotion s_break_ended describes; see
   wake_flow_repaint_chore_acks_until_quiet() for the one caller that can
   say otherwise and why it matters there. */
static display_screen_t render_action_result_as(button_id_t btn, timer_state_t before, time_t now,
                                                bool selection_changed, bool break_end_on_glass) {
    /* A break can elapse mid-wake (a slow sync, a long press sequence).
       Order-independent now that the edge is latched — this drains early
       so the chime accompanies THIS paint rather than the one after. */
    wake_flow_break_end();
    int32_t remaining = timer_tick(now);
    display_state_t st = make_display_state(remaining, now);

    /* Button D is the user-facing "refresh everything" button — it always
       gets a real full refresh regardless of the render policy. A mode
       toggle rides the same channel: it swaps one full-screen layout for
       another while every input wake_policy_render can see stays put, so
       the policy would answer PARTIAL and the panel would ghost
       (s_mode_toggled says the rest).

       An ack SUPPRESSES D's half of that, and only D's: in chore mode D
       is ✓3, and design 2.5 makes an ack a partial — three of them at ~3 s
       each is the ~9 s that section rejects. The mode toggle's half is
       not suppressed, and cannot collide with it anyway: one press per
       dispatch, and a press is either the toggle or an ack. */
    /* One read feeds the policy call, the screen-kind test and the log
       below. It has to leave the log argument list anyway (HAZ-1);
       sharing it with the policy call is the version that also guarantees
       the line reports the state the policy actually saw. Safe because
       wake_policy_render() and wake_flow_break_ended_this_wake() are both
       pure reads, so nothing between the two former call sites could have
       moved the state. */
    const timer_state_t after = timer_get_state();
    /* A CHANGE OF SCREEN KIND IS A FULL REFRESH, always. Swapping one
       full-screen layout for another leaves almost nothing of the old
       image in place, and e-ink partials do not erase what they do not
       redraw — so a partial across that boundary ghosts the whole panel.
       Design 2.5 states it for the direction that matters most ("the
       transition OUT of chore mode stays a full refresh"), so this is
       design-mandated rather than defensive.

       It GENERALISES the rule wake_policy_render already encodes for the
       break boundary alone, which is the same rule applied to one
       particular pair of screens. Written as a test on
       display_screen_for() rather than as a list of the transitions that
       can reach it, because such a list is an emergent property of the
       button bindings and of the timer state together, and gets it wrong:
       an earlier version of this comment argued from four of them (B's
       start rebound, C no longer swapping, the join poll guarded, HA
       unable to start a timer) that "no press reaches a chore-mode
       RUNNING", and that conclusion is FALSE — all four are about how a
       timer STARTS, and a timer already running when chore mode is entered
       needs no press at all. The screen the painter would choose is the
       thing this actually depends on, so that is what it asks.

       Both calls take st.app_mode and st.chore_count, the CURRENT ones,
       so the term varies only in the timer state: the mode's own
       transitions are already carried by wake_flow_mode_toggled_this_wake()
       above and by make_display_state()'s emptied-list revert, and
       re-reading the chore count here would cost a second flash read on
       every button wake for an answer st already holds. */
    const bool screen_kind_changed = display_screen_for(before, st.app_mode, st.chore_count) !=
                                     display_screen_for(after, st.app_mode, st.chore_count);
    const bool lock_screen_on_glass = s_lock_screen_on_glass;
    s_lock_screen_on_glass = false; /* one-shot: this is the paint that clears it */
    /* The alarm screen (ringing or snoozed) is a full-screen layout too: the
       press that repaints over it owes a full refresh, whichever button it was. */
    const bool alarm_on_glass = wake_flow_alarm_glass_take();
    bool force_full = ((btn == BTN_D) && !wake_flow_chore_acked_this_wake()) || wake_flow_mode_toggled_this_wake() ||
                      screen_kind_changed || lock_screen_on_glass || alarm_on_glass;
    const bool break_end_promotes = wake_flow_break_ended_this_wake() && !break_end_on_glass;
    wake_render_t bwr = wake_policy_render(before, after, true, break_end_promotes, selection_changed);
    display_screen_t on_glass_kind = display_screen_for(after, st.app_mode, st.chore_count);
    if (bwr == WAKE_RENDER_EXPIRY_ALERT) {
        wake_flow_expire_or_break(); /* alert owns the NeoPixels (red pulse) */
        /* A swallowing break repainted: the glass now shows the break
           screen (and the start put the mode back to Timers), not the
           screen for `after`. Returning the stale kind made the post-join
           repaint see a screen-kind change and promote to a full refresh. */
        if (timer_get_state() != after)
            on_glass_kind = display_screen_for(timer_get_state(), timer_mode(), st.chore_count);
    } else {
        /* Includes EXPIRED: any button returns the display to the main
           layout (empty bar, TIME'S UP state). */
        ESP_LOGI(TAG, "button %d: state %d -> %d, %s refresh", (int)btn, (int)before, (int)after,
                 (force_full || bwr == WAKE_RENDER_FULL) ? "full" : "partial");
        wake_flow_show_status_leds(); /* resulting state, lit until sleep */
        if (wake_flow_card_paint_due(now)) {
            /* a D dismissal: the card IS this paint, one full refresh and not two */
        } else if (force_full || bwr == WAKE_RENDER_FULL) {
            display_full_refresh(&st);
        } else {
            display_update(&st); /* partial cadence: every Nth is promoted */
        }
    }
    return on_glass_kind;
}

/* Post-action tail shared by both wake handlers and the tick-wake latch
   drain: render the resulting state, release the MQTT phase, join the
   window, and re-render when the join changed what the panel shows.

   `paint` false is the one caller that owes the panel NOTHING: Button C's
   counted-clicks gesture that came round to where it started and found no
   other reason for a paint (wake_policy_swap_paint_owed). The first render is
   skipped and everything after it still runs — the snapshot, the join, the
   owed window — and the post-join repaint judges the screen kind from the
   timer state alone, the way the owed-window caller does (it has no frame of
   its own either). */
static void finish_action_and_render_painting(button_id_t btn, timer_state_t before, time_t now, bool selection_changed,
                                              bool paint) {
    const display_screen_t shown =
        paint ? render_action_result(btn, before, now, selection_changed) : (display_screen_t)0;
    /* The toggle latch carries into the RE-render too, and not merely for
       symmetry: the join can empty the chore list, and make_display_state's
       emptied-list guard then reverts the mode and paints the OTHER layout
       — a second screen-kind change in the same wake, which a partial would
       ghost exactly as the first one would
       (test_c3_a_config_edit_that_empties_the_list_after_the_press_still_wins
       is that path).

       And so does the ack's suppression of D, for the symmetric reason:
       the re-render is the same paint of the same layout, so promoting
       THAT one to a full refresh would spend the seconds design 2.5 is
       trying not to spend, just a few lines later. When the join DOES move
       the layout it is not the same paint any more, and the screen-kind
       term at the re-render below promotes it whatever this says. */
    bool force_full = ((btn == BTN_D) && !wake_flow_chore_acked_this_wake()) || wake_flow_mode_toggled_this_wake();

    /* Paint done: release the MQTT phase (display refresh current and
       radio TX bursts must never coincide — brownout), then join, apply
       the buffered network→timer effects, reconcile a redefined timer.
       Re-render only when something changed what the panel shows (a
       Button B action landed during the join, a config edit moved the
       timer, or the expiry passed while draining).

       A PUBLISH THIS WAKE OWES (a pause, an expiry alert, the chore
       release, a start the caller declined a window for) is served here:
       the paint above is done, and any audio it played has returned, so
       the window opened now has nothing to collide with, and the snapshot
       posted next is the one that carries the event. A window already open
       (the start arm's) is the publish and no second one is opened. */
    wake_flow_open_owed_window();
    wake_flow_post_stats_snapshot();
    timer_state_t painted = timer_get_state();
    net_finish_t nf = net_apply_finish();
    wake_flow_repaint_after_join(painted, nf, paint, shown, force_full);
    /* What the window itself or the re-render owes: an expiry alert fired
       by the reconcile or by the post-join re-render, or a B press made in
       the join poll. The first window's snapshot predates both, and no
       later tail follows. */
    wake_flow_publish_owed_window();
}

/* Re-render when the join changed what the panel shows (see the comment in
   finish_action_and_render_painting above, which is where the cases are listed). An
   ALERTED join already repainted the whole display and is never painted
   again. `have_shown` false is the owed-window caller, which has no frame
   of its own to compare against: the screen kind is then judged from the
   timer state before and after the join alone. */
static void wake_flow_repaint_after_join(timer_state_t painted, net_finish_t nf, bool have_shown,
                                         display_screen_t shown, bool force_full) {
    if (nf != NET_FINISH_ALERTED && (nf == NET_FINISH_CHANGED || timer_get_state() != painted)) {
        time_t rnow = hal_time_now();
        /* Drain BEFORE the tick that feeds the render: the window can
           span the break end, and a drain that snaps the selection back
           to Screen must be reflected in the remaining below — otherwise
           the Screen layout renders the previous timer's number. */
        wake_flow_break_end();
        int32_t rrem = timer_tick(rnow);
        /* selection_changed is false: `painted` already reflects the
           post-swap slot, and an expiry that landed DURING the window is
           a real transition that must still alert. */
        wake_render_t rwr =
            wake_policy_render(painted, timer_get_state(), true, wake_flow_break_ended_this_wake(), false);
        if (rwr == WAKE_RENDER_EXPIRY_ALERT) {
            wake_flow_expire_or_break();
        } else if (wake_flow_card_holds_glass(rnow)) {
            /* The card a D dismissal just put up is still within its lifetime:
               the timer screen comes back when it ends (the minute wakes do
               that), not over it now. */
        } else {
            display_state_t rst = make_display_state(rrem, rnow);
            /* THE SCREEN KIND CAN CHANGE ACROSS THE JOIN, and this term is
               what paints that change as a full refresh — render_action_-
               result()'s own rule ("a change of screen kind is a full
               refresh, always"), applied to the one paint of the wake it
               did not cover. Until M2-T15's fix pass it did not exist here,
               and the gap was live: a config edit applied during the network
               window that cancels a timer RUNNING in chore mode moves the
               screen from MAIN to the checklist with no toggle and no break
               end (display_screen_for() suppresses CHORES while RUNNING, so
               the screen genuinely changes), and wake_policy_render calls
               RUNNING -> IDLE a PARTIAL. The main -> checklist frame diff
               was measured at 10829 px, 28.58 % of the panel (recorded in
               include/display.h until M2-T15 deleted the exemption that
               record belonged to), painted as a partial. The same gap took a config
               edit that EMPTIES the list with no toggle this wake: the
               emptied-list revert in make_display_state() above swaps the
               checklist for the timer screen, and force_full carries only a
               toggle.
               THE CLEAN PASS HAD BEEN MITIGATING IT, which is why it was
               never seen: since M2-T15 every partial is ghost-cleaned, so a
               layout swap painted as one drives the unchanged pixels of
               every dirty segment away and back too. That is a mitigation,
               not a fix — it leaves the panel resting on the one pass
               M2-T9 once exempted a transition from, and re-introducing any
               partial exemption, or wanting this transition crisp, would
               have reopened it.
               FIXED RATHER THAN RECORDED, because the price is small and
               falls only where it is owed: a full refresh (~3 s with its
               flash, against ~0.8 s estimated for the cleaned partial) on a
               post-join repaint that really swaps the layout — a rare path
               — and nothing on any repaint that does not.
               Compared against `shown`, the screen the first render actually
               built its frame for, not against display_screen_for(painted,
               ...) with today's mode: the emptied-list case moves the MODE,
               so asking both sides with the current mode would call it no
               change. test_m2_a_join_that_moves_the_screen_kind_repaints_full
               pins the RUNNING case, test_m2_a_join_that_empties_the_list_-
               repaints_full the emptied list (and dies on that state-only
               form of the term). */
            const display_screen_t was =
                have_shown ? shown : display_screen_for(painted, rst.app_mode, rst.chore_count);
            const bool screen_kind_changed =
                was != display_screen_for(timer_get_state(), rst.app_mode, rst.chore_count);
            wake_flow_show_status_leds();
            /* The card the first render put up is a full-screen layout too: a partial cannot clear it. */
            if (force_full || screen_kind_changed || rwr == WAKE_RENDER_FULL || display_card_on_glass()) {
                display_full_refresh(&rst);
            } else {
                display_update(&rst);
            }
        }
    }
}

/* Shared post-action tail: if the action pushed the accrual past the
   break interval (e.g. a resume landing after it), paint the break and
   sleep through it; otherwise render the action's result and drain the
   window. */
static void finish_or_break_painting(button_id_t btn, timer_state_t before, time_t now, bool selection_changed,
                                     bool paint) {
    /* Note the ordering: this runs BEFORE finish_action_and_render_painting, whose
       tick is what would detect an expiry. A RUNNING slot past its wall
       (a press that landed after it) is expired at the wall by the break's
       start, which swallows the expiry alarm exactly as the tick-side sites
       do, and owes HA the event (served by the window opened below). */
    if (wake_flow_maybe_start_break(now)) {
        /* This branch sleeps straight after the join, so it cannot repaint
           what the join changed (a B press in its poll) or serve the debt
           that press raises: that is left to the next sync, whose snapshot
           carries the state. The break screen is on the glass either way. */
        wake_flow_release_deferred_publish(); /* the sleep is the gesture's end */
        wake_flow_open_owed_window();         /* the press's own event, after the break alarm */
        wake_flow_post_stats_snapshot();      /* break screen painted: release MQTT */
        net_apply_finish();                   /* drain + apply deferred before sleeping */
        enter_deep_sleep(lock_gate_sleep_mode());
    }
    finish_action_and_render_painting(btn, before, now, selection_changed, paint);
}

/* ---- the pre-sleep event watch ------------------------------------------ */

/* Both watches live above (what each one guarantees is on its declaration
   in wake_flow.h); this is only the choice between them, plus the drain
   that has to happen whichever one ran. */
static void maybe_wait_for_event(void) {
    if (timer_get_state() == TIMER_RUNNING) {
        /* The final-minute watch may ignore a break ending inside the
           same window, and that is correct: a RUNNING active slot is
           either Screen (which cannot be on its own break at the same
           time) or an extra timer — and a RUNNING extra suppresses the
           chime anyway. The break still ends on its own wall clock at
           the next wake. */
        wake_flow_watch_final_minute();
    } else {
        wake_flow_watch_break_end(); /* a no-op unless a break ends inside the window */
    }

    /* GUARANTEED DRAIN. Everything above can end the break as a side
       effect of a timer_tick — most sharply the expiry alert, which holds
       the CPU for ~15 s and can straddle the break's wall end. The latch
       means those ticks no longer lose the edge; this is the one point
       both wake handlers reach after all timer work and before sleep, so
       draining here is what makes "every tick is safe" true rather than a
       promise each new call site has to keep. */
    wake_flow_break_end_repaint();
}

/* ---- the OTA apply point ------------------------------------------------ */

/* The late pre-sleep point: paint, extend the failsafe, open the second
   window, download, commit, reboot — all of it inside ota_flow_apply,
   which owns that order. Reached from the tail of both wake handlers and
   from nowhere else, and the "nowhere else" is the design.

   WHY THIS IS NOT INSIDE enter_deep_sleep(). That function is the single
   funnel every sleep goes through, which makes it the obvious home and
   the wrong one: it is also awake_failsafe_cb's path (main.c). That
   callback runs in the esp_timer task and exists precisely because
   something is ALREADY wedged and the battery needs protecting — painting
   the panel, opening a WiFi session and pulling ~1.5 MB from there is the
   exact opposite of what it is for. The same funnel is lock_gate.c's exit
   too, where the device is refusing to do work at all. A runtime "am I on
   the main task?" test would be a check, not a guarantee. Calling from
   here instead makes the failsafe STRUCTURALLY incapable of reaching a
   download: the esp_timer task never enters a wake handler.

   Three properties hold at this point, and they are why it is this point
   rather than any other spot in the tail:

     - the network window is JOINED. Both tails reach here only through
       net_apply_try_window() or net_apply_finish(), each of which joins,
       and ota_flow.h requires the pending flag to be read after that
       barrier.
     - NVS is still OPEN. hal_nvs_close() is inside enter_deep_sleep and
       therefore after this; ota_flow_apply charges the retry budget —
       ota_fails and ota_target — BEFORE it attempts anything, and those
       writes are the whole reason the budget engages after a wake that
       was killed mid-download.
     - the wake's panel work is finished. maybe_wait_for_event() has run,
       so nothing is left to repaint over the update screen.

   What it deliberately does NOT cover: the early-out sleeps (a break
   starting mid-wake, the still-held-button continuation). A pending
   update is left for the next check there rather than painting an update
   screen over a break screen the device has just decided to sleep
   through. The cost is bounded — s_pending is a plain static that deep
   sleep discards, so the next rollover simply finds the update again.

   The pending test lives here rather than inside ota_task_run_apply so
   the ordinary wake pays one comparison instead of a 16 KB stack
   allocation, and so the two facts below are sampled only when they are
   going to be used. */
static void maybe_apply_update(void) {
    if (!ota_flow_pending())
        return;
    /* Sampled HERE, not carried over from ota_flow_arm. The first window
       closed minutes and a full-panel repaint ago, and a cell that has
       crossed into the charge lock in between is exactly the one that
       must not be asked for a sustained radio burst followed by a flash
       write. Sampled on THIS task, because the ADC and the lock gate are
       main-task concerns while the download is not. */
    wake_flow_note_alarm_for_ota(); /* the alarm can have moved since the check's window */
    if (!ota_task_run_apply(ota_batt_pct(), lock_gate_charge_locked())) {
        /* The spawn itself failed — a 16 KB stack is the largest single
           allocation this firmware makes, so a fragmented heap really can
           refuse it. ota_flow_apply never ran, which means NOTHING was
           recorded: an update was found, announced to Home Assistant by
           the check, and then the device would say nothing about it on
           this wake or any wake after, forever.

           Reported, not charged. ota_task.c's reasoning for leaving the
           retry budget alone here is right and stays: giving up on a
           perfectly good image because the heap was tight one evening is
           the wrong failure. What was missing was only the observability,
           and that is all this adds. */
        ota_flow_note_spawn_failed();
    }
}

/* ---- the wake handlers --------------------------------------------------- */

/* Held-through-sleep guard: EXT1 ANY_LOW is level-triggered, so a button
   still held when the release-wait in enter_deep_sleep() times out (3 s)
   re-wakes the chip instantly and would re-fire its action. Record what
   was held at sleep entry; an immediate re-wake by one of those buttons
   is a continuation to ignore, not a new press. RTC memory, because the
   whole point is to survive the sleep that separates the write from the
   read. */
static RTC_DATA_ATTR uint8_t s_held_mask_at_sleep;
static RTC_DATA_ATTR int64_t s_sleep_entry_time;

/* (The alarm's state and its one per-wake compute are declared near the top of
   this file, above make_display_state.) */

/* Why enter_deep_sleep() calls this rather than wake_flow doing it itself
   is on the declaration in wake_flow.h: the read must happen while the
   pads are still digital. It reads RTC and the pads only: the alarm wake
   cache is NOT recomputed here (the failsafe reaches this from esp_timer
   context). */
void wake_flow_note_sleep_entry(void) {
    s_held_mask_at_sleep = buttons_scan_held();
    s_sleep_entry_time = (int64_t)hal_time_now();
}

/* The network window applied a config change: drop the wake-scoped config
   caches and recompute the alarm wake, so an alarm changed from HA during the
   window is what this wake sleeps to. NVS is still open here. */
void wake_flow_on_config_applied(void) {
    config_cache_invalidate();
    /* The window just joined: drop the alarm events it published (0 when it
       never reached the broker, so they stay queued for the next one). */
    alarm_event_consume_sent(&s_alarm.evt, s_evt_posted.ev, (unsigned)mqtt_ha_take_alarm_events_sent());
    wake_flow_alarm_refresh_wake((time_t)hal_time_now());
}

static sleep_plan_timer_in_t wake_flow_sleep_readings(time_t now) {
    return (sleep_plan_timer_in_t){
        .state = timer_get_state(),
        .now = now,
        .expiry_wall = timer_expiry_wall(),
        .ntp_recheck_due = timer_needs_ntp_sync(now + SLEEP_PLAN_SYNC_LOOKAHEAD_SEC),
        .break_active = timer_break_active(),
        .break_remaining_sec = timer_break_remaining(now),
        .extra_running = timer_any_extra_running(),
        .alarm_wake_wall = s_alarm_plan_wall,               /* the cache: NVS is closed by now */
        .bedtime_nag = lock_gate_bedtime_nag_chirping(now), /* RTC: the session's end */
    };
}

sleep_outcome_t wake_flow_sleep_outcome(wake_sleep_mode_t mode, time_t now) {
    sleep_plan_timer_in_t readings = wake_flow_sleep_readings(now);
    sleep_plan_in_t plan_in = sleep_plan_from_timer(&readings);
    return sleep_plan_outcome(mode, &plan_in);
}

/* ---- setup mode ---------------------------------------------------------

   WHERE IT SITS. app_main runs the charge gate before any wake handler, and
   it does not return while locked, so a charge-locked device never gets
   here at all. Past that, a no-SSID wake is routed to setup BEFORE the day
   rollover and the lock gates of the handler it arrived in, for two
   reasons that both come from there being nothing to sync with:
     - the rollover's network window cannot succeed with no SSID, so on a
       cold boot it would burn a full association timeout and count a join
       failure before setup ever ran. Setup records no day, and the
       rollover simply happens on the next wake (the stored day is still
       empty, so it fires then, with the new credentials). The only timer
       state a session writes is the NET_WINDOW ending's forced-sync flag
       and cleared join-failure run (wake_flow_run_setup_and_sleep), which
       the rollover's own reset rewrites to the same zeros.
     - the no-clock gate ends the wake. On a fresh device the clock is
       unset, the gate would engage and sleep, and setup would never be
       reached. Bed time does not apply to an unset clock, so there is no
       bed-time lock to outrank.
   BED TIME STILL WINS when the clock is plausible and the window is in
   force: lock_gate_bedtime_in_force() is asked first, and a wake it says
   yes to takes the ordinary path into the gate, which ends it as it always
   did. The config-error lock does not outrank setup: it is cleared from HA,
   which a device with no SSID cannot reach.

   BOOT arrives as a wake of its own, or as an A-D press that finds BOOT
   already down. Policy arms BOOT on unlocked, no-clock-locked and
   buttons-only sleeps, so BOOT alone cannot wake the device behind a
   config-error, charge or bed-time lock. An A-D press can: the config-error
   sleep arms D, and D with BOOT held still enters setup there, which is
   wanted. That lock is cleared from HA, which a device whose WiFi changed
   cannot reach, and D only retries the credentials that broke, so the
   gesture is the way back short of a power cycle. Charge and bed time arm
   no buttons, so neither can arrive this way.
   Bed time can begin by the wall clock during a buttons-only sleep. A
   no-SSID BOOT wake asks about it first, as the A-D leg does, and then
   sleeps the ordinary schedule: that arms a timer wake, whose tick engages
   it. The BOOT path must not run the A-D press path at all. */

static setup_session_ops_t s_setup_ops;
static bool s_setup_ops_installed;

void wake_flow_set_setup_ops(const setup_session_ops_t *ops) {
    s_setup_ops = *ops;
    s_setup_ops_installed = true;
}

/* How often the BOOT pad is sampled while a hold is being timed. The tracker
   has no debounce of its own and this cadence is the only one, the same
   arrangement as every other awake poll in this module (100 ms). */
#define WAKE_FLOW_BOOT_HOLD_POLL_MS 100u
/* The whole hold wait is bounded, so a pad stuck low cannot keep the device
   awake: past the threshold it leaves 10 s to let go. That is a fixed 10 s
   rather than a multiple because the threshold is a Kconfig knob up to 15 s,
   and the bound has to stay under the awake failsafe, whose own floor is
   30 s. The failsafe is the backstop, not the plan: it paints nothing and
   resumes the normal schedule. */
#define WAKE_FLOW_BOOT_HOLD_MAX_WAIT_MS (SETUP_TRIGGER_BOOT_HOLD_MS + 10000u)
_Static_assert(WAKE_FLOW_BOOT_HOLD_MAX_WAIT_MS < CONFIG_MAGTAG_MAX_AWAKE_SEC * 1000u,
               "the BOOT hold wait must end before the awake failsafe does");

/* Time one BOOT hold, true when it ended in a release past the threshold.
   Paints the release hint when the threshold is crossed. A release before
   it, a pad that is already up on the first sample (a tap shorter than the
   wake itself), and the bound all answer false, and none of them paints,
   claims the strip or acks on the LED: a short press does nothing.

   A wait that runs out its bound after painting the hint repaints what the
   device would normally show before it returns, or the hint ("Release to
   enter setup") would sit on the glass through the whole sleep: a standing
   lock's own screen, otherwise the current state. */
static bool wake_flow_wait_for_boot_hold(void) {
    setup_trigger_boot_hold_t hold;
    setup_trigger_boot_hold_reset(&hold);
    bool hint_painted = false;
    const uint32_t start_ms = hal_time_now_ms();
    while ((uint32_t)(hal_time_now_ms() - start_ms) < WAKE_FLOW_BOOT_HOLD_MAX_WAIT_MS) {
        const setup_trigger_boot_hold_event_t ev =
            setup_trigger_boot_hold_sample(&hold, hal_time_now_ms(), buttons_is_boot_pressed());
        if (ev == SETUP_TRIGGER_BOOT_HOLD_EVENT_ENTER_SETUP) {
            return true;
        }
        if (ev == SETUP_TRIGGER_BOOT_HOLD_EVENT_CANCELLED || hold.state == SETUP_TRIGGER_BOOT_HOLD_IDLE) {
            return false; /* IDLE after a sample is "never went down": the tap was over before we looked */
        }
        if (ev == SETUP_TRIGGER_BOOT_HOLD_EVENT_ARMED) {
            setup_screens_render_release_hint();
            hint_painted = true;
        }
        hal_delay_ms(WAKE_FLOW_BOOT_HOLD_POLL_MS);
    }
    if (hint_painted && !lock_gate_repaint_standing_lock()) {
        paint_current_state_full();
    }
    return false;
}

/* Run the session and sleep into whatever it owes. Never esp_restart()s: a
   restart would zero every RTC variable (the timer snapshot included), and
   the sleep funnel already flushes what has to survive. A session that
   cannot run (no ops installed) sleeps the normal schedule, and says so in
   the log: it is a wiring defect, and without the line an unprovisioned
   device would never provision and never say why.

   The status pixel and the chore strip are darkened first. Whatever lit
   them (an earlier ack on this wake) would otherwise stay on through a
   session of up to eleven minutes, keeping the NeoPixel gate powered while
   the SoftAP transmits. */
static void wake_flow_run_setup_and_sleep(bool has_wifi_ssid) {
    wake_sleep_mode_t mode = lock_gate_sleep_mode();
    neopixel_stop();
    if (!s_setup_ops_installed) {
        ESP_LOGE(TAG, "Setup mode wanted but its ops were never installed: sleeping normally");
    } else {
        const setup_session_cfg_t cfg = {.has_wifi_ssid = has_wifi_ssid, .budget_sec = SETUP_SESSION_MAX_SEC_DEFAULT};
        const setup_session_result_t result = setup_session_run(&s_setup_ops, &cfg);
        switch (result.sleep) {
            case SETUP_SESSION_SLEEP_NET_WINDOW:
                /* The first window with the new credentials has to open on
                   the 1 s wake and run NTP and HA at once. A device with a
                   fresh clock would otherwise wait out its sync interval,
                   so the clock is declared unsynced. The old failure run
                   described the old credentials. */
                timer_force_ntp_sync();
                timer_note_wifi_join_result(true);
                mode = WAKE_SLEEP_SETUP_NET_WINDOW;
                break;
            case SETUP_SESSION_SLEEP_BUTTON_ONLY:
                mode = WAKE_SLEEP_BUTTONS_ONLY;
                break;
            case SETUP_SESSION_SLEEP_NORMAL:
            default:
                break;
        }
    }
    enter_deep_sleep(mode);
}

/* The automatic rule, asked at the top of each handler: no SSID on a cold
   boot or on any press goes straight to setup, with no hold. Returns only
   when setup was not chosen.

   A device with no SSID that comes up from a crash (FAULT) does not open
   setup by itself, and does not carry on into a window it cannot win either:
   it sleeps with buttons only, so the next press starts setup. That is the
   same place a timed-out session leaves it.

   Bed time is asked first and wins (see the section header). The BOOT-hold
   gesture never reaches this: its own wait already answered, and its
   no-SSID leg asks about bed time for itself. */
static void wake_flow_route_no_ssid(time_t now, setup_trigger_reset_class_t reset, bool button_wake) {
    if (lock_gate_bedtime_in_force(now)) {
        return;
    }
    const bool has_ssid = wake_flow_has_wifi_ssid();
    const setup_trigger_in_t in = {
        .has_wifi_ssid = has_ssid,
        .button_wake = button_wake,
        .cold_boot = reset == SETUP_TRIGGER_RESET_COLD,
        .boot_hold_completed = false,
    };
    if (setup_trigger_decide(&in) == SETUP_TRIGGER_MODE_SETUP) {
        wake_flow_run_setup_and_sleep(has_ssid);
    } else if (!has_ssid && reset == SETUP_TRIGGER_RESET_FAULT) {
        ESP_LOGW(TAG, "No SSID after a crash: not entering setup unasked, sleeping until a press");
        /* The crash may have come inside a session, whose QR code and
           access-point password are still on the glass for an AP that is
           gone. Paint the no-SSID end screen over them ("press any
           button") through the session's own op, and darken the pixels. */
        neopixel_stop();
        if (s_setup_ops_installed) {
            s_setup_ops.render_end_screen(SETUP_SESSION_END_FAILED, false);
        }
        enter_deep_sleep(WAKE_SLEEP_BUTTONS_ONLY);
    }
}

/* A press that woke the device with BOOT involved: a wake caused by BOOT
   itself, or an A-D press that found BOOT already down (the only way in on
   a build where BOOT cannot wake the device). It is not a button wake in
   the A-D sense and must not reach any of that path (the continuation
   guard, the chore claim, the LED ack, the rollover, the tail windows): a
   tap that does nothing must cost nothing but the wake. Does not return.

   With no SSID any press enters setup, this one included: no hold is
   needed, and nothing falls back to the schedule, so a device in a drawer
   stays in the setup / buttons-only cycle. The one exception is bed time
   in force on a plausible clock, which outranks the press as it does on the
   A-D leg: the device sleeps the ordinary schedule, and the timer wake that
   arms is what engages the lock. */
static void wake_flow_handle_boot_wake(void) {
    const bool has_ssid = wake_flow_has_wifi_ssid();
    if (!has_ssid && lock_gate_bedtime_in_force(hal_time_now())) {
        enter_deep_sleep(lock_gate_sleep_mode()); /* does not return */
    }
    if (!has_ssid || wake_flow_wait_for_boot_hold()) {
        wake_flow_run_setup_and_sleep(has_ssid);
    }
    enter_deep_sleep(lock_gate_sleep_mode());
}

/* THE OVERRIDE IS ONE-SHOT AND LEAVES A TOMBSTONE: every clear below is
   nvs_config_set_alarm_next(0), which clears only the HHMM (al_next), never the
   epoch (al_next_at). The epoch stays as a past instant so alarm_sched_next()
   keeps suppressing that date's scheduled alarm. Only the HA / document set of 0
   clears both.

   This clears an override HHMM that can never ring, so HA does not show it as
   pending for ever: one that passed unrung (a Charge Me! lock held the device
   past its grace, or a snoozed instance of it was dropped, which always lies
   past the instance's own grace), or one with no epoch (a power cut between the
   two writes of alarm_sched_set_override_now(), which writes the epoch first).
   An override that rang is cleared where it was handled (wake_flow_alarm_handled).
   One NVS read of the HHMM, so a wake with nothing pending writes nothing. */
static void wake_flow_alarm_tidy_override(time_t now) {
    uint16_t hhmm = 0;
    nvs_config_get_alarm_next(&hhmm);
    if (hhmm == 0)
        return;
    const uint32_t wall = s_alarm_cfg.override_wall;
    const bool stale = wall != 0 && (uint32_t)now >= wall + ALARM_FIRE_GRACE_SEC;
    const bool half_written = wall == 0;
    if (stale || half_written)
        nvs_config_set_alarm_next(0);
}

/* The day type the alarm screen names: the instance's own date's. */
static display_alarm_t wake_flow_alarm_screen(time_t now, bool snoozed) {
    return (display_alarm_t){
        .now = now,
        .day_type = schedule_get_day_type((time_t)s_alarm.alarm_wall),
        .art = display_alarm_art(), /* the instance's episode: drawn at its first screen, held until it is handled */
        .snoozed = snoozed,
        .ring_at = s_alarm.ring_at,
    };
}

/* A handled instance's end: its art episode is over, a consumed override is
   cleared (HHMM only, the tombstone stays: see wake_flow_alarm_tidy_override;
   never after a snooze: the instance is still in flight), and the wake cache
   plans around what is next. */
static void wake_flow_alarm_handled(time_t now) {
    display_lock_art_end(SPRITE_LOCK_ALARM);
    if (alarm_ring_consumed_override(&s_alarm, &s_alarm_cfg))
        nvs_config_set_alarm_next(0);
    wake_flow_alarm_refresh_wake(now);
}

/* ---- the Good-morning card ----------------------------------------------

   A dismissal that did not interrupt a running timer puts the card up in place
   of the timer screen. The decision and the deadline are alarm_ring's (RTC,
   alarm_rtc_t.card_until: the sleep plan wakes for the end of it); the paint
   itself is owed only by the wake that dismissed, so that is a plain static: a
   card nobody painted that wake (a lock took the wake, a break started) is
   simply never shown. It is chosen when it is painted, AFTER the dismissal's
   own network window, so a card that window fetched counts: the stored card
   when it is FRESH (received since the instance's pre-alarm window opened,
   alarm_card.h), else the built-in one. */
static bool s_card_due;

static void wake_flow_card_prepare(time_t now) {
    if (s_alarm.timer_interrupted || s_alarm_cfg.card_min == 0)
        return;
    alarm_ring_card_arm(&s_alarm, now, s_alarm_cfg.card_min);
    s_card_due = true;
}

static void wake_flow_card_paint(time_t now) {
    alarm_card_t card;
    const int64_t window_start = (int64_t)s_alarm.alarm_wall - (int64_t)s_alarm_cfg.lead_min * 60;
    if (!alarm_card_load(&card) || !alarm_card_fresh(&card, window_start > 0 ? (uint32_t)window_start : 0)) {
        const display_state_t st = make_display_state(0, now);
        /* Screen's allowance, NOT st.allocation_sec: that is the SELECTED slot's, so
           an alarm that rang over Meditation read "Screen time 15 min". */
        alarm_card_fallback(&card, schedule_get_day_type(now), app_state_screen_allowance_sec(now) / 60,
                            st.chore_outstanding);
    }
    display_card(&card);
    s_alarm_on_glass = true;
}

/* True while the card is on the glass, so the caller paints nothing over it:
   it paints it first when this wake owes it, holds through the minute wakes of
   its lifetime, and ends it at its deadline, or the moment a timer runs or a
   break starts (something else has the glass). The paint over it is then a
   full refresh: s_alarm_on_glass stays set from the card's own paint. */
static bool wake_flow_card_paint_due(time_t now) {
    if (!s_card_due)
        return false;
    s_card_due = false;
    wake_flow_card_paint(now);
    return true;
}

/* The hold is on the card being on the GLASS (display_card_on_glass), not on its
   deadline: a wake that never painted it (the failsafe, a lock, a break), or a
   repaint of any kind since (a lock screen, the OTA abort's, the ringing
   screen), leaves card_until set over a glass that shows something else, and
   holding that would freeze the minute updates until the deadline. Such a card is
   over: its deadline is cleared and the wake it planned for with it. */
static bool wake_flow_card_holds_glass(time_t now) {
    const timer_state_t state = timer_get_state();
    return alarm_ring_card_up(&s_alarm, now) && display_card_on_glass() && state != TIMER_RUNNING &&
           state != TIMER_BREAK;
}

static bool wake_flow_card_owns_glass(time_t now) {
    if (wake_flow_card_paint_due(now))
        return true;
    if (wake_flow_card_holds_glass(now))
        return true;
    if (s_alarm.card_until != 0) {
        s_alarm.card_until = 0;
        wake_flow_alarm_refresh_wake(now); /* the sleep no longer wakes for the card's end */
    }
    return false;
}

/* Any press ends the card and does nothing else: the press is consumed, and the
   repaint that follows is the timer screen, full. Only a card that is on the
   glass takes the press: one that is not (see above) is not there to end. */
static button_id_t wake_flow_card_press(button_id_t btn) {
    const time_t now = hal_time_now();
    if (btn == BTN_NONE || !alarm_ring_card_up(&s_alarm, now) || !display_card_on_glass())
        return btn;
    s_alarm.card_until = 0;
    wake_flow_alarm_refresh_wake(now); /* the sleep no longer wakes for the card's end */
    return BTN_NONE;
}

/* The alarm clock's step in a timer-tick wake, AFTER the day rollover (an alarm
   at 00:10 on a rollover wake must still ring, in that order) and BEFORE
   lock_gate_check_bedtime(), which may not return and which an alarm rings
   through. Decides from the wake's one alarm compute (the values the wake cache
   and the timer screen's marker use): clears an override that went stale or was
   half-written, and rings a due instance: stands the Bed Time lock down, pauses a
   RUNNING timer, paints the alarm screen, runs the ring (alert_run_alarm, with
   the CAPTURED tone), reads the clock again and applies the outcome. A snooze
   paints the snoozed screen and sleeps (does not return); a dismissal or a miss
   returns, with `*now` re-read and the wake's break start suppressed, and the
   normal tick repaints (fully: the alarm screen is on the glass). Rings only on
   a plausible clock and under the NORMAL or BEDTIME sleep mode: a due instance
   the Charge Me! or Config Error lock would silence is marked handled, so
   nothing waits on it. */
static void wake_flow_alarm_step(time_t *now) {
    /* A clock that was never set has no alarm: the compute left no instance
       (wake_flow_alarm_refresh_wake) and "now" means nothing to the grace. */
    if (!time_util_clock_plausible(*now))
        return;
    uint32_t missed = 0;
    const bool due = alarm_ring_due(&s_alarm, *now, s_alarm_next, &s_alarm_day, &missed);
    /* The instance this call silently dropped (a snooze held past its grace by a
       lock, or superseded by a later due one): its art episode is over. An
       override it carried is cleared by the stale rule just below, within the
       grace. */
    if (missed != 0)
        display_lock_art_end(SPRITE_LOCK_ALARM);
    wake_flow_alarm_tidy_override(*now);
    if (!due) {
        if (missed != 0)
            wake_flow_alarm_refresh_wake(*now); /* the state changed under the wake's compute */
        return;
    }
    /* Charge Me! and Config Error silence the alarm. A due instance they decline
       is marked handled (a dismissal nobody heard), so the wake cache does not
       keep aiming at a past instant and nap SLEEP_PLAN_MIN_SEC through the grace.
       Bed Time does not: the alarm rings through it. */
    const wake_sleep_mode_t mode = lock_gate_sleep_mode();
    if (mode != WAKE_SLEEP_NORMAL && mode != WAKE_SLEEP_BEDTIME) {
        (void)alarm_ring_after(&s_alarm, &s_alarm_cfg, *now, ALARM_RES_DISMISS);
        wake_flow_alarm_handled(*now);
        return;
    }
    lock_gate_bedtime_release_for_alarm(); /* the same wake's bed-time gate re-engages it if it still applies */
    batt_night_alarm(); /* the night's drain, from this wake's boot reading: before the sound and lights load the cell
                         */
    /* A running timer stops for the alarm. One already at or past its expiry
       wall is left for the tick to expire, so the expiry folds into this ring
       (wake_flow_fire_expiry_alert) instead of reading as a pause at 0. */
    const bool timer_ran_out = timer_get_state() == TIMER_RUNNING && timer_expiry_wall() <= (int64_t)*now;
    if (timer_get_state() == TIMER_RUNNING) {
        s_alarm.timer_interrupted = 1; /* no card after this instance: the timer screen goes back up */
        if (!timer_ran_out)
            timer_pause(*now);
    }
    s_alarm_rang = true; /* no break start this wake; a coincident expiry folds in */
    /* The art is drawn once per instance: wake_flow_alarm_screen asks the
       display's SPRITE_LOCK_ALARM episode, which holds the pick until the
       instance is handled, so a snoozed re-ring shows the same picture. */
    const display_alarm_t ringing = wake_flow_alarm_screen(*now, false);
    display_alarm(&ringing);
    s_alarm_on_glass = true;
    /* `ringing` is only queued: the ring starts on time with no network work
       before it (the radio never overlaps the sound), and the event rides the
       flush after the ring like the others. */
    wake_flow_alarm_event(ALARM_EVT_RINGING, *now);
    /* The CAPTURED tone, not the one next_alarm would use: after a snooze that
       may be a different instance. */
    const alarm_look_t look = {
        .vol_start = s_alarm.vol_start,
        .vol_max = s_alarm.vol_max,
        .ramp_s = s_alarm.ramp_s,
        .led_rgb = s_alarm_cfg.led_rgb,
        .led_pct = s_alarm_cfg.led_pct,
    };
    const alarm_ring_result_t result = alert_run_alarm(s_alarm.tone, (uint32_t)s_alarm_cfg.ring_min * 60000u, &look);
    /* A FRESH clock: the ring took time, and measuring the snooze from before it
       would shorten a 9-minute snooze by the length of the ring. */
    *now = hal_time_now();
    const alarm_outcome_t outcome = alarm_ring_after(&s_alarm, &s_alarm_cfg, *now, result);
    /* After the sound stopped: queued here, flushed by a window below (a
       dismissal or a miss, the same wake) or by the next minute wake (a snooze,
       which sleeps at once). */
    wake_flow_alarm_event(outcome == ALARM_OUT_SNOOZED  ? ALARM_EVT_SNOOZED
                          : outcome == ALARM_OUT_MISSED ? ALARM_EVT_MISSED
                                                        : ALARM_EVT_DISMISSED,
                          *now);
    if (outcome == ALARM_OUT_SNOOZED) {
        wake_flow_alarm_refresh_wake(*now); /* the sleep below plans around the snooze end */
        /* The dismiss path leaves a timer that ran out for the tick to expire
           (folded into this ring), but the snooze sleeps now: expire it here,
           silently, or TIME'S UP and the expiry alarm would sound over the snoozed
           screen at the next wake. */
        if (timer_ran_out)
            (void)timer_tick(*now);
        const display_alarm_t snoozed = wake_flow_alarm_screen(*now, true);
        display_alarm(&snoozed);
        enter_deep_sleep(lock_gate_sleep_mode()); /* does not return */
        return;
    }
    if (outcome == ALARM_OUT_DISMISSED)
        wake_flow_card_prepare(*now); /* before the handled refresh: the sleep plans for the card's end */
    wake_flow_alarm_handled(*now);
}

/* The pre-alarm wake of a timer tick, after the ring decision (a due alarm has
   rung or returned already). Queues `pre_alarm`; the window itself is the
   wake's usual one (the bed-time gate's, or the sync block's for a fresh
   queued event), so there is one window, not two, and it also syncs the clock.
   alarm_prewake_due() only passes with the window's whole worst case
   (ALARM_PREWAKE_MIN_WINDOW_SEC) still ahead, so it has ended before the alarm.
   The instance is marked whether or not the window succeeds: a second attempt
   belongs to the alarm's own wake. Only for an alarm that will ring: the
   Charge Me! and Config Error locks silence it, and a warning about a silent
   alarm would be a lie. */
static void wake_flow_alarm_prewake_step(time_t now) {
    if (!time_util_clock_plausible(now) || !alarm_prewake_due(&s_alarm, s_alarm_next, s_alarm_cfg.lead_min, now))
        return;
    const wake_sleep_mode_t mode = lock_gate_sleep_mode();
    if (mode != WAKE_SLEEP_NORMAL && mode != WAKE_SLEEP_BEDTIME)
        return;
    s_alarm.prealarm_wall = s_alarm_next;
    alarm_event_push(&s_alarm.evt, ALARM_EVT_PRE_ALARM, (uint32_t)now, s_alarm_next);
    wake_flow_alarm_refresh_wake(now); /* the sleep below now aims at the alarm itself */
}

/* Button wake: a D press while an alarm is SNOOZED dismisses it, and is nothing
   else (not the sync button). Returns the press the wake carries on with. Every
   other button keeps its timer-screen meaning. */
static button_id_t wake_flow_alarm_d_dismisses(button_id_t btn) {
    if (btn != BTN_D || s_alarm.phase != ALARM_PH_SNOOZED)
        return btn;
    wake_flow_alarm_event(ALARM_EVT_DISMISSED, hal_time_now());
    alarm_ring_dismiss_snoozed(&s_alarm);
    wake_flow_card_prepare(hal_time_now()); /* painted last, by the card epilogue of this wake */
    /* s_alarm_on_glass stays as the snooze left it: set while the snoozed screen
       is on the glass, and clear after a reboot, whose panel repaints in full. */
    wake_flow_alarm_handled(hal_time_now());
    return BTN_NONE;
}

void wake_flow_handle_timer_tick(void) {
    time_t now = hal_time_now();
    /* No SSID: a cold boot is setup's and a crash waits for a press, both
       ahead of the rollover and the lock gates (see the setup section).
       The reset reason is read for itself, like the gates below. */
    wake_flow_route_no_ssid(now, wake_flow_reset_class(esp_reset_reason()), false);
    wake_flow_handle_day_rollover(&now);
    /* After the rollover (an alarm at 00:10 on a rollover wake still rings) and
       before the bed-time gate, which may not return and which an alarm rings
       through. A snooze does not return from here. */
    wake_flow_alarm_step(&now);
    wake_flow_alarm_prewake_step(now);
    /* May not return; before the sync block so a locked re-wake runs
       exactly one net window (the rare release-by-edit fall-through
       repaints — lock_gate_promote_render below — and may add this wake's
       regular sync). A release leaves the lock screen on the glass until
       the render below replaces it, and every press made until then is
       the lock's (lock_gate.h) — the regular sync and the grid wait can
       hold Config Error up for tens of seconds after the gate let go. So
       the flag is raised here (the B poll drops B while it stands), and
       the latch is drained once the render has landed, not here: a D
       pressed during the grid wait would otherwise reach the latch drain
       below as ✓3. */
    const bool lock_released = lock_gate_check_bedtime(now);
    if (lock_released) {
        s_lock_screen_on_glass = true;
    }
    /* After rollover + bedtime (both of which want to see a live break),
       and before `before` is captured below — so a snap back to Screen is
       invisible to the before/after comparison and the wake-sticky
       break-ended promotion is what forces the full refresh. */
    wake_flow_break_end();

    bool synced_this_wake = false;
    /* A queued alarm event also asks for a window while it is fresh (a ring's
       own outcome, or the one a snooze left for this minute wake). */
    if (wake_policy_sync_due(timer_get_state(), timer_needs_ntp_sync(now), now, timer_last_ntp_sync(),
                             IDLE_SYNC_INTERVAL_SEC) ||
        alarm_event_flush_due(&s_alarm.evt, (uint32_t)now, timer_wifi_join_failures())) {
        net_apply_try_window();
        now = hal_time_now();
        synced_this_wake = true;
    }

    /* Cold boot / external reset only: the rollover + sync above already
       showed the WiFi pixel, but the grid wait + first paint below can
       hold a blank panel for tens of seconds more with buttons still
       wake-press-only — a dark, silent device reads as hung (field
       report). Deep-sleep tick wakes stay dark: a dim blink every minute,
       all day, isn't worth the battery. */
    if (esp_reset_reason() != ESP_RST_DEEPSLEEP) {
        wake_flow_show_status_leds();
    }

    /* Fast path: a break already due on arrival, before the grid wait and
       the paint — so the panel isn't refreshed with a main layout we are
       about to replace with the break screen.

       This runs BEFORE this wake's timer_tick, so it can meet a RUNNING
       slot already past its expiry wall (a late wake: the break gate does
       not look at the state, and the balance reads due at the wall when the
       allocation equals the interval). That is the tie, and it is served
       HERE: timer_start_break expires such a slot at its wall instead of
       pausing it, the break takes the alarm, and the expiry is owed to HA
       (enter_deep_sleep does not return). A break due with the expiry
       still ahead is not an expiry at all and pauses the run as before. */
    if (wake_flow_maybe_start_break(now)) {
        /* No window precedes this sleep except the sync above, so what that
           sync's own join raised (a B press in its poll), and the expiry a
           swallowed tie owes, are left to the next sync, whose snapshot
           carries the state (completions included). That is a RELAXATION of
           "the swallow still owes the publish": s_event_publish_owed is a
           plain static and dies with this sleep, accepted on the precedent
           of docs/planning/20261016.stats-publish-events (a path that
           sleeps immediately leaves its publish to the next scheduled
           sync; the late-wake tie is rare and the data is not lost). */
        enter_deep_sleep(lock_gate_sleep_mode()); /* break just started; sleep through it */
    }

    /* Land the render on the state's grid — the planner woke us on (or,
       when a sync was due, ~20 s before) the grid point; absorb the
       residue here. 25 s covers the sync lead without stalling
       event-watch wakes. Captured BEFORE the wait: a pause press during
       it must register as a state change (full refresh). Skipped on
       power-on/reset: the panel is blank and holding it dark for up to
       25 more seconds (field: 19 s) is worse than one off-minute render
       — the next tick wake re-aligns. */
    timer_state_t before = timer_get_state();
    if (esp_reset_reason() == ESP_RST_DEEPSLEEP) {
        wake_flow_wait_for_render_grid(WAKE_FLOW_GRID_WAIT_MAX_SEC);
    }
    now = hal_time_now();

    /* The grid wait above can span the break end; drain before the paint
       so the chime lands with it (the latch means a later drain would
       still work, just a paint too late). */
    wake_flow_break_end();
    int32_t remaining = timer_tick(now);

    /* The grid wait makes the true remaining a round minute at render
       time; snap away wake/render jitter so 1:10:59 never shows.
       Genuinely off-grid renders (slow sync) stay honest. */
    int32_t shown = remaining;
    if (timer_get_state() == TIMER_RUNNING) {
        shown = wake_policy_snap_minute(shown, SLEEP_PLAN_WATCH_SEC);
    }
    display_state_t st = make_display_state(shown, now);
    /* Same jitter snap for the break countdown, whether it is the break
       screen's own big clock or the chip behind another timer. */
    if (st.timer_state == TIMER_BREAK || st.break_banner) {
        st.break_remaining_sec = wake_policy_snap_minute(st.break_remaining_sec, SLEEP_PLAN_WATCH_SEC);
    }

    wake_render_t wr = wake_policy_render(before, timer_get_state(), false, wake_flow_break_ended_this_wake(), false);
    wr = lock_gate_promote_render(wr); /* a lock released this wake owes the panel a full one */
    /* The Good-morning card is the screen of this wake (or still is, on the glass):
       paint it or leave it, and take nothing off the glass flag. */
    const bool card_held = wake_flow_card_owns_glass(now);
    if (!card_held && wake_flow_alarm_glass_take() && wr == WAKE_RENDER_PARTIAL) {
        /* An alarm screen still on the glass: a partial cannot clear it. */
        wr = WAKE_RENDER_FULL;
    }
    if (!card_held) {
        switch (wr) {
            case WAKE_RENDER_EXPIRY_ALERT:
                wake_flow_expire_or_break();
                break;
            case WAKE_RENDER_FULL:
                display_full_refresh(&st);
                break;
            default:
                display_update(&st); /* partial; the cadence promotes every Nth to full */
                break;
        }
    } else {
        /* Everything latched until now was pressed while the card was being put up
           (the dismissal's own second tap included): not a timer press. */
        (void)buttons_take_pressed();
    }
    /* THE LOCK SCREEN HAS LEFT THE GLASS, so its claim on the buttons ends
       here. Everything latched until now was pressed while Config Error or
       Bed Time was showing — in the lock's own window, the regular sync
       after it, the grid wait, or the refresh itself — and is thrown away
       before the drain below can act on it. A press from here on is made
       on the repainted screen, and is a normal press. */
    if (lock_released) {
        s_lock_screen_on_glass = false;
        (void)buttons_take_pressed();
    }

    /* WHAT THE RENDER ABOVE (AND THE WAITS BEFORE IT) OWE HA: a pause made
       in the grid wait, an expiry this tick found, or a press made in the
       join poll of this wake's own sync. The panel is painted and the
       alarm has returned, so the window opens now. BEFORE the break check
       below, which paints a break and sleeps without returning here, so an
       expiry-then-break wake publishes the expiry before the break alarm's
       amp comes on. A press latched in the wake is a different event and
       gets its own tail's window. */
    wake_flow_publish_owed_window();

    /* A break earned in the SAME tick that expired a timer. The fast-path
       check above runs before timer_tick, so the expiry that pushed the
       balance over the interval is invisible to it.
       wake_flow_fire_expiry_alert returns (it repaints the main layout),
       so re-checking HERE — after the render switch — is what yields
       expiry-then-break in one wake, which is the order the alerts have
       to arrive in. This is the only call site that provides that
       ordering: finish_or_break_painting has the opposite shape, its break
       gate running before the tick in finish_action_and_render_painting. A no-op unless
       the balance is genuinely over, so it costs nothing on every other
       path.

       Re-read the clock first: `now` predates the render, and an expiry
       alert holds the CPU for ~15 s before returning. */
    now = hal_time_now();
    if (wake_flow_maybe_start_break(now)) {
        enter_deep_sleep(lock_gate_sleep_mode()); /* break just started; sleep through it */
    }

    /* A press that landed while this wake was awake (sync, grid wait,
       e-ink flush) is in the latch — act on it now or it evaporates at
       deep sleep (losing the start/pause race against the minute render).
       Same guards as a wake press, via the shared latch pick and routing
       the break tail uses (see wake_flow_pick_latched_press): A is in the
       candidate set because it has a binding and the pick's B > C > D > A
       priority keeps it from swallowing the press next to it, and D joins
       it only while the mode says CHORES, where it is ✓3 rather than the
       sync button. Must run BEFORE maybe_wait_for_event: the final-minute
       watch discards pre-watch latched presses at entry.

       A C in Timers mode is not a single swap here but the first press of
       Button C's counted clicks (wake_flow_counted_swap), exactly as the EXT1
       wake press is: a press made in the grid wait or the sync lands in this
       drain, and the presses that follow it are counted. Presses made BEFORE
       this point are one bit in the latch and count once. A refused gesture
       (RUNNING, no extra timer) does nothing, as a refused latched press
       always has. The minute's render has already painted the glass, so a lap
       home owes it nothing (`glass_current`). */
    int pick = wake_flow_pick_latched_press();
    if (pick >= 0) {
        timer_state_t painted = timer_get_state();
        bool swapped = false;
        bool paint = true;
        bool acted;
        if ((button_id_t)pick == BTN_C && timer_mode() != APP_MODE_CHORES) {
            const swap_gesture_t gesture = wake_flow_counted_swap(&now, true, &paint);
            swapped = (gesture == SWAP_GESTURE_COMMITTED);
            acted = (gesture != SWAP_GESTURE_REFUSED);
        } else {
            acted = wake_flow_dispatch_latched_press((button_id_t)pick, &now, painted, !synced_this_wake, &swapped);
        }
        if (acted) {
            wake_flow_show_status_leds();
            finish_or_break_painting((button_id_t)pick, painted, now, swapped, paint);
        }
    }
    maybe_wait_for_event();
    maybe_apply_update(); /* second window; does not return when it commits */
    enter_deep_sleep(lock_gate_sleep_mode());
}

void wake_flow_handle_button_wake(void) {
    button_id_t btn = buttons_get_wakeup_button();

    /* BOOT decodes as BTN_NONE, which the A-D path below would treat as a
       press with no action and run in full. Taken here, with the same
       wake's resolved button, before anything of that path happens.

       THE SAME HANDLER TAKES AN A-D PRESS MADE WITH BOOT ALREADY HELD (the
       second test below, after the continuation guard). That
       is the gesture on a build where BOOT cannot wake the device: nothing
       is listening to BOOT while it sleeps, so the owner holds it first and
       lets the press wake the device. It is checked at entry because the
       awake waits poll only the A-D latch, and the press is not an action
       either way: BOOT held beside it means setup, not "refresh". */
    if (buttons_woke_by_boot(btn)) {
        wake_flow_handle_boot_wake(); /* does not return */
    }

    /* Continuation of a hold, not a new press: same button as at sleep
       entry and the sleep lasted no time at all. Skip all action AND
       display work (a hold would otherwise churn the panel every ~3 s)
       and go back to waiting for release. It runs AHEAD of the awake
       gesture below: an A still held from the last sleep is not a new
       gesture, and with BOOT held beside it the gesture would otherwise run
       a fresh hold wait on every instant re-wake. */
    if (btn != BTN_NONE && (s_held_mask_at_sleep & (1u << (int)btn)) &&
        (int64_t)hal_time_now() - s_sleep_entry_time <= 2) {
        ESP_LOGI(TAG, "button %d still held from previous wake - ignoring", (int)btn);
        enter_deep_sleep(lock_gate_sleep_mode()); /* does not return */
    }

    if (btn != BTN_NONE && buttons_is_boot_pressed()) {
        wake_flow_handle_boot_wake(); /* does not return */
    }

    /* No SSID: any press is setup's, with no hold. Ahead of the strip claim,
       the LED ack, the rollover and the lock gates (see the setup section),
       so nothing is lit and no window runs for a device that cannot join. */
    wake_flow_route_no_ssid(hal_time_now(), SETUP_TRIGGER_RESET_WAKE, true);

    /* THE ONLY PLACE THE CHECKLIST CLAIMS THE STRIP (row C17, design
       §2.5's power discipline). A press caused this wake, so somebody is
       holding the device and looking at it; no other entry point can say
       that, which is why the claim is made from the EXT1 decode and
       nowhere else.

       ABOVE THE ROLLOVER ON THE NEXT LINE, and that ordering is the
       whole of the net_window fix rather than a tidy-up: the rollover
       opens a network window from inside this handler's own prologue
       (net_apply_try_window, via wake_flow_handle_day_rollover), and
       net_window.c's sync pixel is index 3 — THE GATE, since M2-HW2
       inverted the strip — painted (0,20,0) on success, which is byte for
       byte the checklist's "done" green, and on the gate that green means
       the withheld time is GRANTED. Claimed after the window opened, the
       first press of the day after midnight would show the day released
       when nothing had been acked.
       net_window_claim_leds() carries the rest of the argument.

       KEYED ON THE SCREEN THE PAINTER WOULD CHOOSE, not on the mode byte,
       and that is a correctness fix rather than a nicety. The mode byte and
       the timer state are INDEPENDENT: button_actions.c gates an ack on the
       mode and the row count with no timer-state term, so a press applies
       while a timer runs, while display_screen_for() answers MAIN for a
       RUNNING timer however the mode reads. Keyed on the mode alone, a
       press made during a running timer looked like nothing had happened —
       and then the NEXT button wake claimed the strip, painted four chore
       colours over a TIMER screen, and replaced the RUNNING green on pixel
       0 with the gate's colour for the whole wake. That destroys the one
       piece of feedback that says the device is alive and counting.
       The count term comes along with it and is worth having on its own: in
       chore mode with an emptied list the old test claimed the strip,
       stood the sync pixel down, and painted four dark pixels for nothing.

       Asking display_screen_for() rather than restating its three terms is
       the whole point — the two cannot disagree, today or after a later
       edit, because there is only one answer and this reads it. It costs
       one flash read on a chore-mode button wake, which is the read
       wake_flow_paint_chore_strip() makes on the very next line anyway and
       which its comment already pays for: a handful of times on a day
       somebody uses the feature, never on the tick wakes the fleet runs.

       In every other mode the sync pixel is how the user knows the radio
       is up, and nothing is claiming the strip.

       NOT ON A LOCKED DEVICE (M3-T4). A config-locked device in chore mode
       wakes on D with Config Error on the glass, and the gate below holds
       the wake inside its window for up to a minute and a half; claimed
       here, the strip would show chore colours — the gate pixel included —
       over a lock screen for all of it, and stand the sync pixel down in
       the one window whose outcome the user is waiting on. A release
       inside the gate leaves the wake unclaimed: the checklist it repaints
       gets the timer-state paint a tick wake's checklist gets
       (wake_flow_show_status_leds' carried hazard), because claiming after
       the gate would be a second write site for s_chore_strip_lit. */
    if (lock_gate_sleep_mode() == WAKE_SLEEP_NORMAL && wake_flow_chore_screen_now()) {
        s_chore_strip_lit = true;
        net_window_claim_leds();
    }

    /* Immediate "button heard" ack — current state colour, updated to the
       resulting state below once the action has run.

       In chore mode this is §2.5's PRE-PRESS FRAME instead: the strip as
       it stood before the press, so the flip that follows is a change
       rather than a colour that simply appears. (There is no hold between
       the two; the frame is only visible for as long as the apply takes.)
       Which of the two it paints is the claim above, so the ordering is
       claim, then paint, and they cannot be swapped. */
    wake_flow_show_status_leds();

    time_t now = hal_time_now();
    wake_flow_handle_day_rollover(&now);
    /* A snoozed alarm answers D here (the press is consumed; see the helper). */
    btn = wake_flow_alarm_d_dismisses(btn);
    btn = wake_flow_card_press(btn); /* any press ends the card and is not an action */
    /* IDLE overnight: the threshold crossing may first be observed on a
       button press (one that lands before that minute's tick wake; idle
       wakes are a minute apart, idle syncs are hourly by default). The press is
       swallowed and the transition is silent per the alert rules. */
    if (lock_gate_check_bedtime(now)) { /* may not return */
        /* A LOCK LET GO THIS WAKE, AND THE PRESS WAS THE LOCK'S. On a
           device that went to sleep locked this is the config-error lock —
           its sleep arms Button D alone, and the bed-time and charge
           sleeps arm nothing — so the press is D, and "fix it in HA, then
           press D" means D reaches the gate's window early and does
           NOTHING ELSE. Before M3-T4 the wake fell through into the switch
           below with the press intact: in chore mode D ticked ✓3 (and
           could release the chore gate); on the timer screen it bought a
           second window and an update check. The same holds for the early
           release (the pair already good at wake start). The one release
           the press can be A, B or C in is an engage-and-release inside
           the gate on a device that was UNLOCKED when it slept: the pair
           went bad and was fixed within this one wake. That press is
           consumed too, and deliberately — Config Error was painted, so
           the press was answered by the lock screen, not by its action.

           Consumed means three things. The switch sees BTN_NONE, so no
           action runs. Every press still in the latch was made while the
           lock screen was up, and none of them survives: the join poll
           already threw B away (wake_flow_poll_button_b_action), and the
           rest go to the bare take below the chore coalescer — which is a
           no-op on this wake, because its guard needs an ack applied THIS
           wake and nothing here applies one. No drain of its own here for
           that reason; test_m3t4_a_release_by_d_in_chore_mode_ticks_nothing
           latches a ✓2 in the lock's window to pin it. Nothing between
           here and the render polls a press, so nothing can be made on a
           lock screen and acted on later. And the render below is a FULL
           refresh, because the panel still holds the lock screen
           (s_lock_screen_on_glass, which that render clears; until then
           the B poll drops B). The rest of the tail is an
           ordinary wake's: the normal screen, checklist or timers as the
           mode says, then sleep. */
        btn = BTN_NONE;
        s_lock_screen_on_glass = true;
    }
    /* Same ordering as the tick handler: after rollover + bedtime, before
       `before` is captured, so a snap back to Screen rides the
       wake-sticky break-ended promotion rather than confusing the state
       diff. */
    wake_flow_break_end();
    timer_state_t before = timer_get_state();
    bool swapped = false;
    bool paint = true; /* false only after a counted swap that came home and owes nothing */
    /* A release made by this wake's acks is published once, after the
       gesture's last paint (wake_flow_repaint_chore_acks_until_quiet). */
    s_gesture_defers_release_publish = true;

    switch (btn) {
        /* A rides with B (and with C in Chores mode, below): same dispatch,
           same tail. It shares their
           arm rather than getting one of its own because there is nothing
           of the wake to special-case — the mode is a render selector, so
           a toggle owes the panel the same repaint a swap does and
           nothing more. `allow_net_window` is passed true for the same
           reason it is for C: the A arm never consults it (only B's start
           and resume open a window), so the value is uniform here rather
           than encoding a distinction that does not exist.

           A break end is drained above, before `before` is captured, so
           the drain inside the dispatch's A arm finds nothing on this
           path. That arm's ordering exists for
           wake_flow_poll_break_buttons (the break tail), which is the
           ONLY caller with no such prologue — do not write "the two
           latch-drain callers" here, which an earlier revision did and
           which is false: wake_flow_handle_timer_tick calls
           wake_flow_break_end() twice unconditionally, once below its
           rollover + bedtime prologue and once below the render grid
           wait, and both are above its own latch drain — so the tick path
           has the same prologue this one does and carries the same
           residual (see the A arm). Stated by position rather than by
           line number on purpose: the numbers this sentence used to carry
           had drifted several hundred lines, which turns the one piece of
           evidence correcting an earlier mistake into a dead pointer. */
        case BTN_A:
        case BTN_B:
            wake_flow_dispatch_button_action(btn, &now, before, true, &swapped);
            break;
        case BTN_C: {
            /* IN CHORES MODE C IS ✓2 and goes through the dispatch like B
               and A. In Timers mode it opens Button C's counted clicks
               instead of a single swap (wake_flow_swap_count_gesture says
               what that is, and what it does with other buttons' presses).
               `paint` is the gesture's answer to whether the panel owes a
               paint at all: only a lap that came home, with nothing else
               this wake owing the glass one, says no. A refused swap keeps
               today's single repaint. */
            if (timer_mode() == APP_MODE_CHORES) {
                wake_flow_dispatch_button_action(btn, &now, before, true, &swapped);
                break;
            }
            swapped = (wake_flow_counted_swap(&now, false, &paint) == SWAP_GESTURE_COMMITTED);
            break;
        }
        case BTN_D:
            /* CHORE MODE REBINDS D TO ✓3 (design 2.4). An update check and
               a network window are not what that row promises, so the
               sync leg below is skipped entirely — including on a refusal
               (a two-chore list has no ✓3), for the same reason B and C
               refuse rather than fall through.

               HERE AND NOT IN THE SHARED DISPATCH, deliberately, and the
               reason is the SYNC leg rather than the ack. The dispatch is
               also the two latch drains' path; an arm here would have to
               re-derive which caller it was serving before deciding
               whether D meant sync or ✓3. Keeping the binding at the EXT1
               decode means the sync leg is reachable from a real wake
               press and from nowhere else, which is what the latch masks
               used to say and now do not have to.

               WHAT THIS PARAGRAPH USED TO SAY, and it is worth recording
               because it was true for one task and then silently was not:
               "D is excluded from both latch pick masks — it stays
               wake-press-only ... and a latched D press goes on doing
               nothing at all." M2-T4b deleted that. wake_flow_pick_-
               latched_press() admits D to the pick while the mode byte
               says CHORES, precisely so ✓3 works in the break tail and
               the tick drain where ✓1 and ✓2 already did; a latched D in
               chore mode now acks. What survived unchanged is the fact
               those exclusions rested on — the shared dispatch still has
               no BTN_D arm
               (test_button_d_and_button_none_are_inert_in_the_dispatch) —
               so neither mask became load bearing even so. See the pick
               helper's own comment for the whole of it. */
            if (timer_mode() == APP_MODE_CHORES) {
                (void)wake_flow_apply_chore_ack(BUTTON_CHORE_IDX_D, now);
                break;
            }
            /* The second checking trigger, and the only one a person can
               reach on purpose — which is what makes it the one you use
               while testing an update. Whether it ACTUALLY checks is
               ota_flow_arm's answer, not this call site's: it depends on
               the ota_on_sync runtime flag, which only NVS knows.

               Deliberately before net_apply_open, for the same reason as
               the rollover, and deliberately NOT on Button B: B is the
               start/resume path, where the user is waiting on the panel
               and a manifest GET would sit between the press and the
               render. */
            wake_flow_note_alarm_for_ota();
            ota_flow_arm(OTA_TRIGGER_SYNC, ota_batt_pct(), lock_gate_charge_locked());
            /* NTP-gated paint, same as BTN B: sync now, MQTT after paint */
            if (net_apply_open()) {
                net_window_wait_ntp();
            }
            now = hal_time_now();
            break;
        case BTN_NONE:
        default:
            break;
    }

    /* §2.5 CLAUSE 4, AND IT IS AHEAD OF THE DRAIN BELOW FOR THAT REASON:
       a second box ticked in the same wake is a case the design blesses,
       and the bare take on the next line used to destroy it. Holding the
       panel work open here is what puts every flip AHEAD of the one
       refresh they all share, instead of racing a partial that cannot be
       interrupted. A no-op on every wake that is not a chore ack (the
       helper's three-term guard).
       BUTTON A IS TAKEN HERE TOO, for the same reason and against the same
       drain: an A made during this window would otherwise be
       eaten by that bare take. An applied A ends the window, and the render
       below paints the Timers screen full (wake_flow_take_gesture_toggle).
       `chore_spent_ms` is the wake's ONE burst budget, carried from this
       window into every window the tail below opens. */
    uint32_t chore_spent_ms = 0;
    wake_flow_coalesce_chore_acks(&now, &chore_spent_ms);

    /* Drain latch: the wake press itself was handled via the EXT1 decode
       above, and a STALE EDGE on the same button must not replay through
       the awake-press consumers below — e.g. a resume with <70 s remaining
       flows straight into the final-minute watch, where a stale B edge
       would instantly re-pause.

       WHAT COUNTS AS STALE CHANGED WITH M2-T12, and the narrowed claim is
       worth writing down because this sentence used to name release bounce
       first. button_latch's release gate now rejects a falling edge on a
       button nobody has seen come back up, which is the pad-held bounce
       case — so the edges that can still be sitting here are a SECOND TAP
       during the action, and chatter that arrived after a level sample had
       already observed the pad up. Both are stale for the same reason and
       the drain is unchanged; it is just no longer the only thing standing
       between a bouncing contact and a re-pause.

       ON A CHORE GESTURE THIS DRAIN TAKES NOTHING THE GESTURE WANTED: the
       coalescer above has already taken every ack and any A, so what can be
       left is a B/C/D made after an A ended the gesture — a timer press
       made before the Timers screen is even on the glass, which is exactly
       the stale edge this drain is for. Until M2-T15's fix pass it also
       took A itself, and that was the dead mode button. */
    buttons_take_pressed();

    finish_or_break_painting(btn, before, now, swapped, paint); /* e.g. resume with accrual already past the interval */

    /* THE PRESS MADE DURING THE PANEL WORK, which is the other half of the
       same defect: the refresh above holds the CPU with nothing polling, so
       a press there is latched and — before M2-T12 — was thrown away at
       sleep. It is already in the latch by the time the render returns, so
       the tail's first take grants no window and costs nothing on the wakes
       where nobody pressed anything; only a take that APPLIES opens a quiet
       window, and M2-T15 made that window come BEFORE the repaint rather
       than the repaint following at once — see the helper.
       The repaint is render_action_result and NOT finish_action_and_render_painting:
       the MQTT phase was released and joined by the tail above, and doing
       that twice would post the stat snapshot twice. */
    wake_flow_repaint_chore_acks_until_quiet(&now, &chore_spent_ms);
    maybe_wait_for_event();
    maybe_apply_update();                            /* second window; does not return when it commits */
    (void)wake_flow_card_owns_glass(hal_time_now()); /* a D dismissal's card goes up last */
    enter_deep_sleep(lock_gate_sleep_mode());
}

void wake_flow_handle_wake(uint32_t causes) {
    s_wake_start_ms = hal_time_now_ms(); /* the follow-up window's headroom reads it */
    /* First, so every sleep this wake ends in (including a failsafe one,
       which reads only RTC) has an alarm wake to plan around. */
    wake_flow_alarm_refresh_wake((time_t)hal_time_now());
    /* A BITMASK, not a value: the silicon can report several sources for
       one wake, so a press that coincided with the RTC alarm carries the
       timer bit too. Testing for equality would send it to the tick
       handler, where the press is never decoded and is thrown away at
       the next sleep. */
    if (causes & BIT(ESP_SLEEP_WAKEUP_EXT1)) {
        wake_flow_handle_button_wake();
    } else {
        /* Everything else, including a cold boot — which reports NO
           cause at all (esp_sleep_get_wakeup_causes() returns 0 when the
           reset was not an exit from deep sleep). The tick handler is
           what installs the day, syncs the clock and paints, so a power
           on has to land here and not on a wake button nobody pressed. */
        wake_flow_handle_timer_tick();
    }
}
