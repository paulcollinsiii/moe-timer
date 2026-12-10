#pragma once
#include <stddef.h>
#include <stdint.h>

#include "esp_compat.h"
#include "timer.h"

#ifdef __cplusplus
extern "C" {
#endif

esp_err_t nvs_config_init_defaults(void);
/* Stamp derived from NVS_DEFAULTS_VERSION + the compile-time allocation
   defaults; init_defaults reseeds when the stored stamp differs. */
uint16_t nvs_config_defaults_fingerprint(void);

esp_err_t nvs_config_get_weekday_min(uint16_t *out);
esp_err_t nvs_config_set_weekday_min(uint16_t val);
esp_err_t nvs_config_get_weekend_min(uint16_t *out);
esp_err_t nvs_config_set_weekend_min(uint16_t val);
esp_err_t nvs_config_get_holiday_min(uint16_t *out);
esp_err_t nvs_config_set_holiday_min(uint16_t val);
esp_err_t nvs_config_get_summer_min(uint16_t *out);
esp_err_t nvs_config_set_summer_min(uint16_t val);

/* The chore gate's free slice of each day's allocation, in MINUTES, one
   key per day type and paired one-for-one with the four allocations
   above. MINUTES is the contract: config_is_valid_chore_free_min() takes
   minutes, and schedule_get_chore_free_sec() is the seconds accessor —
   handing seconds to the validator compiles and silently answers a
   different question (see config_validate.h).

   Two things these are NOT, and both are load-bearing:

   NOT SEEDED, and deliberately absent from the defaults fingerprint (see
   the NVS_DEFAULT_CHORE_FREE_* comment in nvs_defaults.h). An unwritten
   key reads back as its compile-time default of 0 — fully gated, and
   inert anyway while no chore is configured (design row C1) — which is
   the state every device in the field is in today. A row in
   NVS_SEEDED_U16S would change the fingerprint, reseed every deployed
   device and revert every HA-managed key with it.

   NOT the value the gate should be BUILT on without its allocation
   beside it: `chore_free > allocation` is a config error, so these are
   only ever meaningful as the pair config_apply.c resolves them in. */
esp_err_t nvs_config_get_chore_free_wd(uint16_t *out);
esp_err_t nvs_config_set_chore_free_wd(uint16_t val);
esp_err_t nvs_config_get_chore_free_we(uint16_t *out);
esp_err_t nvs_config_set_chore_free_we(uint16_t val);
esp_err_t nvs_config_get_chore_free_hol(uint16_t *out);
esp_err_t nvs_config_set_chore_free_hol(uint16_t val);
esp_err_t nvs_config_get_chore_free_sum(uint16_t *out);
esp_err_t nvs_config_set_chore_free_sum(uint16_t val);

/* MQTT broker (HA integration). Empty URI = MQTT disabled. */
esp_err_t nvs_config_get_mqtt_uri(char *buf, size_t len);
esp_err_t nvs_config_set_mqtt_uri(const char *uri);
esp_err_t nvs_config_get_mqtt_user(char *buf, size_t len);
esp_err_t nvs_config_set_mqtt_user(const char *user);
esp_err_t nvs_config_get_mqtt_pass(char *buf, size_t len);
esp_err_t nvs_config_set_mqtt_pass(const char *pass);

/* wifi_sta_config_t's own widths (ssid[32], password[64], esp_wifi_types.h)
   plus the NUL every caller's buffer needs — not NVS's own string limit,
   which is far larger. A legal WPA2 SSID can use all 32 bytes and a raw
   hex PSK all 64, so every buffer that reads or writes one of the two
   keys below must be sized from these, not a round number: rounding down
   even one byte silently truncates a value that was accepted and joined
   once (at provisioning time, against the full wifi_config_t) and then
   never joins again from the stored copy. */
#define NVS_CONFIG_WIFI_SSID_BUF 33
#define NVS_CONFIG_WIFI_PASS_BUF 65

esp_err_t nvs_config_get_wifi_ssid(char *buf, size_t len);
esp_err_t nvs_config_set_wifi_ssid(const char *ssid);
esp_err_t nvs_config_get_wifi_pass(char *buf, size_t len);
esp_err_t nvs_config_set_wifi_pass(const char *pass);

esp_err_t nvs_config_get_holidays(char *buf, size_t *len);
esp_err_t nvs_config_set_holidays(const char *blob, size_t len);

/* ---- HA config-in keys (phase 2); getters fall back to nvs_defaults ---- */
esp_err_t nvs_config_get_tz(char *buf, size_t len);
esp_err_t nvs_config_set_tz(const char *tz);
esp_err_t nvs_config_get_quiet_start(uint16_t *out);
esp_err_t nvs_config_set_quiet_start(uint16_t hhmm);
esp_err_t nvs_config_get_quiet_end(uint16_t *out);
esp_err_t nvs_config_set_quiet_end(uint16_t hhmm);
esp_err_t nvs_config_get_break_interval_min(uint16_t *out);
esp_err_t nvs_config_set_break_interval_min(uint16_t min);
esp_err_t nvs_config_get_break_duration_min(uint16_t *out);
esp_err_t nvs_config_set_break_duration_min(uint16_t min);
/* Bed Time HHMM (0 = disabled; loader validates via bedtime_hhmm_valid). */
esp_err_t nvs_config_get_bedtime(uint16_t *out);
esp_err_t nvs_config_set_bedtime(uint16_t hhmm);
/* Alert tone selections: tone_id_t indices (audio.c clamps on read). */
esp_err_t nvs_config_get_tone_expiry(uint16_t *out);
esp_err_t nvs_config_set_tone_expiry(uint16_t id);
esp_err_t nvs_config_get_tone_break(uint16_t *out);
esp_err_t nvs_config_set_tone_break(uint16_t id);
esp_err_t nvs_config_get_tone_bed(uint16_t *out);
esp_err_t nvs_config_set_tone_bed(uint16_t id);
/* Chore reward jingle: a reward_tone_id_t index (its own list; audio.c clamps). */
esp_err_t nvs_config_get_tone_chores(uint16_t *out);
esp_err_t nvs_config_set_tone_chores(uint16_t id);
/* Alert volume percent (0-TONES_VOLUME_MAX; audio.c clamps on read). */
esp_err_t nvs_config_get_alert_volume(uint16_t *out);
esp_err_t nvs_config_set_alert_volume(uint16_t pct);

/* Alarm clock. Per day type <d> in wd, we, hol, sum: _on (0/1), _time (HHMM),
   _tone (tone_id_t index), and the volume ramp: _vs (start %), _vm (max %),
   _rmp (ramp seconds). */
#define NVS_CONFIG_ALARM_DAY_DECL(d)                          \
    esp_err_t nvs_config_get_alarm_##d##_on(uint16_t *out);   \
    esp_err_t nvs_config_set_alarm_##d##_on(uint16_t v);      \
    esp_err_t nvs_config_get_alarm_##d##_time(uint16_t *out); \
    esp_err_t nvs_config_set_alarm_##d##_time(uint16_t v);    \
    esp_err_t nvs_config_get_alarm_##d##_tone(uint16_t *out); \
    esp_err_t nvs_config_set_alarm_##d##_tone(uint16_t v);    \
    esp_err_t nvs_config_get_alarm_##d##_vs(uint16_t *out);   \
    esp_err_t nvs_config_set_alarm_##d##_vs(uint16_t v);      \
    esp_err_t nvs_config_get_alarm_##d##_vm(uint16_t *out);   \
    esp_err_t nvs_config_set_alarm_##d##_vm(uint16_t v);      \
    esp_err_t nvs_config_get_alarm_##d##_rmp(uint16_t *out);  \
    esp_err_t nvs_config_set_alarm_##d##_rmp(uint16_t v)
NVS_CONFIG_ALARM_DAY_DECL(wd);
NVS_CONFIG_ALARM_DAY_DECL(we);
NVS_CONFIG_ALARM_DAY_DECL(hol);
NVS_CONFIG_ALARM_DAY_DECL(sum);
/* Shared: snooze and ring-cap minutes, unattended re-ring count. */
esp_err_t nvs_config_get_alarm_snooze_min(uint16_t *out);
esp_err_t nvs_config_set_alarm_snooze_min(uint16_t v);
esp_err_t nvs_config_get_alarm_ring_min(uint16_t *out);
esp_err_t nvs_config_set_alarm_ring_min(uint16_t v);
esp_err_t nvs_config_get_alarm_rerings(uint16_t *out);
esp_err_t nvs_config_set_alarm_rerings(uint16_t v);
/* Shared: the ring's LED colour ("#RRGGBB"; the buffer needs 8 bytes) and its
   brightness peak in percent. */
esp_err_t nvs_config_get_alarm_led_color(char *buf, size_t len);
esp_err_t nvs_config_set_alarm_led_color(const char *rgb);
esp_err_t nvs_config_get_alarm_led_pct(uint16_t *out);
esp_err_t nvs_config_set_alarm_led_pct(uint16_t v);
esp_err_t nvs_config_get_alarm_lead_min(uint16_t *out);
esp_err_t nvs_config_set_alarm_lead_min(uint16_t v);
esp_err_t nvs_config_get_alarm_card_min(uint16_t *out);
esp_err_t nvs_config_set_alarm_card_min(uint16_t v);
esp_err_t nvs_config_get_alarm_nag_pct(uint16_t *out);
esp_err_t nvs_config_set_alarm_nag_pct(uint16_t v);
esp_err_t nvs_config_get_alarm_nag_chirp_min(uint16_t *out);
esp_err_t nvs_config_set_alarm_nag_chirp_min(uint16_t v);
/* The stored card, an alarm_card_t (alarm_card.h) as an opaque blob. */
esp_err_t nvs_config_get_alarm_card(void *buf, size_t *len);
esp_err_t nvs_config_set_alarm_card(const void *buf, size_t len);
/* The overnight drain history, a batt_drain_t (battery_policy.h) as an opaque blob. */
esp_err_t nvs_config_get_alarm_drain(void *buf, size_t *len);
esp_err_t nvs_config_set_alarm_drain(const void *buf, size_t len);
/* Next-alarm override as HHMM (0 = none) and as the epoch it resolved to
   (0 = none; alarm_sched_resolve_override() computes it). */
esp_err_t nvs_config_get_alarm_next(uint16_t *out);
esp_err_t nvs_config_set_alarm_next(uint16_t hhmm);
esp_err_t nvs_config_get_alarm_next_at(uint32_t *wall);
esp_err_t nvs_config_set_alarm_next_at(uint32_t wall);
esp_err_t nvs_config_get_summer_start(char *buf, size_t len);
esp_err_t nvs_config_set_summer_start(const char *date);
esp_err_t nvs_config_get_school_start(char *buf, size_t len);
esp_err_t nvs_config_set_school_start(const char *date);
esp_err_t nvs_config_get_school_end(char *buf, size_t len);
esp_err_t nvs_config_set_school_end(const char *date);
esp_err_t nvs_config_get_dev_name(char *buf, size_t len); /* "" = use device_id */
esp_err_t nvs_config_set_dev_name(const char *name);
/* Applied HA config version ("" = never applied; cleared by a reseed so
   the retained HA config re-applies after a reflash). */
esp_err_t nvs_config_get_cfg_ver(char *buf, size_t len);
esp_err_t nvs_config_set_cfg_ver(const char *ver);
/* Last applied command id (apply-once dedup for the retained cmd topic). */
esp_err_t nvs_config_get_cmd_id(char *buf, size_t len);
esp_err_t nvs_config_set_cmd_id(const char *id);

/* ---- OTA ------------------------------------------------------------
   None of these are seeded by nvs_config_init_defaults and none are in
   the defaults fingerprint (see nvs_defaults.h) — a menuconfig change
   must not revert an HA-set endpoint. */
/* READER BUFFER SIZES ARE A CONTRACT, not a suggestion. hal_nvs_read_str
   wraps nvs_get_str, which returns ESP_ERR_INVALID_LENGTH on a buffer too
   small and writes NOTHING into it; get_str_*_default maps only
   NOT_FOUND to a default, so a reader that guesses low is left holding an
   UNINITIALISED buffer. Give each getter at least the bound named below.
   The setters reject over-long values rather than truncating, so a
   too-long write fails loudly instead of storing a corrupted value. */

/* Manifest endpoint; "" = OTA disabled. Buffer >= CFG_BOUND_OTA_URL_MAX. */
esp_err_t nvs_config_get_ota_url(char *buf, size_t len);
esp_err_t nvs_config_set_ota_url(const char *url);
/* Also check for an update on every Button D full sync (0/1). */
esp_err_t nvs_config_get_ota_on_sync(uint16_t *out);
esp_err_t nvs_config_set_ota_on_sync(uint16_t on);
/* Device-owned state (no bulk-document key): last attempt's reason code,
   the version the retry budget is counting against, the consecutive-
   failure count for that target, the last download's wall time, and which
   committed image is still awaiting certification. The first
   four feed the stat payload (ota_flow_stat reads them at PUBLISH time);
   a different target resets the count.

   Buffer >= CFG_BOUND_OTA_RESULT_MAX. */
esp_err_t nvs_config_get_ota_result(char *buf, size_t len);
esp_err_t nvs_config_set_ota_result(const char *reason);
/* Buffer >= CFG_BOUND_OTA_TARGET_MAX. Reading this one short is not
   cosmetic: the retry-budget comparison would never match its stored
   target, so the device would retry a doomed version forever. */
esp_err_t nvs_config_get_ota_target(char *buf, size_t len);
esp_err_t nvs_config_set_ota_target(const char *ver);
esp_err_t nvs_config_get_ota_fails(uint16_t *out);
esp_err_t nvs_config_set_ota_fails(uint16_t fails);
/* Milliseconds, so u32: a u16 saturates at 65.5 s and the download budget
   is CONFIG_MAGTAG_OTA_MAX_SEC. 0 = no download has ever completed a
   timing. */
esp_err_t nvs_config_get_ota_dl_ms(uint32_t *out);
esp_err_t nvs_config_set_ota_dl_ms(uint32_t ms);
/* The version an OTA reboot committed and that has not been certified yet;
   "" = nothing outstanding. The ONLY durable trace an OTA reboot leaves
   behind, and the signal a rollback is detected from — see ota_flow.c.
   Deliberately NOT ota_target: that key is the retry budget's, and it is
   re-pointed before every attempt. Not published; the reason string it
   produces is.

   Buffer >= CFG_BOUND_OTA_TARGET_MAX, and for the same reason ota_target
   needs one: a short read reports no match, which here would forge a
   rollback rather than merely miss one.  */
esp_err_t nvs_config_get_ota_pend_ver(char *buf, size_t len);
esp_err_t nvs_config_set_ota_pend_ver(const char *ver);

/* Extra-timer definitions from HA (timer_defs_install falls back to the
   Kconfig table when absent). Version/size drift reads as stale.

   `defined` was added WITHOUT a version bump, on purpose. It lands in two
   bytes that were already implicit padding, so sizeof() and every offset
   are unchanged (asserted below) and a blob written by an older build is
   byte-identical to one this build would write. A bump would have made
   nvs_config_get_timer_defs() reject every blob in the field, discarding
   the very table this field exists to protect. That is safe only because
   every writer memsets the whole struct before filling it — config_apply.c
   apply_timers(), ha_config.c load_defs(), and the pre-ad62dff boot write
   that created the blobs now on devices (357d2f6 main/timer_defs.c) — so
   the byte reads 0 on an existing blob, which is exactly the "provenance
   unknown, fall back to the name test" answer apply_timers() wants. Any
   new writer MUST memset too, or this reserve stops being trustworthy. */
#define TIMER_DEFS_BLOB_VERSION 2 /* v2: + break_eligible, + defined (padding) */
typedef struct {
    char name[16]; /* "" = slot disabled */
    int32_t min;
    uint8_t reload;
    uint8_t break_eligible; /* 1 = a genuine break activity (timer_def_t) */
    /* 1 = an authority (an HA `timers` document, or an HA per-timer
       control) set this slot. NOT the same question as "is the name
       non-empty": a slot whose reload/break switch was flipped before it
       was ever named is defined with an empty name, and apply_timers()
       must keep that flag rather than fall back to menuconfig. 0 on every
       blob written before this field existed — see the note above. */
    uint8_t defined;
    uint8_t rsvd; /* was implicit padding; named so nothing can hide */
} nvs_timer_def_t;
typedef struct {
    uint8_t version;
    uint8_t rsvd[3]; /* was implicit padding; named so nothing can hide */
    nvs_timer_def_t defs[TIMER_EXTRA_SLOTS];
} nvs_timer_defs_blob_t;
/* Measured on this toolchain, not assumed: naming the padding leaves every
   number identical to the v2 layout already on devices. The point of the
   asserts is the NEXT field — with no implicit padding left, it must
   either grow the struct (caught here) or visibly consume `rsvd`, which is
   an edit sitting directly under TIMER_DEFS_BLOB_VERSION. A sizeof assert
   alone would not do it: two more uint8_t used to fit for free. */
_Static_assert(sizeof(nvs_timer_def_t) == 24, "layout grew: migrate or bump TIMER_DEFS_BLOB_VERSION");
_Static_assert(offsetof(nvs_timer_def_t, min) == 16, "fields reordered");
_Static_assert(offsetof(nvs_timer_def_t, reload) == 20, "fields reordered");
_Static_assert(offsetof(nvs_timer_def_t, break_eligible) == 21, "fields reordered");
_Static_assert(offsetof(nvs_timer_def_t, defined) == 22, "fields reordered");
_Static_assert(offsetof(nvs_timer_def_t, rsvd) == 23, "fields reordered");
_Static_assert(16 + 4 + 1 + 1 + 1 + 1 == sizeof(nvs_timer_def_t),
               "implicit padding reappeared: a new field could hide in it");
_Static_assert(sizeof(nvs_timer_defs_blob_t) == 100, "blob layout changed");
_Static_assert(offsetof(nvs_timer_defs_blob_t, defs) == 4, "blob header layout changed");
_Static_assert(1 + 3 + TIMER_EXTRA_SLOTS * sizeof(nvs_timer_def_t) == sizeof(nvs_timer_defs_blob_t),
               "implicit padding reappeared in the blob header");
esp_err_t nvs_config_get_timer_defs(nvs_timer_defs_blob_t *out);
esp_err_t nvs_config_set_timer_defs(const nvs_timer_defs_blob_t *defs);

/* Timer crash-recovery snapshot. Load returns ESP_ERR_NVS_NOT_FOUND when
   never saved, ESP_ERR_INVALID_VERSION on size/version drift (stale
   firmware layout); content validation is timer_restore_snapshot's job. */
esp_err_t nvs_config_save_timer_snapshot(const timer_snapshot_t *snap);
esp_err_t nvs_config_load_timer_snapshot(timer_snapshot_t *out);

#ifdef __cplusplus
}
#endif
