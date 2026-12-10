#include <string.h>
#include <unity.h>

/* Single-TU: the alert engine compiled straight in, with FreeRTOS, the
   DAC, the NeoPixels and the button latch resolved by the stubs below.

   This suite exists for one reason above all others: the awake-failsafe
   extension used to be a compile-time binding (main.c passed the function
   pointer at every call, so it could not be omitted) and is now a runtime
   install into a module static, which CAN be omitted. Nothing in the
   compiler can catch a missing install, so the behaviour it guarantees —
   the extension happens, once per locate, with the full budget, before
   the first beep — is pinned here instead. */
// clang-format off
#include "../../main/alerts.c"
// clang-format on

/* ---- the effect log -----------------------------------------------------

   Half of what this suite pins is an ORDERING ("the failsafe is pushed
   out before the alarm starts"), not an outcome, so the stubs append to
   one shared log rather than each keeping its own counter. Everything is
   alrt_-prefixed: cppcheck's shadowFunction check runs across the whole
   TU and the module under test has statics and locals of its own. */

typedef enum {
    EV_EXTEND = 1,
    EV_PULSE_BEGIN,
    EV_PULSE_END,
    EV_AUDIO_RUN,
    EV_AUDIO_STOP,
    EV_NEOPIXEL_STOP,
} alrt_event_t;

static alrt_event_t alrt_log[64];
static int alrt_log_n;

static void alrt_log_push(alrt_event_t ev) {
    if (alrt_log_n < (int)(sizeof alrt_log / sizeof alrt_log[0])) {
        alrt_log[alrt_log_n++] = ev;
    }
}

/* Position of the first occurrence, or -1. Ordering assertions compare
   two of these; -1 on either side makes the comparison fail loudly
   instead of quietly passing on an effect that never happened. */
static int alrt_log_at(alrt_event_t ev) {
    for (int i = 0; i < alrt_log_n; i++) {
        if (alrt_log[i] == ev)
            return i;
    }
    return -1;
}

static int alrt_log_count(alrt_event_t ev) {
    int n = 0;
    for (int i = 0; i < alrt_log_n; i++) {
        if (alrt_log[i] == ev)
            n++;
    }
    return n;
}

/* ---- the dismissal model ------------------------------------------------

   alert_run_locate's own exit condition is a 600 s wall-clock read, so
   every case has to end by DISMISSAL — no test here may wait for time to
   pass. The model is the real one: a child standing next to a beeping
   device holds a button down, and run_alert's level scan catches it (the
   latch drain at the top of run_alert deliberately does not). Which round
   they reach for it is the case's parameter. */

#define ALRT_MAX_ROUNDS 8 /* hard stop, see alrt_pulse_begin note below */

static int alrt_rounds;            /* run_alert entries so far this case */
static int alrt_dismiss_after;     /* press on this round (1 = the first) */
static uint8_t alrt_held;          /* buttons_scan_held() answer */
static uint8_t alrt_latched;       /* buttons_take_pressed() latch */
static int alrt_latch_drain_calls; /* how often the latch was consumed */
static uint8_t alrt_pulse_r, alrt_pulse_g, alrt_pulse_b;
/* What the FIRST drain of the case actually returned. The call count
   alone cannot tell a consumed press from an empty latch — run_alert
   drains unconditionally — so a case that means "the stale press was
   eaten here" has to assert the CONTENT, not the count. */
static uint8_t alrt_first_drain;
static bool alrt_first_drain_seen;

uint8_t buttons_take_pressed(void) {
    uint8_t v = alrt_latched;
    alrt_latched = 0;
    alrt_latch_drain_calls++;
    if (!alrt_first_drain_seen) {
        alrt_first_drain_seen = true;
        alrt_first_drain = v;
    }
    return v;
}

uint8_t buttons_scan_held(void) {
    return alrt_held;
}

/* The alarm's poll: a scripted press lands in the latch at a given poll
   (1 = the first), then is consumed through the mask exactly as the real
   latch does, so a bit outside the mask would stay latched. */
static int alrt_mask_polls;     /* buttons_take_pressed_mask() calls so far */
static uint8_t alrt_mask_asked; /* the mask the alarm last asked for */
static int alrt_script_poll[4]; /* poll number each entry fires on, 0 = unused */
static uint8_t alrt_script_bits[4];

