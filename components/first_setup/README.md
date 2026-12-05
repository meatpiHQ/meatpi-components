# first_setup: the factory default mode

A device that is not set up starts no radio and no service (Ali, 2026-12-03;
item A1 of the EU cybersecurity list, EN 18031). "Not set up" is one fact:
its access point still has the factory password, which is the same on every
device and printed in the manual. Such a device can be used by nobody over
the air, and it can be set up by whoever holds it in their hand:

| Step | What the user does | What the device does | LED |
|---|---|---|---|
| idle | nothing | no WiFi, no Bluetooth, no web server, no CAN | red, green, blue, a second each |
| open the window | holds the button 5 s | starts its access point with the factory password, WPA3 only, for one station, and a web server that answers the page and `/api/setup/*` only | sky blue while it comes up, then yellow and blue in turn |
| send the passwords | joins the access point, opens the page, types the access point's new password and the admin password | checks them, keeps them in RAM, stores nothing | fast white: "press me" |
| confirm | presses the button once, briefly | stores both, says `stored` for 3 s, restarts into normal use | green |

A window nobody uses closes by itself: 3 minutes without a request of the
page, 10 minutes at most, with a planned restart back into the idle step.
Nothing that was started for the window is taken down by hand, so the mode
has one way out, a restart.

The press is the point of the design: the access point's password in the
window is public, so whoever is in radio range can join it and send
passwords. Only somebody at the device can make it store them, and a page
that sends different passwords after that first one replaces them and waits
for a press of its own.

The component owns the rules: the button's two gestures, the window's clock,
the LED's patterns, the two routes, the console command. It does not own the
composition: which components the device starts in this mode, and how the
access point and the web server come up, are the composition root's
(`first_setup_ops_t`; in the WiCAN PRO firmware `main/main_setup.c`).

## API

- `first_setup_init()`: the log descriptor and the settings descriptor.
  With the other inits, in every boot, before the settings' apply pass.
- `first_setup_start(ops)`: enter the mode: the two routes and the
  button's pin. Only when the device is in the mode (the
  composition root asks `wifi_manager_ap_password_is_factory()` after the
  settings' boot apply), and before `http_server_manager_start()`. An error
  means the routes could not be registered: there is no mode then.
- `first_setup_run()`: the mode's loop on the caller's task (the boot task:
  the radio starts where it starts in a normal boot). Never returns.
- `first_setup_open(by)`, `first_setup_press(by)`: the two gestures for a
  caller without a finger (the console command). `ESP_ERR_INVALID_STATE`
  when the device does not wait for that gesture.
- `first_setup_sleeping()`: for the sleep manager's prepare callback: the
  loop leaves the LED and the button alone from here on. A wake is a restart.
- `first_setup_status(out)`, `first_setup_phase_name(phase)`.
- `first_setup_register_cli()`: the console command. The component calls
  it itself from its settings' apply, behind `cli`.

`first_setup_ops_t`:

| Member | When | What the composition root does |
|---|---|---|
| `open` (required) | the hold, once | `http_server_manager_serve_only(FIRST_SETUP_ROUTE_PREFIX)`, `wifi_manager_setup_ap()`, `wifi_manager_start()`, `http_server_manager_start()`. An error ends the boot with a restart: half a radio is no state to stay in |
| `awake` | the window is open | holds the sleep manager off for the window's longest time |
| `minute` | once a minute | its own housekeeping (the crash streak's settle) |

## The rules (pure, `first_setup_core.c`)

- **The button** is sampled every 50 ms, polled, no interrupt (GPIO8,
  active low). Held 5 s: the window opens, once per hold, while the button
  is still down. Released after 100 ms to 2 s: a press. The release that
  ends a hold is no press (the hand that opened the window must not confirm
  anything by letting go), a bounce does not add two holds up, and a press
  that began before the passwords arrived confirms nothing (the loop,
  `first_setup.c`).
- **The window's clock**: 180 s since the last request to one of the two
  routes, 600 s since the opening, whichever ends first. A station that is
  joined and silent does not keep the window open.
- **The access point's password**: 8 to 63 printable ASCII characters (a WPA
  passphrase), and not the factory password.
