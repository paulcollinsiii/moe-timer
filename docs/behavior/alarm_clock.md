# Alarm clock

The device is also an alarm clock. A parent gives each day type an alarm in
Home Assistant, and the device rings it at that time, even from deep sleep and
even through Bed Time. B snoozes, D dismisses, and an alarm left alone repeats a
few times and then counts as missed. This is how that behaves on the device.
The settings are in [Configuring](../home_assistant/configuring.md#the-controls).

## When it rings

Each day type (holiday, weekend, summer, weekday, the same precedence as the
[day's allowance](timers_and_schedule.md#how-much-time-today)) has its own alarm
with an on switch, a time and a tone. Every alarm is **off** until a parent turns
it on; the default time is 07:00 and the default tone is Marimba arpeggio (the three
Wake melodies and the Custom WAV are choices too). Times
are local clock times, so a time zone's daylight-saving change needs no special
case. The one night that has no 02:30 rings at 03:30 instead; a repeated hour
rings once.

An alarm instance **fires** from its minute until five minutes after it. A
device that wakes later than that (a flat battery, a lock that held it) skips the
alarm silently instead of ringing late. The device wakes at the alarm's own
minute from deep sleep, in normal operation and under Bed Time.

**The next-alarm override** is a one-shot alarm. A parent sets a time, and the
device rings at its next occurrence. It replaces that date's scheduled alarm (so
an override at 06:30 on a day scheduled for 06:45 does not let the 06:45 ring
after it), and it adds an alarm on a day whose alarm is off. Once the override
has rung, been dismissed, been missed or gone by unrung, the control returns to
0, which means none. HA shows it back at 0 about five minutes after it rings,
even if the alarm is still snoozed then (the device clears an override once its
own five minutes have passed). Midnight (`0000`) therefore cannot be an override. The
override date stays suppressed after it is used, and the setting needs a clock
that has been set at least once.

## While it rings

The alarm screen shows the picture, the time, `Good morning!`, the day type
(`School day` for a weekday) and the button labels `Snooze` under B and
`Dismiss` under D. The picture is chosen at random from the alarm art the
firmware ships with when the alarm starts, and stays the same through snoozes.
It is not a setting. The tone loops, and its volume ramps from the day type's
start volume to its max volume over its ramp time, counted from the moment the
ring began (not from each play of the tone), then holds. The ramp is
**independent of the Alert volume**: muting alerts does not silence or cap the
alarm. The NeoPixels follow the same ramp in the alarm LED color (amber by
default). They breathe from the first moment, between 30 % and 100 % of a top
over four seconds; the top climbs with the volume ramp (never below a quarter
of the LED brightness, so a quiet start is still visible) and reaches the LED
brightness as the ramp ends. With no ramp (ramp time 0), a start volume equal
to the max, or a max of 0, they breathe at the full brightness from the start.
Quiet hours do not mute it. A snoozed ring starts its
ramp again, with the volumes and ramp time of the instance that was snoozed.
Brownout caution: full volume and bright LEDs together draw the most from the
battery; the defaults (150 %, 100 %) are untested on a low battery, so lower the
LED brightness if the device resets while ringing.

| Button | While ringing |
|--------|---------------|
| B | Snooze |
| D | Dismiss (wins when both are pressed together) |
| A, C | Ignored |

Only a press made after the ring starts counts, so a button held through it does
not dismiss it. The device plays the tone it captured when the alarm first rang,
even if the settings have changed since.

## Snooze, re-rings and missed

**Snooze** (default 9 min) stops the sound and puts the device to sleep. The
screen shows the alarm picture with `Again 6:54` until the device's next minute
wake repaints the timer screen over it (one full refresh); the device keeps its
minute wakes while snoozed, and also wakes at the snooze end to ring. A snooze
counts from the end of the ring, and a manual snooze can be repeated without
limit; each one resets the unattended count.

A ring that nobody presses a button for stops after the **ring time** (default
2 min) and snoozes by itself. After **re-rings** unattended rings in a row
(default 3) the alarm is **missed**: it stops, the timer screen returns and it
does not fire again. With re-rings at 0 the first unattended ring is missed.

While snoozed, a press of D dismisses the alarm and goes to the timer screen
without doing D's usual sync. B, A and C keep their timer-screen meaning.

A snoozed alarm is also bounded. It rings from its snooze end until five minutes
after; a wake later than that drops it silently. And a later alarm that is due
takes its place: the snoozed one is dropped and the later one rings.

## Dismiss

Dismiss, a miss and a drop all leave the device where a normal wake would: the
timer screen, repainted in full, with the next alarm shown (below). Nothing
else changes, so the next alarm is simply the next one.

### The Good-morning card

A dismissal that did not interrupt a running timer (nothing was running when the
alarm rang, and none was paused by it, even across snoozes) puts a card up
instead of the timer screen: a title, up to five lines, a weather icon and a
temperature. It stays through the minute wakes, which paint nothing over it,
until `alarm_card_min` minutes after the dismissal (default 30; 0 turns it off)
or any button press, which only ends the card and does nothing else. The timer
screen then returns, repainted in full. A new ring, a timer that starts or a
break that begins also ends it.

The card is the retained message on `magtag/<id>/card` when the device received
it since the instance's pre-alarm window opened (alarm minus `alarm_lead_min`),
otherwise a built-in one: "Good morning", the day type, today's Screen time in
minutes (the Screen timer's own allowance with today's adjustment, whichever
timer is selected) and, when any are outstanding, the chore count. The broker re-delivers the
retained card in every window, and the device counts a card as received only
when its content differs from the one it holds, so the card must change to be
fresh: the example automation `tools/ha/magtag_publish_card.yaml` dates it. An
unchanged card is stale and the built-in one is shown. Dismissing a snoozed
alarm with D opens no window, so it shows whatever was stored last, if fresh.
Its card replaces the timer repaint of that wake (one refresh).

## What else is going on

The alarm wins over the rest of the device's business:

- **A running timer pauses** when the alarm starts ringing. A timer whose expiry
  falls at or before the alarm instant is left to expire in the same wake; its
  TIME'S UP does not play a second sound (if the alarm is snoozed instead, that
  timer expires at once, silently, so TIME'S UP does not sound over the snoozed
  screen). A running timer that expires up to
  about 70 s after the alarm makes the device wake early for the expiry, so the
  alarm no longer shares that wake.
- **A due Screen Break is not started** on the wake the alarm rang; it starts on
  the next wake.
- **Bed Time** does not stop the alarm. The lock stands down for the ring and
  stays down while the alarm is snoozed, so the timer screen and D (dismiss) are
  available between rings. Once the alarm is handled (dismissed, missed or
  dropped) the same wake checks Bed Time again, and a device that is still inside
  its bed-time window goes back to the Bed Time screen. Dismissing an alarm at
  23:30 with bed time at 22:00 therefore ends on Bed Time.

| Lock | Alarm |
|------|-------|
| Bed Time | Rings, then Bed Time returns once the alarm is handled, if it still applies |
| Charge Me! | Does not ring, and the alarm is skipped |
| Config Error, No Clock | Does not ring, and the alarm is skipped |

A device whose clock has never been set never rings an alarm. An alarm that a
lock silences is marked handled, so the device does not keep waking for it.

### The pre-alarm wake

With a lead set (`alarm_lead_min`, default 10, 0 = off) the device wakes that many
minutes before an idle alarm, queues a `pre_alarm` event, and opens one network
window to publish it and sync the clock. The window is only opened with its
whole worst case (100 s: the 90 s join bound plus a 10 s margin) still ahead, so
it is over before the alarm; with less left (a 1 minute lead, or a device that
woke late) no window is opened and the alarm simply rings on time. It runs once
per alarm instance, and not when a lock will silence the alarm.

The ring itself starts at the alarm minute with no network work before it: the
radio never runs over the sound. The `ringing` event is queued when the ring
starts and arrives after it, with the `snoozed`, `dismissed` or `missed` event
that ends it. Anything that has to happen at the moment the alarm starts should
trigger from the next alarm timestamp sensor, not from `ringing`.

## The battery's night

The device has no charger-sense pin, so it works out whether it is on power from
the battery voltage it reads at the start of every wake (no extra reading, no
extra wake). The reading counts as **on power** when it is at the top of charge
(4180 mV or more) or has risen 60 mV or more since two wakes earlier, and as
**off power** when it is below the top and no higher than it was two wakes
earlier (a slow discharge from full counts, although it never falls 60 mV). The
verdict changes only when two consecutive wakes agree, so a reading flapping
around 4.18 V cannot flap it. A reading below the top that is higher than two
wakes earlier but by less than 60 mV changes nothing, so the verdict holds
through a slow climb. A flat reading below the top counts as off power, so a
device whose charger plateaus below 4180 mV will unlatch once the plateau is flat.

**Both numbers come from the owner's Home Assistant history (2026-12-10); per-wake
bench confirmation is still pending.** They are named `BATT_ON_POWER_TOP_MV` and
`BATT_ON_POWER_RISE_MV` in `include/battery_policy.h`. The history showed a fully
charged cell resting off power reading 4150-4154 mV for up to ~20 h, wake-to-wake
noise of 30-50 mV in single-sample dips and recoveries, and a plug-in as a
186-220 mV step followed by ~250 mV/h of charging. It is per network window
(roughly hourly), not per wake, so on frequent wakes the charging rise between two
wakes is small and detection relies on the plug-in step: the latch then holds
through the slow climb (a rise under 60 mV is a hold, not an "off").

What the history does and does not show about the top: a charger reached 4224 mV
once (the test unit), but the julia timer never exceeded 4168 mV, which may be its
charger's plateau. A device left plugged in at full may therefore unlatch (a flat
reading under 4180 mV counts as off), and the night it spends that way then records
about 0 % instead of being voided. To confirm per wake: log the battery
millivolts (the `battery_mv` sensor) at every wake over a plug and unplug cycle, with the device waking every minute (a
running timer does that). Note (1) the reading when idle and unplugged, (2) the
step when the cable goes in and how it moves over the next ten minutes, (3) the
plateau when the cell is full, (4) the step when it comes out, and (5) the
largest wake-to-wake wobble with nothing changing. The top level must sit above
(1) and (4) and at or below (3); the rise must clear (5) and still be reached by
(2) within two wakes. The detection of a plug-in rests on that step (a cell at
3.9 V is seen as on power because the step is 186-220 mV), not on the charging
rise per wake, and the latch holds through the slow climb that follows. Also note
whether the charger's plateau is above or below 4180 mV: that decides whether a
device left plugged in at full stays latched.