uint8_t buttons_take_pressed_mask(uint8_t mask) {
    alrt_mask_polls++;
    alrt_mask_asked = mask;
    for (int i = 0; i < 4; i++) {
        if (alrt_script_poll[i] == alrt_mask_polls)
            alrt_latched |= alrt_script_bits[i];
    }
    uint8_t v = (uint8_t)(alrt_latched & mask);
    alrt_latched = (uint8_t)(alrt_latched & ~mask);
    return v;
}

static void alrt_press_at(int poll, uint8_t bits) {
    for (int i = 0; i < 4; i++) {
        if (alrt_script_poll[i] == 0) {
            alrt_script_poll[i] = poll;
            alrt_script_bits[i] = bits;
            return;
        }
    }
}

/* Every alert round begins here, which makes this the one place that
   sees each iteration of the locate loop.

   The ALRT_MAX_ROUNDS stop fails the case OUT OF BAND rather than by
   setting alrt_held. That distinction is the whole point: alrt_held is
   only observable through buttons_scan_held(), which is a line inside
   the code under test, so a guard built on it is disarmed by the very
   regressions it exists to catch. Any change that stops honouring
   dismissal — dropping the level scan, pinning `dismissed` false,
   returning false from run_alert, dropping `!dismissed` from the locate
   while — also stops the guard from ever being able to end the loop, and
   the suite spins on a 600 s wall clock instead of failing. vTaskDelay is
   a no-op here, so that is a full-speed busy loop that overflows these
   int counters (UB) long before the clock runs out, and once alrt_rounds
   wraps negative the cap un-arms for good. All four were verified to hang
   with the old alrt_held-based guard and to fail cleanly with this one.

   Residual: a regression that stopped calling pulse_begin at all would
   not be counted here, but the EV_PULSE_BEGIN assertions catch that. */
void neopixel_alert_pulse_begin(uint8_t r, uint8_t g, uint8_t b) {
    alrt_rounds++;
    if (alrt_rounds >= ALRT_MAX_ROUNDS) {
        TEST_FAIL_MESSAGE("locate loop exceeded ALRT_MAX_ROUNDS - dismissal is not being honoured");
    }
    if (alrt_rounds >= alrt_dismiss_after) {
        alrt_held = 1;
    }
    alrt_pulse_r = r;
    alrt_pulse_g = g;
    alrt_pulse_b = b;
    alrt_log_push(EV_PULSE_BEGIN);
}

void neopixel_alert_pulse_end(void) {
    alrt_log_push(EV_PULSE_END);
}

/* The alarm's LED level, one per poll. */
#define ALRT_LEVELS_MAX 64
static uint8_t alrt_levels[ALRT_LEVELS_MAX];
static int alrt_level_n;

void neopixel_alert_pulse_level(uint8_t pct) {
    if (alrt_level_n < ALRT_LEVELS_MAX)
        alrt_levels[alrt_level_n] = pct;
    alrt_level_n++;
}

void neopixel_stop(void) {
    alrt_log_push(EV_NEOPIXEL_STOP);
}

/* ---- audio ---------------------------------------------------------------

   Four patterns share the engine; recording WHICH one ran is what keeps
   "the locate pulse" in the ordering assertions from being satisfied by
   some other alert's pulse. */

typedef enum {
    AUDIO_NONE = 0,
    AUDIO_EXPIRY,
    AUDIO_BREAK,
    AUDIO_BEDTIME,
    AUDIO_LOCATE,
} alrt_audio_id_t;

static alrt_audio_id_t alrt_audio_ran;

static void alrt_note_audio(alrt_audio_id_t id) {
    alrt_audio_ran = id;
    alrt_log_push(EV_AUDIO_RUN);
}

void audio_beep_sequence(void) {
    alrt_note_audio(AUDIO_EXPIRY);
}

void audio_break_alarm(void) {
    alrt_note_audio(AUDIO_BREAK);
}

void audio_bedtime_alarm(void) {
    alrt_note_audio(AUDIO_BEDTIME);
}

void audio_locate_alarm(void) {
    alrt_note_audio(AUDIO_LOCATE);
}

void audio_stop(void) {
    alrt_log_push(EV_AUDIO_STOP);
}

/* The alarm's tone: which id it was asked for, how many times it (re)started,
   and the live volume value it was handed, as read at each start (the first
   chunk of a play). There is deliberately NO audio_play_tone stub: the alarm
   must not play at the alert volume, and a call to it would not link. */