- **The admin password**: 8 to 64 bytes, and not the factory password
  either; which characters it takes is the web server's rule
  (`http_server_manager_password_reason()`).

A device that already has an admin password (a unit in use that never
changed its access point's password and was updated) is asked for the access
point's password alone, and an admin password sent to it is refused: the
window is no way to replace an admin password without knowing it.

The access point's password is stored first (`settings_manager_set()` on
wifi_manager's document, reboot-to-apply), then the admin password
(`http_server_manager_set_admin_password()`). If the second fails, the phase
goes back to `open` with the reason in `error`; a device that restarts in
that state is "in use, without an admin password", which the web server's
first-password rule covers.

## Routes (`HTTP_API.md` of the firmware)

Both exist only in the mode, and need no login (there is nothing to log in
to). The web server refuses requests made by another site's page before they
reach them.

| Route | Answer |
|---|---|
| `GET /api/setup/state` | `{"phase","left_s","admin_set","ap_min":8,"ap_max":63,"admin_min":8,"admin_max":64,"error"}`. `phase`: `open`, `pending` (the device waits for the press), `stored`. Counts as a request of the page |
| `POST /api/setup/passwords` `{"ap_password","admin_password"}` | 200: the state with `"ok":true`, the phase is `pending`. 400 `{"error"}`: a rule break, in words for the page (a member that is no JSON string is one too: `a password must be a text in quotes`). Nothing is stored. The parsed copies of the two passwords are wiped before the document is freed |

Every other route answers 403 `{"error","setup":true}` while the window is
open, and `GET /api/auth/state` carries `"setup":true`, which is what the
page looks at.

## Console

`setup` prints the phase, the time left and whether an admin password is
stored. `setup open` and `setup press` stand in for the two gestures: for a
bench or a factory fixture. In the mode the console is the serial port alone
(no network path reaches it before the window is open, and the window's web
server refuses the console's WebSocket like every other route), so the
command proves the same thing as the button: somebody is at the device.

The command registers itself at the settings' apply, behind the `cli`
setting (the component standard, section 6b), so it is there in every boot
of a build that has the mode. Outside the mode it prints `factory default
mode: off` and gives no gesture: `first_setup_open()` and
`first_setup_press()` refuse when the mode was never started.

## Log

Tag `first_setup`. W: the mode was entered, the window opened, the window
ran out, the passwords are stored (each is a state the owner wants to see in
a log). I: the gestures and who gave them. E: the window did not open. No
password is ever logged.

## Security log

Three records, way `device` (2026-12-04): `setup` with `window open` every
time the window opens, `access point password` when the new one is stored,
`done` when both are stored and the device is about to restart into normal
use. The admin password of the setup is `http_server_manager`'s record
(`password`, `set by the setup`). The log was emptied by the factory reset
that led here, and the start behind the reset filed `factory_reset` as its
first record, so the log of a device that was set up reads as the story of
its setup.

## Settings

Component `first_setup`, version 1: `cli` (the console command, on by
default, reboot-to-apply). Nothing about the mode itself is a setting: its
numbers are constants (`first_setup_private.h`): they are part of what was
assessed, not something to tune.

## Memory footprint

From the link map of 2026-12-05 (the build with the first-use rules). No
task of its own (the loop is the boot task's). Internal RAM: 92 B, the
control block of the one static mutex (a FreeRTOS object cannot live in
external RAM). External RAM (`.bss`): 267 B of static state, of which 129
for the two passwords between the page's request and the press, zeroed
when they are stored or replaced, and 96 for the last error's text. Flash:
4.5 KB of code. No flash write of its own: the two passwords are stored
through `settings_manager` and `http_server_manager`, once, at the press.

## Tests

- Host: `.\test.ps1 host first_setup`, 13 tests of the pure rules
  (`host_test/README.md`).
- Device: the firmware's stage `factory` (its `TESTING.md`): the mode after
  a factory reset, the window, the rules, the timeout, the store and the way
  back, with the console command in the button's place. The button itself
  needs a hand.
- Page: `tools/webui_preview/probe_factory_setup.mjs` in the firmware repo
  (35 checks).
