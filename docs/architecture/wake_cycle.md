# The wake cycle

The life of one wake, from reset to the next deep sleep: what runs in what
order, where the four locks cut in, how the next wake is chosen, and what
stops a wake that hangs. The device spends almost all its time asleep, and
every wake, whether from the timer, a button or a power-on, is a fresh boot
through `app_main()`.

## Boot

`app_main()` in `main/main.c` runs the same sequence on every wake. Its order
is a hardware contract, and `main.c` holds nothing else:

1. Start the panic breadcrumb (touches only RTC memory).
2. `neopixel_init()`, the first peripheral call: drive GPIO 21 high so the
   LEDs are off ([S27](../architecture.md#system-invariants)).
3. Arm the awake failsafe (below).
4. NVS: init, seed missing defaults, file a previous panic.
5. Set the time zone from NVS.
6. Validate the RTC timer state, install the timer definitions, and restore
   the NVS snapshot if RTC memory was wiped ([state.md](state.md)).
7. Run the OTA rollback detector ([ota.md](ota.md)), then init the buttons,
   the battery ADC and the display.
8. **Charge lock gate.** A battery at or below 10 % locks the device: the
   wake that engages the lock pauses any running timer, paints Charge Me and
   opens one network window to report it, and every locked wake sleeps 600 s
   without arming a button. It does not return.
9. Hand the wake-cause register to `wake_flow_handle_wake()`.

## Two handlers

`wake_flow_handle_wake()` (`main/wake_flow.c`) sends a wake whose causes
include EXT1 to the button handler; everything else, including a power-on,
which reports no cause, goes to the tick handler. Both follow the same shape:

```
day rollover ─▶ lock gates ─▶ break-end drain ─▶ the wake's own work ─▶ render
      ─▶ latched presses ─▶ awake watch ─▶ OTA download if one is pending ─▶ sleep
```

- **Day rollover.** On a new local date: queue yesterday's summary, arm the
  daily update check, open a network window, then restore today's snapshot
  or reset the day. The window comes first so the date is judged on a
  corrected clock.
- **Lock gates.** `lock_gate_check_bedtime()` runs no clock, then Bed Time,
  then config error. A gate that engages paints its own screen and ends the
  wake in `enter_deep_sleep()`. A gate that releases returns true; the wake
  then carries on, owes the panel a full refresh, and treats every press made
  while the lock screen was up as the lock's, so none of them acts.
- **The wake's own work.** A tick wake opens a network window if a sync is
  due: every 10 minutes while a timer runs, hourly otherwise, never during a
  break. It then waits up to 25 s so the render lands on the minute. A button
  wake runs the press: B, A and C through one dispatch; D syncs on the timer
  screen and ticks chore 3 on the checklist. A start, a resume or a D sync
  paints as soon as NTP settles and lets MQTT finish behind the panel.
- **Render.** `wake_policy_render()` picks a partial refresh, a full one, or
  the expiry alert ([display.md](display.md)).
- **Latched presses.** A press made while the device was awake is acted on
  now, through the same rules as a wake press ([peripherals.md](peripherals.md)).
- **Awake watch.** With 75 s or less to an expiry or a chiming break end, the
  wake stays up and fires the event within a second of its wall time instead
  of sleeping through it.

Either handler starts a screen break, before or after its render, once the
exposure balance has crossed its interval. It paints the break screen and
sleeps at once, skipping the rest of the wake. A button still held from a sleep that ended up to 2 s ago is a
continuation, not a press, and goes straight back to sleep (S24).

## Where the locks sit

There are four locks, and each owns its wake's screen and its sleep. The
charge gate runs in `app_main` before the decode; the other three run inside
both handlers right after the rollover, because they need the day settled.
Which sleep wins when several hold is fixed: charge, then Bed Time, then
config error, with no-clock sharing the config-error sleep (S20). What each
lock means to the family, and what clears it, is in
TODO-LINK(docs/behavior/locks.md).

## The break-end edge

A screen break ends on its own wall clock, often inside some other tick.
`timer.c` latches the end at the moment any tick observes it, and
`wake_flow_break_end()` is the one owner that drains it: chime if nothing else
is running and the end is less than 75 s old, return to the timer the break
interrupted, and force a full repaint. Both handlers drain it before
capturing the state they diff against, and again at the guaranteed drain
before sleep, so no tick can lose the edge and none can chime it twice (S10).

## Choosing the next wake

`enter_deep_sleep()` gathers seven side-effect-free timer readings and passes
them to the planner in `main/sleep_plan.c`, which is pure and host-tested:

| State | Wakes on | Typical nap |
|-------|----------|-------------|
| Idle, paused, expired | the next wall-clock minute, so the header clock flips on time | 5–64 s |
| Running, or Screen on its break | the countdown's own minute grid, so the display reads round minutes | 5–64 s |

Running wakes come 20 s early when a sync is due. Any wake is pulled in to
land about 70 s before an expiry or a break end. A break running behind
another timer counts as a second event only when its end will chime, because
a silent end needs no wake of its own. A lock replaces the plan with a fixed
interval: 600 s for charge, 7200 s for Bed Time, 1800 s for config error and
no-clock.

## The sleep funnel

Every sleep goes through `enter_deep_sleep()`, the only call to
`esp_deep_sleep_start()` (S42). In order, it:
1. joins any open network window (at most 15 s);
2. certifies the running image if it is new ([ota.md](ota.md));
3. saves the timer snapshot;
4. waits up to 3 s for buttons to be released and notes any still held;
5. turns the LEDs off with an acknowledged stop, then holds GPIO 21 (gate)
   and GPIO 16 (amp) through the sleep;
6. reports a break end that was never drained;
7. arms the button wake mask and the planned timer wake, and sleeps.

## The awake failsafe

A one-shot `esp_timer` armed at boot forces a sleep after
`CONFIG_MAGTAG_MAX_AWAKE_SEC` (180 s), so a hung radio or a stuck panel cannot
drain the battery. It enters the same funnel, so the snapshot is still saved,
but it first tells `ota_flow` that this sleep must not certify a new image.
Only the locate alarm and an OTA download may push it out (S41).