#define ALRT_STARTS_MAX 64
static int alrt_tone_starts;
static int alrt_tone_id;
static int alrt_start_vol[ALRT_STARTS_MAX];

void audio_play_tone_live(int tone_id, const volatile int *volume_pct) {
    if (alrt_tone_starts < ALRT_STARTS_MAX)
        alrt_start_vol[alrt_tone_starts] = *volume_pct;
    alrt_tone_starts++;
    alrt_tone_id = tone_id;
    alrt_log_push(EV_AUDIO_RUN);
}

/* ---- the FreeRTOS model --------------------------------------------------

   Cooperative and deliberately NOT inline. Running the audio task inside
   xTaskCreate would set s_audio_done before run_alert's poll loop starts,
   the loop would never execute a single iteration, no button could ever
   be seen, and alert_run_locate could then only end on its 600 s
   wall-clock cap — every case in this file would hang for ten minutes.

   So the task is queued, and vTaskDelay — the only point at which the
   real alert loop yields the core — runs it to completion, which is what
   a single-core scheduler does with a task that outranks the caller.
   The consequence cases rely on: s_audio_done becomes visible on the
   FIRST vTaskDelay after the create, i.e. at the end of poll iteration 0
   (or, when a button dismissed the alert before any delay, on the first
   iteration of the join loop). */

static void (*alrt_pending_task)(void *);
static int alrt_task_create_calls;
static int alrt_task_delete_calls;
static bool alrt_task_create_fails;  /* drive the visual-only alert path */
static bool alrt_run_task_at_create; /* run the task inside xTaskCreate (see the alarm's first chunk) */
static int alrt_delay_calls;         /* vTaskDelay calls: a join that spins shows up here */

int xTaskCreate(TaskFunction_t fn, const char *name, unsigned int stack, void *arg, unsigned int prio,
                TaskHandle_t *created) {
    (void)name;
    (void)stack;
    (void)arg;
    (void)prio;
    (void)created;
    alrt_task_create_calls++;
    if (alrt_task_create_fails) {
        return !pdPASS; /* nothing queued: no audio, and nothing to join */
    }
    if (alrt_run_task_at_create) {
        fn(NULL); /* a higher-priority task: it runs before create returns */
        return pdPASS;
    }
    alrt_pending_task = fn;
    return pdPASS;
}

void vTaskDelay(TickType_t ticks) {
    (void)ticks;
    alrt_delay_calls++;
    void (*fn)(void *) = alrt_pending_task;
    if (fn != NULL) {
        alrt_pending_task = NULL; /* clear before running: a task runs once */
        fn(NULL);
    }
}

void vTaskDelete(TaskHandle_t task) {
    (void)task;
    alrt_task_delete_calls++;
}

/* ---- the extenders under observation ------------------------------------ */

static int alrt_extend_a_calls;
static int alrt_extend_a_sec;
static int alrt_extend_b_calls;
static int alrt_extend_b_sec;

static void alrt_extend_a(int seconds) {
    alrt_extend_a_calls++;
    alrt_extend_a_sec = seconds;
    alrt_log_push(EV_EXTEND);
}

static void alrt_extend_b(int seconds) {
    alrt_extend_b_calls++;
    alrt_extend_b_sec = seconds;
    alrt_log_push(EV_EXTEND);
}

/* ---- harness ------------------------------------------------------------ */

void setUp(void) {
    alrt_log_n = 0;
    alrt_rounds = 0;
    alrt_dismiss_after = 1; /* dismissed on the first round unless a case says otherwise */
    alrt_held = 0;
    alrt_latched = 0;
    alrt_latch_drain_calls = 0;
    alrt_first_drain = 0;
    alrt_first_drain_seen = false;
    alrt_task_create_fails = false;
    alrt_run_task_at_create = false;
    alrt_delay_calls = 0;
    alrt_pulse_r = alrt_pulse_g = alrt_pulse_b = 0xFF;
    alrt_audio_ran = AUDIO_NONE;
    alrt_pending_task = NULL;
    alrt_task_create_calls = 0;
    alrt_task_delete_calls = 0;
    alrt_extend_a_calls = alrt_extend_a_sec = 0;
    alrt_extend_b_calls = alrt_extend_b_sec = 0;
    /* The module's statics are plain file-scope state, so the suite zeroes
       them directly (as test_lock_gate does) rather than making alerts.c
       carry a reset entry point the firmware would never call. Clearing
       s_extend_awake here is also what makes "never installed" — the
       default a forgotten install produces — a real, reachable case. */
    s_extend_awake = NULL;
    s_alert_active = NULL;
    s_audio_done = false;
    s_audio_task_exited = false;
    alrt_mask_polls = 0;
    alrt_mask_asked = 0;
    memset(alrt_script_poll, 0, sizeof alrt_script_poll);
    memset(alrt_script_bits, 0, sizeof alrt_script_bits);
    alrt_tone_starts = alrt_tone_id = 0;
    alrt_level_n = 0;
}

