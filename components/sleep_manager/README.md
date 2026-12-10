# sleep_manager

Low-power manager (rewrite of legacy `sleep_mode.c`,
`TASK_sleep_manager.md`). Battery voltage (read from
**battery_monitor**, this component owns no ADC) drives a pure
ladder: `NORMAL → LOW_VOLTAGE` (below `sleep_mv`, countdown of
`sleep_delay_min`) `→ SLEEPING → WAKE_PENDING` (recovered ≥
`wake_mv`, stable for `wake_delay_ms`) `→ reboot` via restart_tracker POWER_WAKE
(PERIODIC_WAKE for a check-in, 2026-09-07: the Status page shows which):
wake-by-reboot, not resume-in-place (every manager restarts clean).

SLEEPING = repeated **light sleep** with a 2 s timer wake; voltage is
still sampled between naps and each nap verifies the OBD chip stayed
asleep (≤6 re-sleeps, then an INTERNAL_RECOVERY reboot; a re-sleep is the
reset by command (`obd_chip_soft_reset()`; until 2026-11-12 a pulse on the reset line,
which an awake chip no longer gets: issue #1023, obd_chip's README), the chip's 1.5 s boot
when that reset was not confirmed, then `obd_chip_sleep(true)`: the
`STSLEEP0` word and the pin, since 2026-11-07). Two device fault codes come
out of that check since 2026-11-12 (dev_status_manager's store: latched
until cleared by hand; before, a RAM counter and a W line that the wake's
reboot threw away): `obd_chip_woke` when a nap finds the chip awake after an
earlier nap of the same sleep had found it asleep (its sleep pin is low: it
has no business waking), and `obd_chip_no_sleep` when six re-sleeps in a row
failed, ahead of the recovery reboot. A chip that is awake at the first nap,
before it ever slept (the entry's sleep word was refused: an app left a
monitor open), is put back without a fault. The verdicts are pure
(`sleep_manager_chip.c`, host-tested); the check and the re-sleep live in
`sleep_manager_nap.c` with the board's low-power state. Optional
periodic check-in reboot (`periodic_wakeup` + `wakeup_interval_min`),
gated below 11.9 V so a dying battery is never drained for telemetry.

Boot-loop guard (legacy parity): ≥3 unexpected resets while the
battery reads under 12.1 V → sleep instead of another crash lap.

**Critical floor (Ali, 2026-10-01; 5 min since 2026-10-06):** a battery
that reads under **11.90 V for 300 s** (`SM_CRITICAL_V`,
`SM_CRITICAL_DELAY_MS`, fixed) puts the device to sleep **whatever the
`enabled` setting says** and without waiting out a longer sleep delay;
the normal wake rules apply (wake voltage + hold, no periodic check-in
under the floor). A device booting on such a battery still comes up
normally (15 s grace) and stays reachable for the 5 min. The pure
tracker `sm_critical_eval()` (hysteresis 0.05 V) is host-tested; the
sleep bench's `critical_floor` leg and the matrix scenario of the same
name prove it with sleep disabled at 11.75 V. The delay was 120 s until
2026-10-06: that put a default device (5 min sleep delay) on an 11.6 V
supply to sleep 2 min in, in the middle of a Quick Setup, and Ali made
it 5 min, the default sleep delay. A default device under the floor now
sleeps after 5 min either way (the two deadlines tie); the floor still
acts with sleep disabled and ahead of a sleep delay longer than 5 min.

**The hold (Ali, 2026-10-06: "if the user is configuring the device and it
is about to sleep, prompt the user to extend").** `sleep_manager_hold(minutes)`
moves BOTH deadlines, the ladder's and the floor's, out to now + minutes where
that is later (pure `sm_hold_apply()`, host-tested: a hold shorter than what
is left changes nothing, only what counts moves, nothing to hold on a healthy
battery or asleep, the clock wrap). The states stay as they are, so a battery
that recovers above the wake voltage still ends the countdown. Three per
boot (`SM_HOLD_MAX`), 1 to 30 min each; a runtime knob, never saved, a
restart drops it. The policy and the tracker belong to the state task and the
request lands on the httpd task, so both are edited under one mutex
(`s_lock`, held for the evaluation of a pass, never across the entry sequence
or a nap); the status reads the hold under it too. One I line per press
(`held awake 10 min on request (1 of 3 this boot): sleeps in 600 s`). The web
UI: a Keep awake 10 min button on the countdown bar, the page's own dialog
one minute before the entry (once per deadline, visible tab only), the bar
saying "Kept awake on your request (2 of 3 holds left)" after, "10 min more"
as the button, and no button once the three are used. Decisions, Ali's:
ask at 60 s, 10 min per press, the floor may be held too (the dialog says
the battery is low), 3 per boot, Let it sleep only closes, the button on the
bar and in the dialog. Bench: the sleep bench presses three times with 30 s
of the minute left and holds the device to a minute after the last press,
the fourth refused; one press under the floor with sleep disabled.

**The countdown (2026-10-06).** The floor cuts a longer sleep delay
short, by design, and when it was 2 min a default device on an 11.6 V
supply was asleep 2 min after its sleep task armed, with "Sleep after
5 min" on the page and nothing saying why. The device now says what is
coming: the status carries
`pending` (which rule will put it to sleep first: `delay`, the sleep
delay running while the battery is under `sleep_mv`, or `critical`, the
floor) and `sleep_in_s` (the seconds to that entry, rounded up), on
`GET /api/sleep` and in the `sleep` command, and the web UI counts it
down on every page. The pure `sm_pending_eval()` picks the earlier of
the two deadlines (the floor wins a tie: the task evaluates it first;
the ladder counts only while sleep is enabled; nothing counts once
asleep) and is host-tested. The state task publishes cause and DEADLINE
as ONE word once per pass (`sm_pending_pack()`: two bits of cause, the
deadline's low 30 bits of ms), so a reader on another task never sees
half an update, and `sm_pending_unpack()` counts the seconds against the
clock at the read: the answer is exact however old the word is (the
first cut published seconds, up to a pass stale, and a page that ticks
by itself showed it as a stutter). Bench: the sleep bench holds the
countdown against the device's own entry line in every leg (within
2.5 s; measured 0.4 s), checks its pace on the console, and has a leg
for the reported case (default settings, 11.6 V: `low_voltage` with the
countdown naming the floor).

**A client's requests (Ali, 2026-12-01: "apps and Home Assistant put the
device to sleep, prevent it from sleeping, put it to sleep and wake it after
a time, and know that it is going to sleep").** Three calls, runtime only,
never saved, a restart drops all of it. The rules are pure
(`sleep_manager_policy.c`, host-tested in `test_requests.c`); who asked, the
few seconds between a sleep request and its entry and the calls themselves
are `sleep_manager_request.c`, which edits the policy under the state task's
lock (`sm_task_claim()`), as the hold does.

- **Keep awake** (`sleep_manager_keep_awake(seconds, by, poll)`, 1 s to 24 h) is a
  lease over the sleep delay: while it runs the ladder's entry waits for the
  later of the delay and the lease's end, and the countdown names that end.
  It may be asked for at any time, also on a healthy battery (the hold of
  2026-10-06 answers "nothing is counting" there), it has no count per boot,
  it ends by itself, and a new call replaces it, so its owner renews it (the
  Home Assistant integration every few minutes while its switch is on: a
  Home Assistant that goes away cannot keep a car awake for long).
  `sleep_manager_keep_awake_end()` ends it; the sleep delay is the rule again
  from that pass on, at once when it ran out meanwhile. **The critical floor
  and the boot-loop guard do not know the lease** (Ali: "low battery always
  wins"): under 11.90 V for 300 s the device sleeps all the same, and the
  countdown names the floor.
  **A lease keeps the car polled unless its owner says no** (Ali, the same
  day: "optional, on by default"; `poll`, true in the routes when left out).
  AutoPID pauses its requests under the sleep voltage so that a parked car's
  control units are not kept awake, and a device that is kept awake for its
  values (a charging session whose 12 V stays low) stayed awake and read
  nothing: measured on the bench, `paused_voltage` true and not one request
  in 20 s under a lease at 12.5 V. With `poll` the pause waits for the
  lease's end (`sleep_manager_keep_awake_polls()`, one byte the poller reads
  once a pass; AutoPID lifts only the pause that follows the sleep voltage,
  a `pause_below_mv` the user typed still holds). With `poll` false the
  device is awake and the pause stays: what a download or a look at the page
  wants. The status says which (`keep_awake_poll`), and it ends with the
  lease however that ends: its time, its owner, the floor, a sleep that was
  asked for.
- **Sleep now** (`sleep_manager_request_sleep(0, by)`): the policy goes
  straight to SLEEPING, whatever the `enabled` setting says. The entry
  begins `SM_REQUEST_GRACE_MS` (3 s) after the call, so the caller's answer
  and the last push to Home Assistant get out; until then the status says
  `pending: request`. A lease ends with it.
- **Sleep and wake after a time** (`sleep_manager_request_sleep(wake_after_s,
  by)`, 10 s to 7 days, counted from the entry): the wake is a restart with
  the new reason `timer_wake` (restart_tracker; the page's "Last wake-up"
  says so). Not while the battery reads under the critical floor: the timed
  wake waits there, as the periodic check-in does. The voltage rule still
  wakes it earlier.
- **The wake by voltage has to be armed** in a sleep that was asked for: a
  request made with the engine running, or on a charger, would wake at once
  otherwise. It is armed while the battery reads at least 0.1 V under the
  wake voltage (at the entry, or at any nap after it); from then on a rise
  above the wake voltage wakes as in any sleep. Every other sleep (the
  delay, the floor, the guard) is armed from its entry, as before.
- **Refused without a wake time while that wake is not armed** (Ali): on a
  steady supply above the wake voltage (a battery maintainer, the bench)
  nothing would wake the device but a power cut. `ESP_ERR_NOT_ALLOWED`, the
  route's 409 says "give wake_after_s". Asked again at the entry: a request
  whose battery rose in the 3 s is dropped with one W line.
- Refused too: while firmware is being written (the OBD chip's, the device's
  own image, an ECU: `ESP_ERR_NOT_FINISHED`, the entry would only wait for
  it), and asleep. A keep-awake that arrives in the 3 s before a requested
  entry is refused (`ESP_ERR_NOT_ALLOWED`, the route's "going to sleep"): it
  does not undo what somebody asked for a second ago.
- **Who asked** (`by`, 23 characters, letters, digits, space, `_ . -`; the
  rest is dropped, the text goes into a log line and into JSON as it is) is
  in the status (`keep_awake_by`, `request_by`) and on the page's bar.
- **Home Assistant is told.** `sleep_manager_status()` carries `entering`
  ("" while awake; `delay`, `critical`, `request`, `guard` or `test` once the
  entry sequence has begun). ha_webhooks puts it into every push
  (`sleep_state`, `sleep_cause`, `sleep_in_s`, `keep_awake_s`,
  `wake_after_s`) and the composition root asks for one last push first
  thing in its prepare callback (`ha_webhooks_flush()`, 7 s at most and tens
  of ms with a Home Assistant that answers), so the integration hears
  "going to sleep, by request, back in 30 min" from the device instead of
  reading it from minutes of silence. The event `sleep.entering` carries
  `cause` and `wake_after_s` for rules and MQTT.
- One I line a request, one a lease (its renewals are D lines), one when a
  lease ends or runs out. Bench: `.\test.ps1 sleepapi`.

## Entry sequence

A firmware update still running is waited for first, the OBD chip's or the
device's own image (`sm_update_wait()`, `sleep_manager_update.c`, 180 s at
most; "The OBD chip firmware update holds the same way" below) →
`sleep.entering {volts}` event (rules get one last MQTT/HTTP shot,
BEFORE radios stop) → wait for autopid idle (≤20 s, only if enabled) →
**main's prepare callback** (`main/main_sleep.c`: autopid,
data_logger, mqtt (since 2026-11-30 it says `offline` on its status
topic first and waits up to 2 s for the broker's acknowledgement, so it
must stay ahead of the radios: mqtt_manager's README), vpn, mdns, wifi,
ble, external_storage, the
composition root owns the order, so this component depends on none of
them; its own dependencies are `battery_monitor`, `obd_chip`, since
2026-11-21 `ota_manager` (a core service: is an image being received),
`dev_status_manager`, `restart_tracker` and `event_manager`) → CAN transceiver standby (GPIO38) → obd_chip_sleep(true) (since
2026-11-07 the `STSLEEP0` word to the chip first, what 4.x sent at every
sleep, then the sleep pin; the chip's README "The sleep word") → USB
power rail held low (GPIO10, open-drain + hold). Pins via Kconfig
(`WICAN_SLEEP_*_GPIO`, defaults = WiCAN Pro).

**`sleep.state` = `sleeping` comes before the sequence (2026-12-10, GitHub
issue #1128).** The ladder has always published the state and then called
the sequence. An entry the ladder does not take (a client's request, the
critical floor, the boot-loop guard) published it behind the sequence until
that day, and the sequence is where the composition root stops the data
logger: a rule that logs the state queued its row behind a stopped logger,
as the oldest row of the sleep, the first one a full queue dropped (and
since the same day the logger takes no row at all once the sequence has
stopped it: the unit does not log while it sleeps). Now those three paths
publish it first too (`state_sleeping()`), once: the status
already says `sleeping` when the ladder's own compare comes round, and a
guard that trips while the unit sleeps already (it has no test for that,
and runs the sequence a second time, as before) does not say it again. With the
logger's flush at its stop (data_logger's README, "Sleep") the row is on
the card before the unit goes down. The bench hook `sleep test`
publishes no state, as before. Proof: the firmware's stage `logsleep`, legs
L2 (a request) and L4 (the ladder).

**No battery reading across a nap (2026-12-10).** `sm_nap()` takes
`battery_monitor_adc_hold()` around `esp_light_sleep_start()`: a reading
under way on the other core at the moment a light sleep begins deadlocks
the entry in ESP-IDF 6.1 and the unit resets by the interrupt watchdog
(the cause, the proof and the limits: battery_monitor's README, "No reading
across a light sleep"). The sampler task and this task's own reading
between two naps were the two readers; the firmware's bench `sleeprules`
met the reset once, on 2026-12-10.

**The clock is settled before the first nap (2026-12-10, GitHub issue
#1127).** The sequence's last step is `clock_settle()`
(`sleep_manager_nap.c`). The wall clock of this build is a boot time + an
offset + the high-resolution timer, and the offset is read from the RTC
slow counter: once at boot, then at the end of every light sleep. That
counter runs on the chip's internal RC oscillator, and while the unit is
awake nobody reads it. The first nap of a boot therefore turned the ticks
of the whole uptime into time with the period measured at boot, and the
wall clock jumped by the oscillator's error over that uptime, with nobody
having set it: no step counted, no `time.step` event. Bench, before: 5.3 s
back after 8 minutes awake, 7.2 s back after 20 minutes (0.6 % to 1.1 %,
it follows the temperature); the report: 2 hours after 2.2 days, on the
rows a rule logged from inside the sleep. The boot after the wake put the
clock back from the RTC chip. `clock_settle()` does what ESP-IDF does
before a deep sleep and a restart (`esp_sync_timekeeping_timers()`: the
error goes into the boot time) and reads the offset again right behind it
(`esp_set_time_from_rtc()`; the first call alone leaves the clock wrong
until the first nap's end), at the top priority, so that no task of this
core reads the clock between the two. A task of the other core can: a stamp
taken there in those microseconds carries the error once (ESP-IDF has no
call that moves both values as one). Every nap after that finds a counter
read 2 s ago. No host test (two calls into ESP-IDF, no logic of its own);
the proof is the firmware's stage `sleepclock`: on a build without
`clock_settle()` the clock moved 5.08 s back at the first nap after 603 s
awake, with it the clock read the same before the sleep and inside it
(2026-12-10). The error is the oscillator's drift since the boot's own
measurement, so its size follows how the boot began: a unit that woke from
a sleep or was powered on starts cool and drifts 0.6 % to 1.1 % of its
uptime, a unit that restarts warm 0.2 % at the most. That is why the stage
sleeps once before the boot it measures.

**The board-level half on its own (2026-10-05).** The pin writes of the
entry (CAN transceiver to standby, the OBD chip's sleep pin, the USB rail off
and held) are `sleep_manager_board_down()`: public, and usable with nothing
initialised. The sleep entry calls it; so does the firmware's crash park
(`main_park.c`), which runs instead of the whole composition after three
crashes in a row and naps in light sleep on the boot task. One copy of the
sequence: a pin added to the sleep entry is added to the park. A restart
after either gives the pins back the same way (below). Bench, 13.5 V, with
the ESP32 napping: 134 mA with nothing touched, 47 mA after
`obd_chip_park()` and this call, 44 mA in sleep mode proper (which also shut
the SD card and the radios down in order).

**What a wake must give back.** A wake is a reboot, and a pad hold outlives
a reset. `sleep_manager_init()` therefore releases the rail's hold
(`usb_rail_release()`: hold off, pin reset; released, the board's pull-up
has the rail on, as after a power-on) before `usb_host_manager` starts and
drives the pin. Until 2026-10-05 nothing released it (the OBD sleep pin's
hold is released in `obd_pin_wake()`): after the first wake the rail stayed
off until the next power cycle, every USB device on the connector
unpowered, `usb vbus 1` moving nothing and `/api/usb` still saying
`vbus: true`. Bench: 89 mA awake after a wake against 165 mA after a power
cycle; the firmware's VBUS switch worth 76 mA after a power cycle and 0
after a wake. Every sleep scenario had passed over it, because a wake was
judged as "more current than asleep"; the sleep matrix now holds every wake
against the current after a power cycle (`back_to_awake()`), and that is the
check to keep green when the entry sequence gains another latched pin.

**The activity hold (2026-11-06, store and forward).** A car back home after
a drive has its engine off, so the sleep countdown runs while the Home
Assistant integration pulls the drive's rows from the SD card through
`/api/logger/export` (and while the dashboard reads its history). The
composition root hands data_logger's reader hook to
`sleep_manager_activity(seconds)`: every read that carried rows pushes both
counting deadlines out to now + 60 s where that is later, and never past
the cap the first such read of a countdown set (that read + 10 min,
`SM_ACTIVITY_CAP_MS`): a reader that never stops cannot hold a flat battery
awake for good. Pure `sm_activity_apply()` (host-tested: the push, the cap,
only what counts, the clock wrap), edited under the same lock as the hold,
the tracker reset with it once nothing counts. Not a setting, never saved,
counts against nothing (the three holds stay the person's). One I line per
countdown (the reads come every second during a backfill). Surfaces:
`activity_s` on `GET /api/sleep` (seconds left of the extension, 0 = none),
a `held awake while the log is read` line in `sleep`, the web UI's countdown
bar says "Kept awake while the log is being read" and the Power Saving page
has a note. **The OBD chip firmware update holds the same way (Ali,
2026-11-08: no sleep while the chip is updated):** the state task asks
`obd_chip_update_in_progress()` once a lap and applies the activity hold
while it is true (the Quick Setup prompt, the Maintenance card and the
console all run the same job; the flag covers the stream and the chip's
fresh bring-up after it), one I line per update; `activity_why` on the
status (`log`, `chip_update` or, since 2026-11-21, `fw_update`; "" with none) says which gave
the extension, the bar reads "Kept awake while the OBD chip firmware is
updated". The entry sequence still waits for a running job
(`SM_FW_UPDATE_WAIT_MS`), so a countdown that was already due when the
job started does not pull the chip's pin under a half-written image.
**The device's own image holds the same way since 2026-11-21 (Ali, GitHub
issue #1075: no sleep while the ESP32 or the OBD chip is updated):**
`sm_update_busy()` (`sleep_manager_update.c`, where the chip's check and
the entry's wait moved to, the 700-line rule) also asks
`ota_manager_busy()`: true while an `ota_manager` session receives an
image, whoever feeds it (the page's upload, an update job's download), and
from its last byte until the restart into it. Reproduced on the firmware
before: a countdown that ran out 14 s into an upload put the device to
sleep, `update session aborted`, and it woke later on the old image. Now
the countdown is pushed out while the session runs (`activity_why`
`fw_update`, the bar reads "Kept awake while the firmware is updated", one
I line `firmware update while a countdown runs: held awake ...`) and an
entry that begins all the same (the critical floor, the bench's forced
sleep) waits for it, bounded like the chip's (`firmware update in
progress: sleep waits for it (up to 180 s)`). Bench: `.\test.ps1
uploadconfirm` leg U5. The store-and-forward bench
(`tools/testbench/ha/ha_history_backfill_bench.py`) holds the device at
12.5 V while the integration pulls and reads the deadline move.

**An ECU being flashed holds the same way since 2026-11-27:**
`sleep_manager_set_busy_check(fn)` takes one more writer's check, asked by
`sm_update_busy()` before the chip and the image; the script engine wires
it to `script_engine_busy_reason()`, true while a run past `flash_commit()`
writes an ECU. `activity_why` is then `ecu_flash` and the log line says "ECU flash".
Unlike an update, an ECU flash holds the ladder's countdown past the
activity cap (`sm_ladder_push`): a write stopped half-way leaves a car that
does not start. The critical floor keeps the cap and the entry's 180 s
wait stays, so a battery near flat still decides in the end.

## Bench safety (meatpi 2026-07-07, mandatory)

- The state task arms only after a **15 s boot grace**: a bootloop
  still leaves a flash window.
- All sleeping is **timer-woken light sleep**: there is no state
  only an external signal can leave.
- `sleep test <secs>` (CLI) / `sleep_manager_test_sleep()` force the
  full entry sequence with a timed wake: the USB-powered bench unit
  (which never sees a "recovered" voltage) always comes back.

## Settings (`sleep_manager`, v4, reboot-to-apply)

`enabled` (**true**: shipping default ON since 2026-07-18, 5 min delay:
a parked device must not drain the car battery out of the box),
`sleep_mv` (12000–14000, 13100), `wake_mv` (12100–15000, 13200; v3,
2026-10-01), `wake_delay_ms` (100–5000, 500; v4, 2026-10-01: "wake up
after", how long the battery must stay above `wake_mv` before the wake
reboot; was a fixed 1 s; the Power Saving page shows it in seconds),
`sleep_delay_min` (1–30, 5), `periodic_wakeup` (false),
`wakeup_interval_min` (5–1440, 30), `cli` (true).

The wake voltage used to be derived (sleep + 0.1 V, legacy). Since v3 it
is the user's own number, measured on the car by Quick Setup's "Battery
and sleep" step (charging voltage with the engine running, resting
voltage after key-off) or set on the Power Saving page. The pure
`sm_resolve_thresholds()` pulls a wake value that is not at least
0.1 V above sleep up to that band (one W line at boot); `on_migrate`
gives a v1/v2 document `wake_mv = sleep_mv + 100` (`sm_migrated_wake_mv()`),
so a configured device keeps its behaviour. autopid's "pause at the sleep
voltage" resumes polling at this wake voltage (one pair rules both).

## Surfaces

- `GET /api/sleep`: `{enabled, state, voltage, sleep_v, wake_v,
  naps, pending, sleep_in_s, critical_v, critical_s, hold_s, holds_left,
  holds_max, activity_s}`. `pending` is
  `none`, `delay` (the sleep delay runs) or `critical` (the floor runs,
  with sleep disabled too); `sleep_in_s` is the seconds to that entry
  (0 with `none`, and 0 while the entry sequence runs); `critical_v` /
  `critical_s` are the floor's fixed 11.90 V and 300 s, so the UI does
  not hard-code them; `hold_s` / `holds_left` / `holds_max` are the hold
  (below). The web UI's countdown bar and its sleep-off warning read this
  route.
- `POST /api/sleep/hold {"minutes":1..30}` (no body = 10): the Keep awake
  button; answers the status after the hold, 400 out of range, 409 when
  nothing is counting or the three holds of the boot are used.
- Since 2026-12-01 ("A client's requests" above): `GET /api/sleep` also
  carries `keep_awake_s`, `keep_awake_by`, `wake_after_s`, `request_by`, and
  `pending` may be `request`.
  `POST /api/sleep/keep_awake {"seconds":1..86400,"by"?}` starts or renews
  the lease, `DELETE /api/sleep/keep_awake` ends it,
  `POST /api/sleep/now {"wake_after_s"?:10..604800,"by"?}` puts the device
  to sleep; each answers the status, 400 out of range, 409 with the reason
  otherwise (`HTTP_API.md` 6e8 in the firmware repo has the texts).
- CLI `sleep` (status, with a `sleeps in N s (...)` line while a
  countdown runs, a `held awake on request` line while a hold runs and a
  `kept awake by ...` line while a lease runs) /
  `sleep hold <min>` / `sleep keep <secs>|off` / `sleep now [secs]` /
  `sleep test <secs>`.
- Events: `sleep.entering {volts, cause, wake_after_s}` (the last two since
  2026-12-01), `sleep.state {state, volts}`.
- dev_status: sets/clears WAKE_VOLTAGE_OK continuously; AWAKE→SLEEP
  on entry.

## Footprint

Internal RAM: the state task's 4 KB stack (it calls `esp_light_sleep_start`,
which runs with the cache off: a PSRAM stack there was an interrupt-watchdog
reset at the first nap, 2026-07-07; this line read "PSRAM" until 2026-12-01)
and the FreeRTOS objects. A client's requests add about 60 bytes of state
and no task. Host tests:
`host_test/` (50 tests; sixteen of them on a client's requests,
`test_requests.c`, 2026-12-01: the lease over the sleep delay and not over
the floor, set ahead, ended, run out, replaced, across the clock wrap; the
refusal without a wake time; a requested sleep waking by voltage, waiting
for a drop when it began above the wake voltage, waking at its time, not
under the floor, seven days across the wrap; the text of who asked; two on
the busy check that holds a sleep
entry while a script writes an ECU, `test_flash_hold.c`, 2026-11-27; six
on the OBD chip through the naps,
`test_chip_watch.c`, 2026-11-12: asleep all night, awake before it ever
slept, a wake after sleeping flagged once per wake, the give-up behind six
re-sleeps; the rest: the pure ladder incl. clock wrap, the wake hold
following `wake_delay_ms`, the critical floor tracker, the v3 threshold
resolver, the v2 -> v3 and v3 -> v4 migration values, and since
2026-10-06 the countdown: nothing on a healthy battery or once asleep,
the sleep delay in whole seconds, the floor ahead of a longer delay, a
shorter delay ahead of the floor, the floor alone with sleep disabled,
both deadlines across the clock wrap, the published word read later
than it was written, across its own 30-bit wrap, and the hold on both
deadlines, on what counts only, across the wrap). Bench:
`sleep test` smoke (entry sequence + naps + POWER_WAKE reboot);
`tools/testbench/sleep/sleep_bench_test.py` (`.\test.ps1 sleep`) walks
the supply across sleep and wake, including a wake-voltage leg (a step
between sleep and wake must NOT wake the device) that also times the wake
with a 5 s hold against the default 0.5 s. The clock across the first nap:
`tools/testbench/system/sleep_clock_bench.py` (`.\test.ps1 sleepclock`,
`SLEEP CLOCK PASS`, 2026-12-10): the wall clock against the uptime before
a sleep by request and inside it, on a unit that woke from a sleep of the
stage's own and was then awake for 10 minutes.
The state's row across a sleep: the data logger's stage `logsleep`.
