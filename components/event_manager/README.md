# event_manager

The device automation engine (design: [TASK_event_manager.md](TASK_event_manager.md)):
components PUBLISH typed events and REGISTER named actions and pull
values; user RULES (settings, UI-edited) wire them together. The
manager knows no component by name: the bridge_manager ownership
inversion. Each participating component owns a `<comp>_events.c`
(the `<comp>_cli.c` shape).

```
SOURCES ──publish──▶ queue ──dispatcher──▶ match/when/cooldown ──▶ ACTIONS
                                │                                    ▲
                          RULES (settings)              ${…} templates + pull VALUES
```

## API (`include/event_manager.h`)

- `event_manager_init()` / `_start()` / `_stop()`: settings + log descriptor +
  the built-in timer source and `log.note`; start creates the dispatcher and
  worker tasks and arms the timers (`ESP_ERR_INVALID_STATE` when unconfigured).
- `event_manager_declare_source(decl)` / `_register_action(action)` /
  `_register_value(name, read)`: the three registries (static writes, any
  time after the component's own init; a name ending in `.` is a prefix).
- `event_manager_register_value_age(name, age)` (2026-12-03): the age of a
  registered value's values, for a while-rule's `fresh_s`; optional.
- `event_manager_reapply(action)` (2026-12-03): the owner of what active
  while rules set has reset it (AutoPID after new tables); the dispatcher
  runs those rules' action again on its next pass. Any task, never blocks.
- `event_manager_register_status(id, label, read)` / `event_manager_status_changed(id)` (a hint) / `event_manager_eval_when(when, &out, err, len)` (2026-12-15): status providers, see "Status providers".
- `event_manager_publish(ev)`: copy into the queue, never blocks
  (drop-oldest when full).
- `event_manager_rule_match_values(selector, key, out, max)`: a hot source's
  pre-filter (mqtt topics).
- `event_manager_stats(out)` / `event_manager_capacity(...)`: counters and
  registry occupancy (sources, actions) for the health surface.
- `event_manager_register_http()`: the `/api/events/*` routes.
- `em_action_t.undoable` (2026-09-17): the action reverses itself when run
  with `"undo":true` in `with` (a while-rule ending); `blocking` = worker lane.
- `EVENT_MANAGER_WORKER_STACK` (2026-11-16): the stack of one worker of the
  blocking lane, in bytes. The owner of a blocking action with a stack
  budget of its own checks it against this at build time
  (`_Static_assert` in `http_client_manager_events.c`).
- While the unit sleeps (2026-12-10, the section of that name below):
  `em_action_t.asleep` (what the action needs then: `EM_ASLEEP_NO`, the
  default, `_LOCAL`, `_NET`, `_CAR`) and `em_action_t.output()` (where its
  output stands: `EM_OUT_READY`, `_WAIT`, `_OFF`; NULL = always ready);
  `event_manager_set_mode(mode, car)` (the sleep manager says awake, asleep
  or short wake, and whether the wake was granted for the car),
  `event_manager_set_wake_hook(fn)` (how a kept action asks for a wake),
  `event_manager_asleep_busy()` (asleep, the dispatcher has work: the sleep
  task waits a moment before the next nap),
  `event_manager_deferred_pending()` (a kept action still waits for its
  attempt: a short wake stays up for it; true before the engine has
  started as well, when the store that came through the restart holds
  entries, so the sleep manager's first look after a wake is not too
  early) and `event_manager_before_restart()` (the sleep manager calls it
  right before a wake's restart: it takes the store's lock, for 200 ms at
  most, and keeps it, so the restart never falls into a change of the
  store).

## Dependencies

`PRIV_REQUIRES settings_manager log_manager esp_timer esp_mm
http_server_manager` (`esp_mm` since 2026-12-10: the store of kept actions
is synced out to PSRAM after every change);
`REQUIRES espressif__cjson` (the public header exposes cJSON). Init after
log_manager and settings_manager, before any component that declares or
publishes (declares are static writes, so order among publishers is free);
start after the settings boot pass. Publishers/registrants: autopid,
battery_monitor, imu_manager, dev_status_manager, mqtt_manager, rtc_manager,
led_manager, http_client_manager, obd_chip, uds_manager, script_engine,
data_logger, wifi_manager (2026-09-17). Nothing below this component
depends on it.

## Memory footprint (estimated 2026-09-17, sizes from the structs)

- PSRAM static: event queue 32 x 432 B = 13.8 KB, job queue 8 x ~450 B =
  3.6 KB, per-rule runtime state 16 x ~710 B = 11.4 KB (grew with `last_ev`
  for the live re-check), registries (32 sources, 24 actions, 24 values)
  ~2 KB, event ring 32 entries ~14 KB, the 2 KB render buffer, the settings
  probe table 16 x ~600 B = 9.6 KB.
- Task stacks (PSRAM): dispatcher 8 KB, 2 workers x 16 KB
  (`EVENT_MANAGER_WORKER_STACK`; 4 KB each until 2026-11-16).
  **Measured 2026-11-16** on a worker (WiCAN PRO, IDF 6.1, the stack's
  high-water mark): idle 1,116 B used; a plain `http.post` 2,700 B; an
  `https://` post 4,268 to 4,300 B with an RSA chain and 4,476 B with an
  ECDSA chain (three hosts, the same figure), which leaves 11,908 B. The
  4 KB stack was 172 to 380 B short of every https post: the first one
  overflowed it and reset the device (GitHub issue 1067, `A stack overflow
  in task em_worker`). Dispatcher: 3,004 B used after the same run.
- Internal RAM: queue/task control blocks only (~1 KB). Heap: the rendered
  `with` cJSON per fired action (transient).
- PSRAM `.noinit` (2026-12-10): the store of actions kept for a wake,
  8 entries of about 1.3 KB (a rendered `with` of up to 767 characters and
  the trigger's fields) behind the standard's envelope (the 64-byte guard,
  magic, version, size, CRC): 10.5 KB (0x2910 in the map). Its lock is one
  static mutex (internal, about 80 bytes).

## Rules (settings `event_manager`, reboot-to-apply)

```json
{ "enabled": true,
  "timers": [{"name": "beat", "period_s": 15}],
  "rules": [
    {"name": "high_rpm", "on": "autopid.param", "match": {"param": "rpm"},
     "when": [{"key": "value", "op": ">", "val": 3000}],
     "do": "mqtt.publish",
     "with": {"topic": "~/alerts", "payload": "{\"rpm\":${value}}"},
     "cooldown_ms": 60000}
  ]}
```

`on` = `source.event` (must exist in the registry); `match` = typed
equality pre-filter; `when` = AND-ed conditions
(`== != > >= < <= changed contains`; OR = write a second rule). A
condition names EITHER a field of the trigger (`key`) OR a **live
value** (`"value":"${autopid.SOC}"`, any registered pull value,
rendered when the rule fires: numbers compare as numbers, `true`/
`false` as booleans, the rest as strings; an unresolved value never
holds), so "CHARGING is 1 and SOC is above 20" is one rule
(2026-09-17, the Rules Builder). `"undo":true` makes a **while**
rule: the action runs when the conditions come true and runs again
with `"undo":true` in `with` when they stop holding, on the next
trigger event, or on the dispatcher's 1 s re-check of the live-value
conditions (the trigger may stay silent while SOC drifts). Only
actions declared `undoable` accept it (validation rejects the rest):
`autopid.group` restores the group's configured enable + rate,
`led.indicate` clears. A while rule's action carries `"hold": true`
when it is applied (2026-12-03), so an action can count the rules that
hold it: `autopid.group` restores a group's configured state only when
the LAST while rule holding it lets go. Two while rules on one group are
an OR (until then the first undo switched the group back while the other
still held). `event_manager_reapply(action)` (2026-12-03): an owner that
reset what its active while rules set (new AutoPID tables put every group
back to its configured state) has the dispatcher run their action again
on its next 1 s pass, except a rule that already ran its action since the
request (2026-12-03: its hold would count twice). A rule's own `hold` or
`undo` key in `with` is dropped: only the engine sets them. `undo_in_s`
never reports below 0.
**`hold_s` and `fresh_s`** (2026-12-03, GitHub issue #1048: a group
polled only while the car says so is a while-rule on `autopid.group`,
the single place for such triggers). `hold_s` (0 to 86400, while rules
only): the undo waits this long after the conditions stop holding, and
does not come when they hold again meanwhile; the 1 s re-check ends a
hold that runs out between events. `fresh_s` (0 to 86400, with a live
value only): a live value older than this does not hold (a bus gone
quiet leaves its last "on" behind). Its age comes from the provider's
age reader (`event_manager_register_value_age()`: AutoPID's values have
one); a provider without one counts as fresh. Both whole seconds, 0 =
none; a plain rule with `hold_s`, or `fresh_s` without a live value, is
refused (`rules[0]: hold_s needs undo (a while rule)`). `GET
/api/events/rules` gives `undo_in_s` while a hold runs (else -1).
`fresh_s` on a value whose provider gives no age (`battery.voltage`,
`wifi.*`, `time.*`) is accepted and does nothing.

**Let go for an old value, and back (2026-12-11).** A value is announced
when it changes (`autopid.param`). A rule undone because its value got
OLD saw no event when the value came back as it was, and stayed off until
the value took another number, the tables were applied again or the unit
restarted: the very rule the issue prescribes (trigger `autopid.param`,
`fresh_s`) lost its group for good the first time the bus was quiet with
the car's "on" as its last word. The pass between events now takes such
a rule up again (`em_rule_rearm()`, pure): undone by `em_rule_recheck()`
with every live condition holding but for a value's age, it is applied
again when the conditions hold on young values (with the cooldown
counted as for an event). A value that comes back and fails ends the wait:
from there the rule's own events decide, as after any undo. A rule undone
because its value said so is not touched between events.

**An event's "no" and the live values (2026-12-11).** For a rule whose
conditions are all live values (none on the trigger's own field, none
`changed`), an event that found them failing no longer stands until the
next event: the live values are judged at every pass. One announcement of
a value that was good again a moment later (the next one lost to
`min_event_interval_ms`) ended the rule after its hold although the value
was good the whole time. A rule with a condition on the trigger's field
keeps the event's verdict, as before: nothing else can judge it.

**The pass between events** is `event_manager_recheck.c` (out of
`event_manager.c` 2026-12-11, 700-line rule). It runs only while the unit
is awake, and takes a request to apply again only then (taking it consumes
it): the reapply merged in front of that gate.
For an undo rule put the trigger's state (`connected`, `edge`) in
`when`, not `match`: a `match` mismatch is silently skipped, so the
opposite event would never reach the undo. Per-rule counters (`fired`,
`last_fired_age_s`, `active`) come from `GET /api/events/rules`.
`do`+`with` = one action, `${key}` templates resolve event values,
builtins (`ts`/`source`/`name`) and pull values (`${autopid.data}`,
`${autopid.<param>}`); `cooldown_ms` rate-limits. `changed` is
per-boot. Validation is strict at PUT time (registries populated);
timers publish `timer.tick {timer}` on esp_timer (64-bit µs: no
32-bit tick types anywhere here). `"asleep": true` and `"wake_car": true`
(2026-12-10): the next section. Both are optional and false when left out,
so a stored document reads as before and the settings version stays 1 (as
with `undo` and the live-value conditions of 2026-09-17).

## While the unit sleeps (Ali, 2026-12-10)

Until that day every rule fired while the unit slept, whenever an event
reached the dispatcher between two naps, and its action ran into outputs
that were off (the reports: GitHub issues #1126 to #1128; a rule that logged
the sleep state filled the logger's queue all night). Ali's decision: a rule
runs asleep only when its user says so, per rule, off by default, with a
warning at the switch, and a rule that reaches the car needs a second switch.

- **Two keys of a rule.** `asleep`: the rule also runs while the unit
  sleeps. `wake_car`: its action may wake the car. A rule without `asleep`
  does not fire at all while the unit sleeps or is up for a short wake (its
  `changed` and cooldown state are not touched either, and the 1 s re-check
  of live conditions does not run then: a while-rule is neither armed nor
  undone by a sleeping unit).
- **Every action says what it needs asleep** (`em_action_t.asleep`; the
  route `GET /api/events/actions` gives it as `asleep`: `no`, `local`,
  `net`, `car`, and the rule editor offers its switches from that):

  | Class | Actions | Asleep |
  |---|---|---|
  | `no` (the default) | `autopid.group`, `led.indicate`, `led.clear` and every action that does not say otherwise | never runs; a rule with `asleep` on such an action is refused at PUT time |
  | `local` | `log.note`, `logger.write` | runs between two naps, nothing is woken (the logger takes such a row past its closed intake: data_logger's README, "Sleep") |
  | `net` | `mqtt.publish`, `http.post` | cannot run: the action is KEPT and the unit is asked for a short wake to send it |
  | `car` | `obd.request`, `uds.request`, `can.send`, `script.run` | as `net`, and the wake is for the car; refused at PUT time without `wake_car` (and `wake_car` on any other class, or without `asleep`) |

- **Kept for a wake.** The action's rendered `with` (the values of the
  moment it fired) and its trigger go into a store of 8 entries in PSRAM
  `.noinit` (a wake is a restart). One entry a rule: a rule that fires again
  before its wake replaces its own entry, the newest wins. A ninth rule
  evicts the oldest entry. A `with` over 767 characters is not kept, and
  neither is an action whose output is not set up at all (`output()` =
  `EM_OUT_OFF`: `mqtt.publish` with MQTT switched off): one W line per rule
  and boot says which and why, and no wake is asked on its account. The
  store is checked at boot (magic, version, size, CRC): a record of this
  layout that fails its check is dropped with one W line, another build's
  record silently.
- **The wake** is the sleep manager's short wake (its README): the first of
  a sleep at once, the next ones `wake_gap_min` apart, nothing at or under
  the battery protection's level, nothing for the car under `car_wake_mv`.
  The car and the network are asked for apart (one ask each, the car's
  first): a wake refused for the car gives up the actions for the car
  alone, one refused for the network leaves its actions in the store for
  any later wake.
- **After the wake** (mode `short_wake`) the dispatcher runs each kept
  action once its output is ready (`EM_OUT_WAIT`: the broker is not
  connected yet, the OBD chip has not come up: asked again every pass),
  one attempt per boot; the short
  wake stays up while `event_manager_deferred_pending()` says so, within its
  45 s. An action for the car runs only in a short wake that was granted
  for the car, and is given up in any other wake (the car is awake by
  itself then, or the battery forbade it). What a short wake did not
  deliver asks for the next wake, `EM_DEFER_ASKS_MAX` (3) wakes at most a
  RULE: a firing that replaces the rule's entry inherits the wakes already
  asked, so a rule that fires again in every wake does not get a wake every
  `wake_gap_min` all night. After that, and after a normal wake that could
  not deliver it, the entry waits for any later wake, where it is tried
  once a minute, `EM_DEFER_TRIES_MAX` (6) runs at most in all (the try is
  counted before the run, so a run that resets the unit counts too); then
  it is given up with one W line.
- **What a kept action still belongs to.** Before a kept action runs, its
  rule is looked up again: a rule that is gone, disabled, without `asleep`
  or with another action by now gives the entry up (the user changed their
  mind while it waited). The result of a run is matched to its entry by a
  ticket (the entry's sequence number and slot), so an answer that comes
  back after the slot was given to another rule takes nothing away, and the
  trigger's fields a run reads are a copy of its own.
- **In a short wake** only rules with `asleep` fire as well (the unit is up
  to send, not to run its day): a `net` action whose output is ready runs
  directly, a `car` action in a wake granted for the car too, which is how
  a second rule on `obd.response` reports what the first one read.
- **Once a minute.** Asleep a rule fires at most once per
  `EM_ASLEEP_GAP_MS` (60 s) whatever its cooldown says: an event source
  that chatters cannot keep the unit from napping. The minute is counted
  per boot (a rule's state is RAM) and a short wake is a restart: the
  first firing after one may follow the last one before it sooner.
- **The action is told**: the engine adds `"asleep": true` to the rendered
  `with` of an action that runs or is kept on account of a sleeping unit
  (the rule's own `with` cannot set it).
- Counters on `GET /api/events/log` (`stats`): `mode` (`awake`, `asleep`,
  `short_wake`), `asleep_rules`, `kept_now`, `kept`, `kept_sent`,
  `kept_dropped`; `GET /api/events/rules` carries `asleep` and `wake_car`
  per rule. Logging: one I line at the entry when a rule may run asleep or
  an action waits, one I line per kept action that is run after a wake; the
  rest is D.
- The decisions are pure (`event_manager_defer.c`: the validation, the gate
  `em_asleep_gate()`, the store) and host-tested (`test_asleep.c`); the
  target half is `event_manager_asleep.c`. Bench: the firmware's stage
  `sleeprules`.

## v1 sources / actions / values

| Owner | Events | Actions / values |
|---|---|---|
| event_manager | `timer.tick {timer}` | `log.note {message}` |
| mqtt_manager | `mqtt.rx {topic, payload≤47ch}`: topics AUTO-derived from enabled rules' `match.topic` at start (hot-source pre-filter) | `mqtt.publish {topic, payload, qos, retain}` (async path; `~/x` = prefix-relative) |
| autopid | `autopid.param {param,value,unit,group}` (ON CHANGE + `min_event_interval_ms`), `autopid.pid_failed {pid,streak}`, `autopid.scan_done {found}` | action `autopid.group {group,enabled[,period_ms]}` (§5b context switching: EPHEMERAL, reboot restores config defaults; **undoable**: `undo:true` = `autopid_group_restore()`); action `can.send {bus, id, data, ext?, wake?, bus_kbps?}` or `{bus, frames[]}` (2026-11-21, issue #1072: a raw frame on a bus of the OBD connector, `obd` / `ms` / `sw` / `ch` through the OBD chip, `can` = WiCAN's own controller; blocking → worker pool; not sent while a diagnostic tool holds the bus; the autopid README, "can.send"); values `${autopid.data}` (legacy JSON snapshot) + `${autopid.<param>}` |
| wifi_manager | `wifi.sta {connected, ssid}` on every STA link-up (got IP) and real drop (2026-09-17; failed attempts stay quiet) | values `${wifi.ssid}` ("" when down), `${wifi.connected}` (`true`/`false`) |
| status providers (2026-12-15) | `status.changed {id, ready}`: ONE event for every provider that registered with `event_manager_register_status`, published on a real edge only (the section below) | values `${status.<id>}` (`true`/`false`), one per provider; `GET /api/events/status` lists them |
| battery_monitor | `battery.threshold {edge, volts}` (12.0 V down / 12.5 V up, 5 s hold; initial state delivered at boot) | value `${battery.voltage}` |
| sleep_manager | `sleep.entering {volts, cause, wake_after_s}`, `sleep.state {state, volts}`; since 2026-12-10 `battery.low {volts, level}` (the low-battery warning of Power Saving, once per fall) and `battery.protect {volts}` (the battery protection acted), both also while the unit sleeps | - |
| imu_manager | `imu.motion {state}` (active\|stationary), `imu.bump {axes}` | - |
| dev_status_manager | `status.bit {bit, set}` on EVERY bit change (sta_connected, ble_connected, mqtt_connected, motion, time_synced, …): context rules for free | - |
| rtc_manager | - | values `${time.iso}` (ISO8601 UTC) + `${time.epoch}` |
| led_manager | - | `led.indicate {r,g,b,mode}` (**undoable**: undo = clear) / `led.clear` (the ALERT slot only) |
| http_client_manager | - | `http.post {url, body, content_type?}` (no retries; errors counted; blocking → worker pool) |
| obd_chip | `obd.response {cmd, response≤47ch}` (published by the action) | `obd.request {cmd}`: chain a rule on obd.response to deliver the answer (blocking → worker pool) |
| uds_manager | `uds.response {ok, nrc, len, data≤15B, req}` (published by the action) | `uds.request {tx, rx, req, ext?}`: outcome-only; full payloads via a script's `uds()` binding (blocking → worker pool) |

**Default rules** (schema default; they REPLACED `main_events.c`):
`imu.bump` / `imu.motion` / `battery.threshold` → `mqtt.publish
~/events` with the legacy-glue payload shapes (`{"event":"bump",…}`,
`motion_active|stationary`, `battery_below|above` + `${time.iso}`).

Still planned (TASK §5): ble.client
sources (status.bit covers the connected-bit cases today), the
`time.at` calendar source, a dedicated target app.

## Status providers: any state of the device as a condition (2026-12-15)

A component registers a yes/no state of its own at init,
`event_manager_register_status(id, label, read)` (`id` 1..15 of `[a-z0-9_]`,
`label` for the UI, `read` a cheap getter that never blocks), and calls
`event_manager_status_changed(id)` on every edge: a HINT, nothing more (since
2026-12-15, see "The registry poll"). The core names none of
them, so an add-on component appears when it is built in and not otherwise.
What the rules and scripts get:

- the pull value `${status.<id>}` (`true`/`false`) in a rule's `when` and in
  templates;
- the event `status.changed {id, ready}`: ONE rule triggers on every provider,
  e.g. `{"on":"status.changed","do":"script.run","with":{"name":"led_status"}}`;
- `GET /api/events/status`: `[{"id","label","ready"}]`, for the condition picker;
- `event_manager_eval_when(when, &out, err, len)`: a rule's `when` array judged
  on its own against the values right now (for a caller that is not a rule: the
  LED's status table). A condition on a trigger field never holds there. About
  3 KB of stack.

16 providers fit (`EM_STATUS_MAX`, no heap; registering an id twice is
`ESP_ERR_INVALID_STATE`). The source `status.changed` and the `status.` value
prefix are declared by `event_manager_init` (the registries are not locked, so a
lazy declare from the first reporting task would race). The source registry holds
40 entries since then (32 before; 30 are in use with `status.changed`, and an
add-on may declare its own sources).

Providers (id, label, owner, where it is hooked):

| id | label | owner | getter, edge |
|---|---|---|---|
| `wifi` | Wi-Fi connected | wifi_manager | `wm_events_sta()` |
| `vpn` | VPN connected | vpn_manager | `vpn_events_state()` |
| `usb` | USB device connected | usb_host_manager | `uhm_events_device()` (host up/down) |
| `usb_gps` | USB GPS receiver connected | usb_acm_cli | bound and streaming NMEA; attach, detach, first sentence |
| `gps_fix` | GPS position available | usb_acm_cli | `usb_acm_cli_gps_get()` (the `gps_sources` order); the edge is the USB fix cache's writer (a link or car fix that comes or goes shows in the value; the event follows the next USB change) |
| `link` | ESPNetLink dongle connected | espnetlink_link | the uplink is the dongle's AP or USB link; `espnl_status_uplink()` |
| `mqtt` | MQTT broker connected | mqtt_manager | `mm_events_connection()` writes the connection flag |
| `ble` | Bluetooth client connected | ble_manager | `ble_manager_is_connected()`; `blm_core_on_connect/disconnect` |

**The registry poll: one writer (2026-12-15).** Once a second, in the dispatcher's
own pass (`event_manager_recheck.c`, only while the unit is awake), every provider
is read and one whose reading differs from the last one announced publishes
`status.changed`. That is the ONLY place that reads, compares and publishes. It
makes the edge reliable for a provider with no change callback (a GPS fix that
ages out, one that comes from a link or the car) and gives a defined state after
boot: a provider that is on at boot announces it once, so "edges announced once"
holds: one last value per provider, one task that touches it.
`event_manager_status_changed(id)` only sets an atomic "dirty" hint (an unknown id
is ignored) and returns: it never reads, exchanges or publishes. The hint makes
the dispatcher run the pass at its next wake, which is within 0.5 s (its queue
wait), instead of at the next whole second; no extra task, no notify. Why this
shape: the first version let the provider's call and the poll share the last
value (a read and an exchange are separate steps: a stale edge could be
published) and built three events of about 390 bytes on the caller's stack, which
is the Wi-Fi system-event task (4.6 KB) or the NimBLE host task (4 KB). A publish
that fails (the dispatcher stopped, the unit asleep) puts the old last value back
(`em_status_unobserve`): the next pass announces the edge, it is not lost. A hint
left while the unit sleeps is dropped; the first pass awake still finds the edge,
because the last value did not move. `event_manager_set_status_observer(fn)`
registers one function that is told after each announced edge, from the
dispatcher's pass (it must only wake something: the LED's status table uses it to
look again at once). The table of providers is in PSRAM (`EXT_RAM_BSS_ATTR`).

### An add-on registers its own status

A component that is not part of the core (an extension, a board add-on) does
the same at its own init and nothing else changes: the id shows in
`GET /api/events/status`, in the rule editor's pickers and in the LED's status
table, and `${status.<id>}` works in every `when`.

```c
static bool radio_ready(void) { return s_session_up; }   /* cheap, no I/O */

void my_addon_init(void)
{
    (void)event_manager_register_status("radio", "Radio ready", radio_ready);
}

/* wherever the state may have flipped (any task, never blocks): a hint */
event_manager_status_changed("radio");
```

The hint is optional: without it the once-a-second pass still finds the edge.
The getter must be safe to call from the dispatcher task at any time.

## Behavior notes

- Publish NEVER blocks: queue depth 32, full = drop-oldest + counter.
- Two action lanes, chosen per-action by `em_action_t.blocking`:
  - **inline** (`blocking=false`, the default): runs on the dispatcher
    task (8 KB PSRAM). Fast, non-network actions: `log.note`,
    `mqtt.publish` (already async), `led.*`, `autopid.group`.
  - **worker pool** (`blocking=true`): a SLOW network/bus round-trip
    (`http.post`, `obd.request`, `uds.request`, `can.send`) is handed to a bounded
    pool (`EM_WORKERS=2` tasks, 16 KB PSRAM each) via a depth-8 job queue,
    so one 8 s HTTP+TLS post can't stall tick processing. The workers'
    stack carries whatever the action needs of its caller: the TLS
    handshake of an `https://` post runs there (see Memory footprint for
    the measured use; a new blocking action states its budget against
    `EVENT_MANAGER_WORKER_STACK` the way `http.post` does). The queue is
    drop-OLDEST when full (`stats.blocking_dropped` counts the drops);
    the rendered `with` cJSON ownership transfers dispatcher→worker.
    `run()` on a blocking action MUST NOT touch flash (PSRAM-stack task,
    §2 corollary): all v1 blocking actions are network/bus only.
- No flash access, no retries on any lane: errors are counted
  (`stats.action_errors`), not retried. Boot-window publishes before
  the broker connects count there by design.
- Legacy destination parity is RULES, not code: the cycle-MQTT
  publish = `on timer.tick → mqtt.publish {payload:"${autopid.data}"}`
  (bench-verified).

## HTTP (see `components/HTTP_API.md`)

`GET /api/events/sources|actions|values`: the UI's rule-editor
vocabulary (zero hardcoded dropdowns; actions carry `undoable`).
`GET /api/events/log`: stats + the last 32 events with which rules fired
(the rule-debugging view). `GET /api/events/rules`: per-rule runtime
(`fired`, `last_fired_age_s`, `active`, `undo`, `enabled`).

## Files

| File | Role |
|---|---|
| `event_manager.c` | queue, dispatcher, rules+settings, timers, lifecycle |
| `event_manager_registry.c` | source/action/value registries, kv constructors, the log ring, JSON builders |
| `event_manager_rules.c` | PURE parse (incl. live-value conditions, `undo`) + the undo-vs-action check (host-tested) |
| `event_manager_eval.c` | PURE evaluation: match, when over trigger fields + live values, the while-rule step + live re-check, a rule let go for an old value taken up again, cooldown (host-tested) |
| `event_manager_recheck.c` | the dispatcher's pass between events: a request to apply again, the undo of an active while rule, a rule taken up again (the decisions are `event_manager_eval.c`'s) |
| `event_manager_template.c` | PURE `${key}` substitution (host-tested) |
| `event_manager_status_core.c` | PURE, 2026-12-15: the table of status providers (id, label, reader, the last value announced), the `status.changed` event shape, `em_status_observe()` / `em_status_unobserve()` (the edge logic of the poll and the retry after a failed publish) and the dirty hint, host-tested |
| `event_manager_status.c` | the glue: the `status.changed` source and the `status.` prefix, `event_manager_register_status`, `_status_changed`, the hint, the once-a-second poll (the only announcer), the observer, the JSON of `GET /api/events/status`, `event_manager_eval_when` |
| `event_manager_whenx.c` | PURE, 2026-12-15: a `when` array judged alone through a resolver (host-tested) |
| `event_manager_http.c` | the five routes |
| `event_manager_defer.c` | PURE, 2026-12-10: `asleep` / `wake_car` against the action's class, the gate (run, keep, skip, drop), the store of kept actions (host-tested) |
| `event_manager_asleep.c` | the mode, the store in PSRAM `.noinit`, keeping an action and running it after a wake |
| `event_manager_settings.c` | the settings descriptor, validation at PUT time, the rule table |

## Tests

- Host (`host_test/`, `.\test.ps1 host event_manager`): parse happy/reject,
  script sugar, match/ops, contains, `changed`, cooldown, templates, live-value
  conditions (parse + evaluation + kinds), the while-rule step and re-check,
  the undo validation, and 12 SCENARIOS replaying rule combinations through
  `em_rule_decide()` (the engine's whole per-event decision): a WiFi
  while-rule over connect/repeat/drop/other-network, live-value drift undone
  by the re-check (and no re-arm without a trigger), a plain and a while
  rule on one trigger, `match` isolating other parameters, the state-in-
  match trap, cooldown gating the arming but never the undo, two while-rules
  arming/undoing independently, a disabled rule, a timer with a live epoch
  deadline, `changed` + cooldown, mixed key/live/string conditions, and the
  action template reading live values: 28 tests. Since 2026-12-10 twelve
  more on rules while the unit sleeps (`test_asleep.c`): the two keys
  default off, `asleep` and `wake_car` against the action's class, the
  floor of 60 s under a rule's cooldown, the gate in every mode (run, keep,
  skip, drop), the store's envelope (a cold start, another size, a broken
  CRC), a kept action with its trigger's fields, one entry a rule, a full
  store giving up the oldest, the three wakes a rule may ask for (also one
  that fires again at every wake), a refusal by class (the car's actions
  given up, the network's parked), the six tries and the tickets: 40 tests.
  Since 2026-12-03 a while rule's `hold_s` and `fresh_s` (`test_hold.c`,
  components pull request 21: the parse and its refusals, a hold on a
  trigger field started, cancelled by a holding event, ended by the
  re-check and by a later event, `hold_s` 0 as before; on a live value
  ageing out while active, no `hold_s` with a value ageing out past
  `fresh_s` (undo at once), a provider without an age), and since
  2026-12-11 the rule of GitHub issue #1048 with the trigger it
  prescribes (`autopid.param`, announced on a change only): let go for
  an old value it takes hold again when the value is back as it was,
  waits while the value stays old, gives the wait up when the value is
  back with another number, respects the cooldown, and is not taken up
  between events after an undo its value asked for; and one event's
  "no" does not outlive a live value that is good again, while a
  condition on the trigger's own field or `changed` keeps it: 47 tests.
  Since 2026-12-15 the status providers (`test_status.c`): registering, every
  refusal (a bad id, an empty or long label, no reader, a duplicate id), the
  full table of 16, the `status.changed` event's exact shape, and a `when`
  array judged alone over `${status.<id>}` values (both conditions, the empty
  array, an unknown value, a trigger field, a bad operator, and the sentence for
  a non-array). Since 2026-12-15 the poll's edge logic, one reader
  (`em_status_observe`): the index of an id, a provider that is off at boot says
  nothing and one that is on says it once, both directions are edges and a
  repeat is none, the bounds (an index below 0 or past the table, no output
  pointer) and a rebuilt table starting from "off" again; a failed publish
  (`em_status_unobserve`) found again at the next pass, once, for a rising and a
  falling edge, an unknown index ignored; the dirty hint (set by any task, taken
  once, a peek keeps it, a reset clears it): 56 tests.
- Bench (`.\test.ps1 sleeprules`, `tools/testbench/sleep/sleep_rules_bench.py`,
  `SLEEP RULES PASS`, 2026-12-10): rules with `asleep` on a unit that
  sleeps: a row logged and a console line with nothing woken, a publish
  kept and sent by a short wake (the first at once, the next after the gap,
  the newest firing), the battery protection's rule as the one wake under
  the floor, a request to the OBD chip with `wake_car` and its answer
  reported by a second rule, no wake for the car on a low battery, and the
  four PUTs the validation refuses. See the firmware repo's
  `testing/sleeprules.md`.
- Bench (`tools/testbench/rules_bench.py`, composed firmware): the registry
  surfaces, a `wifi.sta` while-rule firing at boot and overriding a group's
  rate, a timer rule with a live `${time.epoch}` condition undone by the 1 s
  re-check; restores the device's rules.
- Bench (`.\test.ps1 rulepost`, `tools/testbench/system/rule_http_post_bench.py`,
  `RULE POST PASS`, 2026-11-16): `http.post` rules fired by one MQTT message
  each, to a plain receiver and to two public `https://` hosts (an ECDSA and
  an RSA chain), then two https posts at once so that each worker runs a
  handshake; no restart, each worker keeps 4 KB of stack. On an image with
  the 4 KB workers the stage fails at its first https post and names the
  crash. See the firmware repo's `testing/rulepost.md`.