void tearDown(void) {}

/* The budget is asserted as a literal, not as LOCATE_MAX_SEC + 60: the
   point is the number of seconds the failsafe is actually pushed out by,
   and restating the expression under test would pass no matter what that
   expression became. 660 = the 600 s locate cap plus a minute of slack so
   the failsafe cannot land on the alarm's own tail. */
#define ALRT_EXPECTED_BUDGET 660

/* ---- the installed extender --------------------------------------------- */

void test_the_installed_extender_runs_once_with_the_full_budget(void) {
    alerts_set_extend_awake(alrt_extend_a);

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(1, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(ALRT_EXPECTED_BUDGET, alrt_extend_a_sec);
}

/* Ordering, and the whole reason the extension is not merely "somewhere
   in this function": pushing the failsafe out AFTER the alarm has already
   been cut short by it buys nothing. The pulse is the first thing the
   child sees or hears, so it is the deadline. */
void test_the_extension_lands_before_the_first_pulse(void) {
    alerts_set_extend_awake(alrt_extend_a);

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_EXTEND));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN));
    TEST_ASSERT_TRUE(alrt_log_at(EV_EXTEND) < alrt_log_at(EV_PULSE_BEGIN));
    /* -1 on the right would satisfy the comparison above by accident */
    TEST_ASSERT_TRUE(alrt_log_at(EV_PULSE_BEGIN) >= 0);
}

/* The pulse the assertion above orders against is the LOCATE one, not
   some other alert's: red at full tilt, with the classic max-volume beep
   pattern behind it. */
void test_the_locate_round_uses_the_red_locate_pattern(void) {
    alerts_set_extend_awake(alrt_extend_a);

    alert_run_locate();

    TEST_ASSERT_EQUAL_UINT8(248, alrt_pulse_r);
    TEST_ASSERT_EQUAL_UINT8(0, alrt_pulse_g);
    TEST_ASSERT_EQUAL_UINT8(0, alrt_pulse_b);
    TEST_ASSERT_EQUAL_INT(AUDIO_LOCATE, alrt_audio_ran);
}

/* The install is a standing one, not a one-shot ticket: a second locate
   in the same wake (a parent pressing the HA button twice) must extend
   the failsafe again, or the second alarm runs on whatever is left of the
   first extension. */
void test_a_second_locate_extends_again(void) {
    alerts_set_extend_awake(alrt_extend_a);

    alert_run_locate();
    alrt_rounds = 0; /* the second call is a fresh alarm */
    alrt_held = 0;
    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(2, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(ALRT_EXPECTED_BUDGET, alrt_extend_a_sec);
    TEST_ASSERT_EQUAL_INT(2, alrt_log_count(EV_EXTEND));
}

/* ONE extension per alert_run_locate, not one per beep round. The inner
   loop re-enters run_alert for as long as nobody answers; an extension
   moved inside it would restart the failsafe on every round and turn the
   600 s cap into an unbounded awake window on a device nobody is coming
   back to. */
void test_an_undismissed_locate_loops_but_extends_only_once(void) {
    alerts_set_extend_awake(alrt_extend_a);
    alrt_dismiss_after = 2; /* the first round beeps out unanswered */

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(2, alrt_log_count(EV_PULSE_BEGIN)); /* it did loop */
    TEST_ASSERT_EQUAL_INT(1, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_EXTEND));
    /* Each round spawns its own audio task and each task reaches its
       vTaskDelete. What this pins is narrower than "a stale task cannot
       leak into the next round": the cooperative model always drains
       alrt_pending_task to completion at the first vTaskDelay, so it
       cannot represent a task outliving its round at all. Both counts
       moving together is a proxy for the join loop still being there —
       deleting the join loop does kill this — and on device that loop is
       what stops a stale task setting s_audio_done on the NEXT alert
       while two tasks drive the DAC. The device-side hazard itself is
       not reproducible here. */
    TEST_ASSERT_EQUAL_INT(2, alrt_task_create_calls);
    TEST_ASSERT_EQUAL_INT(2, alrt_task_delete_calls);
}