The device records the battery's state of charge when Bed Time engages and again
when the next alarm starts ringing, and keeps the **overnight drop** of the last
seven nights. A night on which the device was on power at any wake (the charger
hides the drain, even if it was unplugged again before morning), or on which the
charge rose, or that lasted over 16 hours (the alarm was off, or the clock
stepped), records nothing, and neither does an alarm on a day Bed Time did not
engage. Two sensors follow it: `alarm_overnight_drain` (the latest night's
drop, in percent) and `alarm_suggested_nag_pct`, the threshold those nights
suggest: the Charge Me! level (10 %), plus the worst of the seven drops, plus a
5 % margin, at most 100 (unknown until the first night is recorded). The history
survives a reboot (it is kept in flash); the open night does not, so the night
a firmware update lands records nothing.

### The bed-time charge nag

When Bed Time engages with an alarm armed less than 24 hours away (Bed Time
engages daily, so that alarm rings before the next one), the battery
at or under the **nag threshold** (`alarm_nag_pct`) and the device not inferred
to be on power, the Bed Time screen shows its "Plug me in for your alarm!"
variant (the Charge Me! picture, white on black), chirps once, and queues one
`charge_nag` event for HA. For the next `alarm_nag_chirp_min` minutes (default
20) the device then wakes every 2 minutes and chirps again, with no network
window on those wakes (the radio never overlaps the sound, and a window every
2 minutes would drain what the nag is protecting). The session ends when the
charger is detected (the screen goes back to plain Bed Time in that same
wake), when the minutes run out (the screen stays), when the alarm rings or
when Bed Time ends; a `charge_nag` event that no window delivered by then is
dropped, not published the next morning. A clock that steps backwards ends the
session instead of extending it. Home Assistant cannot stop a chirp session
once it has started; only `alarm_nag_chirp_min` (at most 30) bounds it. A nag
that is not due at the engage is not started later in the night, and there is
none at all when Bed Time engaged early (a Screen Break that would have crossed
it) or when the on-power inference has been running for fewer than 4 wakes
(after a reboot or an update): it cannot yet tell a charging device from an
unplugged one, so the nag stays silent. Threshold 0 turns the nag off; chirp minutes 0 keep the screen and
the event but no sound. The default threshold is 25 %. The nag never fights a
lock: Charge Me! (10 %) takes the device before Bed Time is judged, and the
Good-morning card and the ring are not on the screen at bed time. The inference
and the threshold's millivolt tests are provisional pending a bench.

