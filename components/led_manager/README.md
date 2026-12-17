# led_manager: RGB status LED owner + indication arbitration (service)

Owns the AW2023 3-channel LED controller (I2C 0x45 on `i2c_bus`) and the
ARBITRATION over it: the LED is one shared resource many components want,
so clients set an INDICATION at a fixed priority instead of poking colors.
Highest occupied priority owns the LED; clearing falls back to the next
one down; the IDLE indication (settings, default solid blue) can't be
vacated, so the LED is never undefined.

The designed-for case (meatpi 2026-07-04): idle = solid blue; during an
OTA update the session sets **fast-blinking red at PRIO_CRITICAL** (via
main's `ota_manager_set_event_cb` glue): anything lower set meanwhile is
stored, not shown, and reappears when the update ends.

## API

| Call | Behavior |
|---|---|
| `led_manager_init()` | Settings + log descriptors. No bus traffic. |
| `led_manager_start()` | AW2023 bring-up, shows the idle indication. `ESP_ERR_INVALID_STATE` when unconfigured. |
| `led_manager_stop()` | LED off; the arbitration table survives. |
| `led_manager_set(prio, state)` | Set/replace the indication at `prio` (`{mode: off/solid/blink_slow/blink_fast/breathe, r,g,b}`). |
| `led_manager_boot_color(r,g,b)` | Pre-settings direct color: brings the chip up if needed (safe mode, the boot-button feedback). |
| `led_manager_boot_breathe(r,g,b)` | The same path, breathing, for a caller that sleeps right after and never applies again (the firmware's crash park breathes red). Returns `ESP_OK` only when the pattern-mode bit of every lit channel read back set (three tries). |
| `led_manager_clear(prio)` | Release; next lower occupied indication shows. |
| `led_manager_active(*prio, *state)` | What's showing (status/tests). |

Priorities: `IDLE < STATUS < ALERT < CRITICAL`, small and semantic; a new
use case picks by urgency, no registration needed.

## Decided semantics

- **`led.indicate` is undoable (2026-09-17)**: a rule with `undo:true` runs
  the action again with `"undo":true` when its conditions stop holding, and
  the handler clears the ALERT slot (`led_manager_clear`): "blink while the
  battery is low" is one rule.

- Blink is the AW2023's **hardware pattern engine** (T1..T4 timers): zero
  CPU after the register writes. Fast ≈ 130 ms on/off, slow ≈ 510 ms.
- **Breathe (2026-10-05)** is the same engine with its ramps on: 1.04 s up,
  0.13 s on, 1.04 s down, 2.1 s dark (time codes 6 / 1 / 6 / 8), about one
  breath every 4.3 s. The chip runs it by itself, so it goes on while the
  ESP32 is in light sleep: the crash park (firmware `main_park.c`) breathes
  red through it. A mode like the others: `led_manager_set`, `PUT /api/led`
  (`"mode":"breathe"`), the `led.indicate` rule action.
- A mixed color blinks as one: the same pattern timing is written to every
  lit channel.
- `enabled=false` in settings → start() succeeds but stays dark; set/clear
  still book-keep (so enabling later shows the right state after reboot).
- All calls serialize on one mutex: the multi-register updates must be
  atomic (the i2c_master driver only locks single transactions).

## Settings (`"led_manager"`, version 1, field table)

`cli` (bool, default true): register this component's console command(s) with cmdline_manager on the settings boot apply (reboot-to-apply). Ownership: the component registers its own commands, main wires nothing (2026-07-05).

`enabled` (bool, true) · `idle_mode` (off|solid|blink_slow, solid) ·
`idle_r`/`idle_g`/`idle_b` (0..255, default 0,204,255: brand cyan,
the startup color; meatpi 2026-07-19. Was 0,0,60 dim blue).

`brightness` (integer percent 1..100, default 100, 2026-12-16): one global
brightness for every layer (idle, status table, notice, alert, critical and the
firmware update). It is applied at the single output stage, `lm_aw2023_apply`,
to each of r, g, b: `out = (c * brightness + 50) / 100`, but a lit channel never
rounds down to 0 (at least 1); 0 stays 0 and 100 changes nothing. Like the other
settings it is reboot-to-apply. The schema refuses a value outside 1..100
(`brightness: below minimum 1` / `above maximum 100`) and `on_validate` backs it
up with `brightness must be 1..100 (percent)`. Set on the **Status LED** page.
`GET /api/led` carries `"brightness": N` and still reports the layer's UNscaled
r, g, b (what the layer asked for, not what the chip shows).

## Status table (2026-12-15)

The LED shows the state of the device without a rule or a script: an ordered
table of rows, the first one whose condition holds is set at the **STATUS**
priority (`led_manager_status.c`, the pure part in `led_manager_status_core.c`).
The conditions are the status providers of event_manager
(`event_manager_register_status`: `status.wifi`, `status.vpn`, `status.usb`,
`status.mqtt` and so on; an add-on that registers its own status appears when
it is built in).

Settings (reboot-to-apply, like every setting; no version bump, the manager
fills the two new keys with their defaults):

- `status_enabled` (bool, **false**, opt-in): the table is looked at. Off (the
  default): no pass runs, the idle colour shows, as before the table existed.
  Why off: the default table ends in an always-true "Offline" row, so with the
  table on the STATUS layer is always occupied: `idle_r/g/b` would never show
  again and an AP-only or Bluetooth-only unit would blink red for ever after an
  upgrade. Turning it on is one switch (Status LED page), and the four rows are
  already there.
- `status` (array, at most 8 rows, in this order): `{name (1..24 characters),
  when, r, g, b (0..255), mode (solid|blink_slow|blink_fast|breathe|off)}`.
  `when` is a rule's `when` array (`[{"value":"${status.wifi}","op":"==",
  "val":true}]`, all must hold; `[]` always holds).

Default rows (used once the table is switched on): "Online" (Wi-Fi and VPN) green solid;
"Wi-Fi, no VPN" orange slow blink; "USB device" green slow blink; "Offline"
(always) red fast blink.

**Where it runs.** One task, `led_status`, with an 8 KB static stack in PSRAM
(`EXT_RAM_BSS_ATTR`): no internal RAM, and it is neither the dispatcher nor the
httpd, so neither waits for the I2C write (a `led_manager_set` writes the chip
under the manager's mutex). It wakes once a second and at once when
event_manager announces a status edge (`event_manager_set_status_observer`).
While the LED is stopped (sleep) it only waits, with no timeout, so it does not
wake the CPU between the naps; `led_manager_start()` wakes it. Each pass
evaluates the rows top to bottom with `event_manager_eval_when()` (about 3 KB of
stack) and calls `led_manager_set` only when the chosen row or its colour or mode
changed (`lm_status_decide`); no row holds: STATUS is cleared (back to the idle
colour). A row whose `when` does not parse is skipped, its error is kept and
shown by `GET /api/led`. A set that did not reach the chip is tried again on the
next pass.

**Validation** (`on_validate`, the settings save): a refusal names the row and
the problem. A row reads values and has no trigger event, so a `key` condition
and `op:"changed"` are refused (`status row 2 (Name): when: a status row reads
values (${...}); "key" conditions need a trigger event`, and `... "changed"
needs a trigger event`); for example `status row 2 (Wi-Fi, no VPN): r must be 0..255`,
`status row 3 (Net): when: <the parser's error>`, `status row 1: name must be
1..24 characters`, `status holds at most 8 rows`; the other sentences are in
`host_test/main/test_status.c`. The save runs the `when` parser (about 3 KB of
stack on the httpd task).

**The STATUS slot has one owner: the table.** The firmware's Bluetooth pairing
window (breathing blue, `main_glue.c`) uses its own `PRIO_NOTICE` level, between
STATUS and ALERT (2026-12-15), so a "no row holds" pass never clears it and an
alert still shows over it, as before.

**Sleep.** `main_sleep.c` calls `led_manager_stop()` before the naps (LED dark);
the STATUS entry stays in the arbiter and `led_manager_start()` shows what the
table says at once after the wake. The table needs no clearing on sleep.

**Try a colour.** `POST /api/led/try` shows a colour at the ALERT priority for
1..10 seconds and then gives back what the layer held (2026-12-15): an alert a
rule or script had set comes back; one set or cleared during the preview stays as
it was left. The save and restore live in the PURE arbiter:
`lm_arbiter_preview_begin(a, state, &tok)` saves the ALERT layer's occupied flag
and state and shows the preview; `lm_arbiter_preview_end(a, &tok)` restores them
only while the arbiter's ALERT sequence (bumped by every ALERT set or clear) is
still the one the preview left, otherwise it leaves the newer alert. A second try
over a preview that is still showing keeps the first one's saved layer, so the end
restores the real alert and not the earlier preview. The end is handled by the
same task, under the table's lock.

The page for all of this is **Status LED** in the web UI (`web_ui_v2`).

## Files

- `led_manager.c`: lifecycle, settings, mutex-serialized API.
- `led_manager_policy.c`: PURE arbiter (host-tested, 13 tests with the preview).
- `led_manager_status_core.c` / `.h`: PURE status table: validation and its
  sentences, load, pick, decide, the body of `POST /api/led/try`.
- `led_manager_status.c`: the glue: the task, the observer, the preview, the
  `status` object of `GET /api/led`.
- `led_manager_http.c` (routes, PUT/DELETE) and `led_manager_http_status.c`
  (`GET /api/led`, `POST /api/led/try`).
- `led_manager_bright_core.c` / `.h`: PURE brightness: the scaling of a channel and
  the setting check (2026-12-16).
- `led_manager_settings.c`: the field table (`status` is `SETTINGS_ARRAY_ANY`: a
  row holds a nested array, so `on_validate` checks the shape).
- `led_manager_aw2023.c`: chip layer (port of the field-proven legacy
  `led.c` onto i2c_master; same bring-up values).

## Memory (estimated)

Arbiter table in PSRAM `.bss` (~100 B); mutex internal. Since 2026-12-15 one
task (`led_status`, 8 KB stack in PSRAM, its TCB internal) and the status table
(8 rows, about 1.2 KB in PSRAM, plus the copies of the `when` arrays on the
heap). Not measured on a unit.

## CLI

`led_manager_register_cli()` (main, CLI builds) registers the `led` command with cmdline_manager (`led_manager_cli.c`).

## HTTP API (endpoint reference: conventions: `components/HTTP_API.md` §6e2)

`/api/led` (2026-07-05): GET = the arbiter's current winner
(priority/mode/rgb); PUT `{r,g,b[,mode]}` = set the **ALERT** indication
(the user slot, same as `led -c`); DELETE = release it. REST drives only
ALERT: STATUS/CRITICAL stay firmware-internal so the ladder stays honest.
Idle config via `/api/settings/led_manager`.

2026-12-15: GET answers `{priority: idle|status|notice|alert|critical|null, mode, r, g,
b, status: {enabled, row, name, error_rows: [{row, error}]}}`. `priority` is the
layer on show (null: the LED is not running). `status.row` is the row of the
table that holds right now (0-based, -1 none), also while an alert or the
firmware update is on top of it; `error_rows` lists rows whose `when` does not
parse (skipped, 0-based). `POST /api/led/try {r,g,b[,mode][,seconds]}`: the
colour at the ALERT priority for `seconds` (1..10, default 5), see "Try a
colour"; 400 with `r must be 0..255`, `mode must be one of ...` or `seconds must
be 1..10`; 503 when the LED is not running.

2026-12-16: GET also answers `"brightness": N` (percent, the setting, also when
the LED is not running). `r`, `g`, `b` stay the layer's UNscaled colour: the
brightness is applied only when the chip is written, so a client that reads
the colour back sees what was asked for, not the dimmed PWM value.

## Tests

Host (`host_test/`, `.\test.ps1 host led_manager`): 32 tests since 2026-12-16 (9 of them the brightness scale, `test_bright.c`).
The arbiter (7, see `host_test/README.md`), the ALERT preview (6: over no alert,
over an existing alert it is restored, an alert set during it survives, an alert
cleared during it stays cleared, back-to-back previews restore the real alert,
a bad state is refused and changes nothing) and the status table
(`test_status.c`, 10): the modes by name, a valid table (the limits: 8 rows, a
24-character name), every refusal with its exact sentence (not an array, a row
that is not an object, more than 8 rows, a name that is empty, 25 characters or
missing, r g b below 0, above 255, a fraction, a string or missing, an unknown or
missing mode, a `when` that is not an array, a `when` the parser refuses with its
sentence, a `key` condition and `changed` with theirs), the load and a reload, the pick (top to bottom, an always row, the
first wins), no match and no rows, a bad row skipped with its error kept, the
decision for the arbiter (set, keep, clear once, a changed colour, a set that
did not reach the chip), and the body of `POST /api/led/try` (defaults, the
limits 1 and 10, every refusal). The task, the chip and the routes are checked
on the device and by the web UI probe `tools/webui_preview/probe_led.mjs` (the
firmware repo).

Brightness (`test_bright.c`, 9, 2026-12-16): 100 % leaves every one of the 256
channel values unchanged; the rounding (255 at 50 % is 128, at 10 % 26, at 80 %
204, at 1 % 3); a lit channel never reaches 0 (1 at 1 % and 49 %, 49 at 1 %, 50
at 1 %, and every channel 1..255 at every percent 1..100 is at least 1); 0 stays
0; a percent outside 1..100 is cut to it; less percent is never brighter; the
setting check accepts no key, 1, 50, 100 and 100.0, and refuses 0, 101, -1, 50.5,
a string, a bool, null and 1e11, each with `brightness must be 1..100 (percent)`.