/* ---- the missing / cleared extender ------------------------------------- */

/* The regression this whole suite guards: main.c can now forget the
   install. When it does, the alarm must still run and still end cleanly —
   degraded (the failsafe may cut it short), never crashed. */
void test_a_never_installed_extender_is_a_safe_no_op(void) {
    /* deliberately no alerts_set_extend_awake() call */
    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(0, alrt_log_count(EV_EXTEND));
    /* the alarm itself is unaffected: it pulsed, beeped and shut down */
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN));
    TEST_ASSERT_EQUAL_INT(AUDIO_LOCATE, alrt_audio_ran);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_END));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_NEOPIXEL_STOP));
}

/* Installing NULL is the same state, reached deliberately. It also pins
   the setter's contract in the other direction: a setter that ignored
   NULL (or refused to overwrite a live callback) would leave A armed. */
void test_installing_null_clears_a_live_extender(void) {
    alerts_set_extend_awake(alrt_extend_a);
    alerts_set_extend_awake(NULL);

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(0, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(0, alrt_log_count(EV_EXTEND));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN)); /* still alarmed */
}

void test_reinstalling_replaces_the_previous_extender(void) {
    alerts_set_extend_awake(alrt_extend_a);
    alerts_set_extend_awake(alrt_extend_b);

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(0, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(1, alrt_extend_b_calls);
    TEST_ASSERT_EQUAL_INT(ALRT_EXPECTED_BUDGET, alrt_extend_b_sec);
}

/* ---- the shared engine the locate path rides on ------------------------- */

/* alert_run() must not have picked up the extension: the expiry, break
   and bed-time alarms are seconds long and self-terminating — pushing the
   awake failsafe out for eleven minutes on every expiry beep would be a
   battery regression, not a fix. */
void test_the_ordinary_alerts_do_not_extend_the_failsafe(void) {
    alerts_set_extend_awake(alrt_extend_a);

    TEST_ASSERT_TRUE(alert_run(ALERT_EXPIRY));
    TEST_ASSERT_EQUAL_INT(AUDIO_EXPIRY, alrt_audio_ran);
    TEST_ASSERT_EQUAL_INT(0, alrt_extend_a_calls);

    /* Positive control. Without it the zero above is true by accident:
       delete the install on the first line and this test stays green,
       because nothing was ever armed to be observed. Running a locate on
       the SAME installed callback proves it was live the whole time, so
       the zero means "alert_run does not extend" rather than "there was
       no extender". */
    alert_run_locate();
    TEST_ASSERT_EQUAL_INT(1, alrt_extend_a_calls);
}

/* Dispatch: each kind reaches its own pattern. Guards the pattern table
   against the host build's Kconfig substitutions scrambling it. */
void test_each_alert_kind_runs_its_own_pattern(void) {
    TEST_ASSERT_TRUE(alert_run(ALERT_BREAK));
    TEST_ASSERT_EQUAL_INT(AUDIO_BREAK, alrt_audio_ran);
    TEST_ASSERT_EQUAL_UINT8(0, alrt_pulse_r);
    TEST_ASSERT_EQUAL_UINT8(150, alrt_pulse_g);
    TEST_ASSERT_EQUAL_UINT8(220, alrt_pulse_b);

    TEST_ASSERT_TRUE(alert_run(ALERT_BEDTIME));
    TEST_ASSERT_EQUAL_INT(AUDIO_BEDTIME, alrt_audio_ran);
    TEST_ASSERT_EQUAL_UINT8(120, alrt_pulse_r);
    TEST_ASSERT_EQUAL_UINT8(0, alrt_pulse_g);
    TEST_ASSERT_EQUAL_UINT8(200, alrt_pulse_b);
}

/* The drain at the top of every round is what stops a press from BEFORE
   the alarm pre-dismissing it; the level scan is what catches a button
   already held down through that drain. Both halves are load-bearing for
   the dismissal model every case above depends on. */
void test_a_press_latched_before_the_alarm_does_not_dismiss_it(void) {
    alrt_latched = 1;       /* a stale press from earlier in the wake */
    alrt_dismiss_after = 3; /* the real answer comes on the third round */

    alert_run_locate();

    /* The stale press really existed and really was eaten by the first
       round's drain: that drain returned the bit. Asserting
       alrt_latch_drain_calls here instead would be vacuous — run_alert
       drains unconditionally, so the count is identical whether or not
       anything was ever latched, and deleting the alrt_latched line above
       would leave the test green. */
    TEST_ASSERT_EQUAL_HEX8(1, alrt_first_drain);
    /* And it was never counted as a dismissal, so the alarm kept going.
       Drop the drain and round 1 ends it: one pulse, not three. */
    TEST_ASSERT_EQUAL_INT(3, alrt_log_count(EV_PULSE_BEGIN));
}

/* The DAC write path can fail to spawn. alerts.c documents the fallback
   in detail — "the alert runs visual-only: the poll loop still caps the
   pulse and a button still dismisses it" — but nothing exercised it, so
   the s_audio_task_exited = true that stands in for "nothing to join" was
   unverified. Get it wrong and the join loop below waits its full 2 s on
   a task that never existed, on every alert, forever. */
void test_a_failed_audio_task_still_alarms_visually_and_still_dismisses(void) {
    alrt_task_create_fails = true;
    alerts_set_extend_awake(alrt_extend_a);
    alrt_dismiss_after = 1;

    alert_run_locate();

    TEST_ASSERT_EQUAL_INT(1, alrt_task_create_calls); /* tried once */
    TEST_ASSERT_EQUAL_INT(AUDIO_NONE, alrt_audio_ran);
    TEST_ASSERT_EQUAL_INT(0, alrt_task_delete_calls); /* nothing spawned to delete */
    /* Still a real alarm, still extended, still shut down cleanly. */
    TEST_ASSERT_EQUAL_INT(1, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_END));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_NEOPIXEL_STOP));
}