## The timer screen

The timer screen shows the next alarm on the line beneath the battery row: a
small bell and the day and time, for example `Tue 6:45 AM`. It has its own line,
so it never clips the version string. The marker shows the **earliest upcoming ring**, so while an alarm is
snoozed it shows the snooze end. It is empty when no alarm is armed.

## Updates

The device refuses a firmware update while an alarm is snoozed, due within 15
minutes or within its pre-alarm lead if that is longer (or due and not yet
rung), or was dismissed or missed less than five
minutes ago, because an update reboots the device and a reboot loses that state
(see below). The check and the download are both skipped; they are tried again
at the next window. The skip is not reported as an update result.

## What can go wrong

- **A used override can arm again** when a configuration document that carries
  `next` is re-applied (a reseed, a new `ver`):
  [Configuring](../home_assistant/configuring.md#the-bulk-config-document).
- **A bad alarm setting is reported only in `config_ack`**, not on the device
  (the Config Error screen is the chore-free allowance lock, [Locks](locks.md#config-error)):
  [Configuring](../home_assistant/configuring.md#the-bulk-config-document).
- **A time zone change after an override was set** leaves the override at the old
  zone's time, and a document that carries both a new `tz` and `next` resolves
  `next` in the old zone, because the zone takes effect at the next wake.
- **A reboot loses the alarm's state.** A power loss, a crash or a reset zeroes
  the device's RTC memory. A snoozed alarm is dropped, and an alarm dismissed or
  missed less than five minutes ago rings again at the next wake, because the
  device no longer remembers handling it. The update reboot is held off for this
  ([Updates](#updates)); a power loss or a crash is accepted.
- **A device with no WiFi credentials** is in [setup mode](setup_mode.md), which
  runs ahead of the alarm, so it does not ring.