/* ---- the alarm alert ------------------------------------------------------

   B snoozes, D dismisses, and A and C are taken and dropped: they must not
   count as a dismiss (a child's stray press must not silence an alarm) and
   must not stay latched for the tick-wake drain. The cap is polled in 100 ms
   steps, so cap_ms / 100 polls is the timeout. */

#define ALRT_B (1u << BTN_B)
#define ALRT_D (1u << BTN_D)

/* Amber at 40 %, a 10 -> 150 % ramp over 60 s (chosen figures, not the shipped defaults). */
static const alarm_look_t ALRT_LOOK = {
    .vol_start = 10, .vol_max = 150, .ramp_s = 60, .led_rgb = 0xFF7800u, .led_pct = 40};

static alarm_ring_result_t alrt_alarm(int tone, uint32_t cap_ms) {
    return alert_run_alarm(tone, cap_ms, &ALRT_LOOK);
}

void test_alarm_b_snoozes(void) {
    alrt_press_at(3, ALRT_B);

    TEST_ASSERT_EQUAL_INT(ALARM_RES_SNOOZE, alrt_alarm(3, 120000));

    TEST_ASSERT_EQUAL_INT(3, alrt_mask_polls); /* ended on the press, not the cap */
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_AUDIO_STOP));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_END));
}

void test_alarm_d_dismisses(void) {
    alrt_press_at(2, ALRT_D);

    TEST_ASSERT_EQUAL_INT(ALARM_RES_DISMISS, alrt_alarm(3, 120000));

    TEST_ASSERT_EQUAL_INT(2, alrt_mask_polls);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_AUDIO_STOP));
}

void test_alarm_d_wins_over_b_in_the_same_poll(void) {
    alrt_press_at(1, ALRT_B | ALRT_D);

    TEST_ASSERT_EQUAL_INT(ALARM_RES_DISMISS, alrt_alarm(3, 120000));
}

void test_alarm_a_and_c_ignored_then_timeout(void) {
    alrt_press_at(2, (uint8_t)(1u << BTN_A));
    alrt_press_at(4, (uint8_t)(1u << BTN_C));

    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(3, 1000));

    TEST_ASSERT_EQUAL_INT(10, alrt_mask_polls); /* 1000 ms / 100 ms: the whole cap */
    TEST_ASSERT_EQUAL_HEX8(0, alrt_latched);    /* taken and dropped, not left latched */
    /* the mask covers A..D, or A and C would stay latched */
    TEST_ASSERT_EQUAL_HEX8((1u << BTN_A) | (1u << BTN_B) | (1u << BTN_C) | (1u << BTN_D), alrt_mask_asked);
}

/* A press from BEFORE the ring, left latched, must not pre-dismiss it (the
   same drain run_alert does). */
void test_alarm_press_before_start_drained(void) {
    alrt_latched = ALRT_D;

    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(3, 500));

    TEST_ASSERT_EQUAL_HEX8(ALRT_D, alrt_first_drain); /* the drain ate it */
    TEST_ASSERT_EQUAL_INT(5, alrt_mask_polls);
}

/* The tone restarts each time it finishes, until the cap. The model's audio
   task completes on the first delay, so it finishes many times in the cap. */
void test_alarm_tone_loops_until_cap(void) {
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(4, 3000));

    TEST_ASSERT_TRUE(alrt_tone_starts >= 2);
    TEST_ASSERT_EQUAL_INT(4, alrt_tone_id); /* one pass per start: the loop is the engine's */
    TEST_ASSERT_EQUAL_INT(30, alrt_mask_polls);
}

/* The live volume value the poll loop publishes counts from the START OF THE
   RING: every restart of the tone (the model restarts it each poll) sees a later
   point on the ramp, never the beginning of one. 10 -> 150 over 3 s. That audio.c
   re-reads it before every chunk is not host-tested (audio.c is the DAC pump). */
void test_alarm_live_volume_counts_from_ring_start(void) {
    const alarm_look_t look = {.vol_start = 10, .vol_max = 150, .ramp_s = 3, .led_rgb = 0xFF7800u, .led_pct = 40};
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alert_run_alarm(3, 5000, &look));

    TEST_ASSERT_TRUE(alrt_tone_starts >= 10);
    TEST_ASSERT_EQUAL_INT(10, alrt_start_vol[0]); /* the ring's start: start volume */
    for (int k = 0; k < alrt_tone_starts && k < ALRT_STARTS_MAX; k++) {
        /* start k is poll k, k * 100 ms in */
        TEST_ASSERT_EQUAL_INT_MESSAGE(alarm_ramp_volume(10, 150, 3, (uint32_t)k * 100u), alrt_start_vol[k], "start");
    }
    TEST_ASSERT_TRUE(alrt_start_vol[20] > alrt_start_vol[5]); /* not restarted from the bottom */
    TEST_ASSERT_EQUAL_INT(150, alrt_start_vol[40]);           /* past the ramp: held at max */
}

/* The lights: the colour comes from the look, and the level follows
   alarm_led_level() at each poll (ramp fraction, then the breath). */
void test_alarm_leds_track_the_ramp(void) {
    const alarm_look_t look = {.vol_start = 10, .vol_max = 150, .ramp_s = 3, .led_rgb = 0x00A0FFu, .led_pct = 40};
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alert_run_alarm(3, 5000, &look));

    TEST_ASSERT_EQUAL_UINT8(0x00, alrt_pulse_r);
    TEST_ASSERT_EQUAL_UINT8(0xA0, alrt_pulse_g);
    TEST_ASSERT_EQUAL_UINT8(0xFF, alrt_pulse_b);
    TEST_ASSERT_EQUAL_INT(50, alrt_level_n); /* one per poll */
    for (int i = 0; i < 50; i++)
        TEST_ASSERT_EQUAL_UINT8_MESSAGE(alarm_led_level(10, 150, 3, (uint32_t)i * 100u, 40, 4000), alrt_levels[i],
                                        "level");
    /* the breath's top rises with the ramp (poll 0 and 40 are both tops), and the
       lights already breathe in the first period (poll 20 is the first trough) */
    TEST_ASSERT_TRUE(alrt_levels[40] > alrt_levels[0]);
    TEST_ASSERT_TRUE(alrt_levels[20] < alrt_levels[0]);
}

void test_alarm_pulses_amber_once_and_cleans_up(void) {
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(3, 1000));

    TEST_ASSERT_EQUAL_UINT8(255, alrt_pulse_r);
    TEST_ASSERT_EQUAL_UINT8(120, alrt_pulse_g);
    TEST_ASSERT_EQUAL_UINT8(0, alrt_pulse_b);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN)); /* one pulse for the whole ring */
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_END));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_AUDIO_STOP));
}

void test_alarm_without_an_audio_task_still_rings_visually_and_ends(void) {
    alrt_task_create_fails = true;
    alrt_press_at(3, ALRT_D);

    TEST_ASSERT_EQUAL_INT(ALARM_RES_DISMISS, alrt_alarm(3, 120000));

    TEST_ASSERT_EQUAL_INT(1, alrt_task_create_calls); /* tried once, not every poll */
    TEST_ASSERT_EQUAL_INT(0, alrt_tone_starts);
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN));
    /* nothing to join: the 2 s join must not run (two poll delays, no more) */
    TEST_ASSERT_TRUE_MESSAGE(alrt_delay_calls < 20, "the join spun on a task that never started");
}

/* A second ring must start its first chunk at ITS start volume, not at the
   value the previous ring left behind: the audio task can read the live volume
   before the poll loop's first update, so the setup itself has to publish it.
   (Run the task inside xTaskCreate to see that first read.) */
void test_alarm_first_chunk_plays_at_the_start_volume(void) {
    alrt_run_task_at_create = true;
    const alarm_look_t loud = {.vol_start = 200, .vol_max = 200, .ramp_s = 0, .led_rgb = 0xFF7800u, .led_pct = 40};
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alert_run_alarm(3, 500, &loud));
    TEST_ASSERT_TRUE(alrt_tone_starts >= 1);
    TEST_ASSERT_EQUAL_INT(200, alrt_start_vol[0]);
    const int first_of_ring_2 = alrt_tone_starts;

    const alarm_look_t quiet = {.vol_start = 10, .vol_max = 100, .ramp_s = 60, .led_rgb = 0xFF7800u, .led_pct = 40};
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alert_run_alarm(3, 500, &quiet));
    TEST_ASSERT_TRUE(alrt_tone_starts > first_of_ring_2);
    TEST_ASSERT_EQUAL_INT(10, alrt_start_vol[first_of_ring_2]);
}

/* The ring is the longest awake stretch the device has after locate: the
   failsafe must be extended to the cap plus the ordinary awake budget, before
   the first pulse: a full ring leaves the wake a normal one's worth, not 60 s. */
void test_alarm_extends_the_awake_failsafe_before_ringing(void) {
    alerts_set_extend_awake(alrt_extend_a);

    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(3, 120000));

    TEST_ASSERT_EQUAL_INT(1, alrt_extend_a_calls);
    TEST_ASSERT_EQUAL_INT(120 + CONFIG_MAGTAG_MAX_AWAKE_SEC, alrt_extend_a_sec);
}

void test_alarm_without_an_extender_still_rings(void) {
    TEST_ASSERT_EQUAL_INT(ALARM_RES_TIMEOUT, alrt_alarm(3, 1000));
    TEST_ASSERT_EQUAL_INT(1, alrt_log_count(EV_PULSE_BEGIN));
}

int main(void) {
    UNITY_BEGIN();
    RUN_TEST(test_alarm_b_snoozes);
    RUN_TEST(test_alarm_first_chunk_plays_at_the_start_volume);
    RUN_TEST(test_alarm_d_dismisses);
    RUN_TEST(test_alarm_d_wins_over_b_in_the_same_poll);
    RUN_TEST(test_alarm_a_and_c_ignored_then_timeout);
    RUN_TEST(test_alarm_press_before_start_drained);
    RUN_TEST(test_alarm_tone_loops_until_cap);
    RUN_TEST(test_alarm_pulses_amber_once_and_cleans_up);
    RUN_TEST(test_alarm_without_an_audio_task_still_rings_visually_and_ends);
    RUN_TEST(test_alarm_live_volume_counts_from_ring_start);
    RUN_TEST(test_alarm_leds_track_the_ramp);
    RUN_TEST(test_alarm_extends_the_awake_failsafe_before_ringing);
    RUN_TEST(test_alarm_without_an_extender_still_rings);
    RUN_TEST(test_the_installed_extender_runs_once_with_the_full_budget);
    RUN_TEST(test_the_extension_lands_before_the_first_pulse);
    RUN_TEST(test_the_locate_round_uses_the_red_locate_pattern);
    RUN_TEST(test_a_second_locate_extends_again);
    RUN_TEST(test_an_undismissed_locate_loops_but_extends_only_once);
    RUN_TEST(test_a_never_installed_extender_is_a_safe_no_op);
    RUN_TEST(test_installing_null_clears_a_live_extender);
    RUN_TEST(test_reinstalling_replaces_the_previous_extender);
    RUN_TEST(test_the_ordinary_alerts_do_not_extend_the_failsafe);
    RUN_TEST(test_each_alert_kind_runs_its_own_pattern);
    RUN_TEST(test_a_press_latched_before_the_alarm_does_not_dismiss_it);
    RUN_TEST(test_a_failed_audio_task_still_alarms_visually_and_still_dismisses);
    return UNITY_END();
}
