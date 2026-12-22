# web_ui_v2

The **v2** built-in web app: a self-contained, responsive single-page
application that covers every `/api` + `/ws` feature. Like v6 it is
**API-first**: just another client, no privileged paths.

## Choosing the UI at build time

`Kconfig` adds a choice (menuconfig → *WiCAN built-in web UI*):

| Option | What compiles |
|---|---|
| **v2** (default) | this component: one gzipped `index.html` |
| **v6** | `components/web_ui`: the legacy ES-module pages |
| **None** | headless: `/api` + `/ws` only, no UI blob in flash |

Only the selected UI is embedded; `main` calls both `web_ui_v2_register()`
and `web_ui_register()` but the unselected one is a no-op. API/WS routes
always win because the asset catch-all stands behind the route table.

Set it with `idf.py menuconfig` or in `sdkconfig.defaults`:
```
CONFIG_WICAN_WEBUI_V2=y     # or CONFIG_WICAN_WEBUI_V6=y / CONFIG_WICAN_WEBUI_NONE=y
```

## Design: "WiCAN Pro" (2026-07-10)

The visual system and information architecture come from **meatpi's
claude.ai/design project "WiCAN Pro configuration interface"**
(`WiCAN Pro.dc.html`, imported via the design MCP) and are implemented
over the existing SPA engine. One file, zero dependencies (no framework,
no CDN: the JetBrains Mono stack falls back to system monospace). It is
gzipped at build time (`gzip_asset.py`) and embedded (~39 KB gz).

- **Shell**: 58 px header, meatpi WiCAN Pro logo · connection pill
  (pulse dot, device id, IP, AP/STA tag) · theme toggle · a header
  **Submit Changes** button that batches settings PUTs + submit (the
  old apply-bar semantics, incl. the unsaved-changes guard).
- **Nav**: DEVICE group (the designed 12 tabs) + TOOLS group (the
  deeper diagnostic pages); a warning card at the bottom surfaces
  degraded / restart-pending components. Wraps to a chip row ≤ 860 px.
- **Connection watchdog**: 3 s `/api/status` poll drives the pill,
  offline/reboot banners, and page re-render on reconnect.
- **Theme**: light-default per the design, full dark theme, follows the
  OS and a manual toggle (persisted).
- **Schema-driven settings**: forms are generated from
  `GET /api/settings/<name>/schema`, grouped into the design's cards,
  new firmware fields appear with no UI change.

## UX audit (2026-09-05): the rules every page now follows

Screenshot-driven pass over all 23 routes on desktop and a Pixel-class
phone against a live WiCAN Pro (`tools/webui_preview` smoke + probes
green afterwards). What changed, and what to keep doing:

- **Phones get a phone layout (2026-12-22).** The viewport meta is
  `device-width`. Until then it was `width=1024`: a phone laid the page
  out at 1024 CSS px and zoomed it to fit (meatpi request, 2026-09-05),
  which on a 360 px Android phone is text at about 5 px and tap targets
  a few millimetres wide. Under 860 px the sidebar is a drawer behind
  the menu button in the header (`#navbtn`, `navToggle()`), the page's
  own strip of sub-tabs stays, and under 600 px the fields are 16 px
  and 40 px high, cards have less padding, Submit Changes is a bar at
  the foot of the screen while there is something to submit, and the
  wide grids (a parameter of a PID, a data destination, the profile
  picker, a rule's condition) stack. "Desktop layout" at the foot of
  the menu brings the old zoomed 1024 px page back for that browser
  (localStorage `wican-layout`), and "Phone layout" undoes it. Above
  860 px nothing changed. Rule for new CSS: a fixed-width grid or a
  `min-width` wider than 300 px needs a rule under 600 px.
- **Field dictionary.** The device schema has no titles/help, so the
  form engine owns the wording: `LABELS` / `HELP` / `ENUMS` /
  `PLACEHOLDER` maps (a `"component.key"` entry beats a bare `key`),
  with `flabel()` as the fallback (sentence case, acronyms upper-cased,
  `_s/_ms/_min/_dbm` → "(s)" etc.). New firmware fields still appear
  automatically: add a dictionary line when the generated label reads
  badly. Enum values are shown as words (`apsta` → "Access point +
  Station") while the stored value stays the raw enum.
- **Controls by type.** Booleans are toggle switches (`switchCtl`),
  never Enable/Disable dropdowns. Bounded integers with a span ≤ 1500
  and every `*_mv` voltage are a slider + number pair (`sliderCtl`;
  volts with 0.05 V steps, stored as mV): `NO_SLIDER` lists the
  exceptions (ports, "-1 = forever" counters). Secrets come back
  redacted (`""` = keep on PUT), so password inputs carry an
  "unchanged: type to replace" placeholder instead of looking empty.
- **Layout.** `.frow` labels top-align to the control's first line
  (tall controls keep their label at the top); help text sits under the
  control column; number inputs cap at 240 px; two-column card grids
  use `.cols2` (collapses < 700 px).
- **One save model, one button.** The header **Submit Changes** button
  is the only "apply" affordance for staged settings: the per-card
  "Submit to apply" badges were removed (meatpi). Only cards that write
  to the device immediately are marked (`liveBadge`, e.g. Parameters).
- **Sub-tabs on long pages** (`tabbedPage(container, base, tabs, sub)`):
  Settings (WiFi · Bluetooth · CAN bus · Connections · MQTT), Automate
  (Settings · Parameters · Data destinations · Home Assistant), USB
  (Status · Settings · Dongle console), System (Maintenance ·
  Certificates · Firmware update), Trouble Codes (Codes · Code databases
  · Settings), Rules & Events (Rules · Live events · Triggers & actions).
  Every pane is built once; a tab click only toggles visibility and
  rewrites the hash with `history.replaceState` (no `hashchange`, so the
  page is NOT re-run, staged edits and live pollers survive), while
  `#/<page>/<tab>` deep-links land on that tab via the router's `sub`.
- **Sidebar accordion (2026-09-06).** The sub-tabs live in the sidebar:
  a section that has them shows a chevron, and while it is the active
  section its sub-tab list drops under its button (animated
  `grid-template-rows` 0fr→1fr, honours `prefers-reduced-motion`); every
  other section stays collapsed (meatpi: "when I click Settings the
  sub-tabs drop under Settings"). `NAV[].sub` is the ONE list of tab ids
  + labels: `tabbedPage()` reads its labels from there (and warns when
  a page passes a tab id that is missing from it), so adding a tab means
  adding it to `NAV` and passing `{id, el}` from the page. Clicking a
  sub-tab of the page that is already open calls the page's registered
  `show()` (`subNav`): an in-place pane switch, no route, staged edits
  kept; clicking the open section's own button goes to its first tab the
  same way; anything else routes to `#/<page>/<tab>`. The in-page
  `.subtabs` strip is `display:none` on the sidebar layout and only
  shows under 860 px, where the sidebar becomes a chip row that cannot
  nest. Verified with a Playwright flow on hardware (expand, in-place
  switch with a staged edit kept, guard modal, deep link, narrow window).
- **DOM hygiene.** `Element.append/prepend/replaceChildren` are wrapped
- **Rules & Events: the rule builder (2026-09-17, the Rules Builder
  canvas).** The rules list shows every rule as a sentence ("When WiFi
  connects to HomeAP → poll the default group every 10 s, back to the
  configured rate when that stops being true") with the technical form
  (name · event → action · undo · cooldown) underneath, a switch, the
  runtime badge from `GET /api/events/rules` (fired N×, last fired, active;
  refreshed every 5 s while the pane is open), edit / duplicate / delete.
  Add Rule (and the Templates menu: slow polling at home, extra PIDs while
  charging, alert on a value, LED on a new DTC) opens the builder: Name,
  **When** (a plain-language trigger picker over `/api/events/sources`
  with its own fields: saved networks for `wifi.sta`, parameter names from
  the autopid config for `autopid.param`, status bits, MQTT topic, a
  timer period that creates the timer named after the rule), **Only if**
  (up to 4 rows of field / operator / value; fields are the trigger's own
  keys plus every live value the registry offers, `autopid.` expanded to
  the parameter names and marked LIVE; stored as `when[].key` or
  `when[].value:"${...}"`), **Then** (an action picker over
  `/api/events/actions` with friendly forms: group + rate for
  `autopid.group`, colour + mode for the LED, topic/payload with the
  template hint, and since 2026-11-21 "Send a CAN frame" for `can.send`
  (issue #1072): Bus (the car's OBD protocol, MS, single-wire or CH CAN,
  WiCAN's CAN controller), ID and Data in hex; a wake-up frame or a
  sequence is a script's job, the form shows one frame; registered actions
  the vocabulary does not know get a
  generic form from their `params_schema`), the **Undo** switch (only for
  `undoable` actions: a while-rule that reverses when the conditions stop
  holding), a preview sentence, and **Edit as JSON** (round-trips with the
  form, unknown keys kept). Trigger state fields (`connected`, `edge`,
  `state`, `set`) are written into `when`, identities (`param`, `pid`,
  `topic`, `bit`, `timer`) into `match`, so an undo rule sees the opposite
  event. Add/Save validates (name `[A-Za-z0-9_]{1,15}`, unique, ≤ 4
  conditions, ≤ 4 timers) before the modal closes and stages the
  `event_manager` settings for Submit. `probe_rules.mjs` covers it.
  once to drop `null`/`false` children: conditional children
  (`cond ? el : null`) used to print the word "null" on the page.
- **Automate split by concern (2026-09-06).** The old "Behaviour" tab
  mixed the master switch with per-PID-group settings. Now the
  **Settings** tab (card "Automate settings": meatpi preferred that
  over "Polling") holds `enabled`, the pause rules and, under advanced,
  the event rate limit / console flag; each PID group's
  own switch, init chain and (standard) protocol head that group's pane
  on the **Parameters** tab. The Vehicle Specific pane heads with ONE
  **Vehicle profile** row (the `vehicle` setting, still editable) plus a
  **Choose profile** button (meatpi 2026-09-17, replacing the "Your car"
  dropdown that PUT the config the moment it changed): a dialog over the
  latest published `vehicle_profiles.json` (fetched when it opens,
  **Fetch latest** re-reads it) with the makes on the left and the chosen
  make's models on the right ("Option A", same day; names split at the
  first colon of the `Make: Model` convention, first word otherwise; no
  PID/parameter counts, Ali), one search over both that auto-selects a
  single match, Up/Down through the models, Left/Right through the
  makes, Enter / Esc, and the device's current car preselected)
  whose "Use this profile" only STAGES the pick on the page: the
  vehicle-specific PIDs are replaced in the table (`Unsaved edits` chip
  + an info banner with **Discard**), name + init + enable are staged
  for Submit. A profile's passive CAN `filters` (the Leaf ZE1 profile,
  2026-10-21) join the table's filters tagged `profile: true`: the next
  import replaces them, hand-made filters stay, Discard puts the previous
  ones back, the banner and the toast count them (ported into this file
  2026-10-27: the edit had sat in a stale clone, so builds up to
  6.0.0-beta.4 imported a profile's PIDs alone). Apply Configuration
  sends the PIDs AND saves the card's
  staged autopid settings (`PUT /api/settings/autopid`), then offers the
  restart they need (settings are reboot-to-apply, standard 4.2) in one
  modal: *Save, restart later* / *Save and restart now* (the sleep-off
  acknowledgement rides in it; dismissing saves nothing and the pane says
  so). A refresh after Apply keeps the fields (it used to empty them:
  they were staged for Submit only, Ali 2026-09-17); "later" leaves the
  sidebar's Restart pending notice plus a warn banner on the Parameters
  card with **Restart now**. Nothing reaches the device on its own.
  Names longer than the schema's 63 chars
  are cut to fit. Same day: the card's autopid settings/schema load
  retries once and a failure shows a crit banner with **Retry** on the
  Parameters tab (it used to drop every group row silently with the
  error on the hidden Settings tab; reproduced by aborting one request
  with Playwright). The pause threshold is one
  "Pause polling" choice (*below the Power Saving sleep voltage* /
  *below a voltage I choose* / *never*) mapped onto the firmware's
  `pause_below_mv` (0 = no fixed threshold) + `pause_follow_sleep`; the
  custom slider runs 12.0–14.5 V in 0.1 V steps (a 12 V vehicle
  battery) instead of the schema's 0–30 V (meatpi). Every autopid form
  on the page shares ONE values object (`av`) so a single staged PUT
  carries all edits. The other voltage sliders keep their firmware
  bounds (8–16 V), which are already sensible.
- **Interactive pass (2026-09-06, meatpi: "click everything, ranges
  must make sense").** A Playwright crawler (`ux_crawl.js`, scratchpad)
  visited all 38 routes/sub-tabs, flipped every switch, drove every
  slider to both ends, cycled every select and clicked every safe
  button: 0 console errors, 0 stray "null" text, every control
  behaved. What changed: the sleep / wake / pause thresholds are
  bounded in the FIRMWARE schema for a 12 V battery (sleep 12.0–14.0 V,
  chip sleep 12.0–14.0 V, chip wake 12.0–15.0 V and forced above sleep
  by `on_validate`, pause ≤ 14.5 V), the sleep delay is 1–30 min, the
  periodic check-in ≥ 5 min and the chip's sleep hold ≤ 60 min: each
  with a schema bump + clamping migration, so stored values never
  degrade a component; all voltage sliders step 0.1 V; the periodic
  wake interval only shows once periodic wake-up is on; the DTC clear
  mode dropdown uses words; the DBC monitor-window and UDS timeout
  boxes carry bounds; IMU sensitivity/threshold rows explain their
  units. Bench note: the Logs page's sink chips toggle sinks LIVE, a
  crawler must not click them (they are in its deny list now).
- **Sleep-off safeguards (meatpi 2026-09-06, the pre-v6 reminder).**
  Sleep mode ships ON with a 5 min delay and a 12.0–14.0 V threshold
  (firmware floor 12.0 V). While sleep is off (on the device, or
  staged in the form) a permanent warning chip sits in the header
  ("Sleep mode off: the vehicle battery can drain", links to Power
  Saving); `paintSleepWarn()` runs from `renderSubmit()`, at boot and
  on every reconnect (`refreshSleep()` reads `/api/sleep`). Submitting
  settings while sleep will be off replaces the plain restart confirm
  with an acknowledgement modal whose **Submit anyway** button stays
  disabled until the "I understand…" box is ticked (`sleepAckModal()`).
  Verified end to end on hardware (stage off → warning; submit → ack →
  reboot → warning persists from device state; re-enable → plain
  confirm → warning gone).
- **Sleep countdown bar (meatpi 2026-10-06).** A default device on an
  11.6 V supply went to sleep after 2 minutes in the middle of a Quick
  Setup, with "Sleep after 5 min" on the page: the critical battery
  floor (under 11.9 V for 2 min then; 5 min since the same day, Ali)
  cuts a longer sleep delay short, and nothing on the page said a sleep
  was coming at all. `/api/sleep` now
  carries `pending` (`delay` = the sleep delay runs, `critical` = the
  floor runs) and `sleep_in_s`; `#sleepbar`, the first child of
  `main.content` (sticky, so it stays while a page scrolls, and it is
  there in Quick Setup's focused layout), counts it down on every page:
  "Going to sleep in 1:27. The battery reads 11.6 V, under the 11.9 V
  critical floor: ... It wakes above 13.2 V." for the floor (warning
  kind), "... below the sleep voltage (13.1 V)." for the delay (plain
  kind), with a link to Power Saving. `refreshSleep()` stores the read
  in `sleepSoon`, `paintSleepSoon()` ticks once a second between reads
  and on every connection change, and `ping()` reads `/api/sleep` again
  only while the status bit `wake_voltage_ok` is false or a countdown
  shows (no extra request on a healthy battery). When the device drops
  off within 8 s of the countdown's end the offline pill says "WiCAN
  went to sleep (battery under 11.9 V). It wakes above 13.2 V." instead
  of "reconnecting" (`sleepSoonGone()`); an earlier drop-off keeps the
  plain text. A reading that would print the same one decimal as the
  threshold beside it shows two (`voltVs()`: "13.08 V, below the sleep
  voltage (13.1 V)"). A firmware without `pending` shows no bar. Power
  Saving names the floor as a rule of its own (it was a clause of the
  sleep-off warning; the voltage and the 5 minutes come from
  `critical_v` / `critical_s` of the route) and the Sleep after help
  says the floor is the latest it sleeps. Cost: 0.9 KB gzipped. Probe: `probe_sleep_soon.mjs` (23 checks;
  the mock counts `__mockState.sleepPending = {cause, in_s}` down and
  stops answering at its end, `asleep = false` wakes it).
- **Keep awake (Ali, 2026-10-06: "if the user is configuring the device
  and it is about to sleep, prompt the user to extend; available after the
  device is configured too").** The countdown bar carries a `Keep awake
  10 min` button (`.sb-hold`) while a countdown runs and the device still
  allows a hold (`holds_left` on `/api/sleep`); a press posts
  `/api/sleep/hold {"minutes":10}` (`holdSleep()`), applies the answer and
  toasts. One minute before the entry `promptSleepHold()` opens the page's
  own dialog once per deadline, on a visible tab only and never over
  another dialog: the rule about to fire, "you are in the middle of Quick
  Setup" when the wizard is open, the holds left, `Let it sleep` (closes,
  nothing else) and `Keep awake 10 minutes`; its title counts the seconds.
  "Once per deadline": `sleepSoon.prompted` keeps the deadline asked about,
  a deadline within 30 s of it is the same one (a read moves it by a second
  or so), and a deadline that moves out by more than 30 s (a hold, from here
  or from the console) resets it. After a press the bar reads "Kept awake on
  your request (2 of 3 holds left)" and the button "10 min more"; with the
  three used the button is gone and the bar says so, and the page does not
  ask. The dialog closes by itself when the device drops off or the
  countdown clears. Power Saving explains the rule in one note. Probe:
  `probe_sleep_soon.mjs` (41 checks: the button, a press, the dialog at
  0:58, Let it sleep, the next deadline asked again, the third press and
  the cap, a hidden tab not asked and asked once visible; the mock's
  `/api/sleep/hold` counts `__mockState.holds`).
- **A client's requests on the bar (Ali, 2026-12-01: Home Assistant and
  apps keep WiCAN awake or put it to sleep; sleep_manager's README, "A
  client's requests").** The page has no button for them: it says what an
  app or Home Assistant did, so a device that stays awake under the sleep
  voltage, or goes quiet on a healthy battery, explains itself. A
  keep-awake lease (`keep_awake_s`, `keep_awake_by` on `/api/sleep`) holds
  the sleep delay, so the bar counts to the lease's end (`fmtMS` prints
  hours from 60 min up: `1:29:58`) and reads "Kept awake by Home
  Assistant." ahead of the reason ("by an app" when the client gave no
  name); Power Saving shows the lease as a chip beside the state and the
  voltage, and has one note on what an app may ask. A sleep that was asked
  for is `pending: "request"`, seconds away: the bar reads "Asked for by
  ... It wakes after 30 minutes or above 13.2 V." (`sleepWakeText()`,
  `fmtSpan` in days, hours, minutes or seconds), without the Keep awake
  button and without the question (a hold does not stop it), and the
  offline pill then says "WiCAN went to sleep (asked for by ...)". Such a
  sleep comes with no countdown before it, so `ping()` also reads
  `/api/sleep` while the status bit `sleep` is set (the entry under way).
  "Last wake-up" on the Status page names the new restart reason
  `timer_wake`. Probe: `probe_sleep_soon.mjs`, ten more checks (51).
- **Terminal readiness.** A fresh device ships with the `ws_cli`
  channel disabled and no `cli ⇄ ws_cli` bridge, so the WiCAN console
  terminal's Connect was refused silently for every new user. The page
  now reads `websocket_manager` + `bridge_manager`, disables Connect and
  shows a warning with an **Enable WiCAN console** button when the
  selected terminal (console → `/ws/cli`, ELM327 → `/ws/obd`) is not
  bridged; the button stages the channel + `br_cli`/`br_obd` bridge
  (parking any other bridge on that interface: single-consumer rule)
  for the header Submit. A refused socket prints why instead of a bare
  "[disconnected]". Verified end to end on hardware (enable → Submit →
  reboot → Connect → `help`).
- **Terminal output keeps up with a monitor** (2026-11-21, GitHub issue
  #1085). `ATMA` in the ELM327 terminal on a busy bus (about 2,800
  frames/s on a 2012 Chevrolet Volt) froze the tab: every WebSocket
  message became a text node and a forced layout, and the page kept all
  of them. The output is now one text node written at most once per
  animation frame and capped at the last 200,000 characters, cut at a line
  boundary behind an `[earlier output dropped]` line; what waits for the
  next frame (a hidden tab draws none) is capped the same way.
- Page fixes from the pass: Settings split into WiFi Access Point ·
  WiFi Network (Station, Scan → click to pick) · Bluetooth cards;
  Connections rows are one line ([iface] ⇄ [conn] + switch); Dashboard
  empty state is a card, not a squeezed tile; Logger Pause is disabled
  while the logger is off; Files never percent-encodes `/` (the fs API
  rejects `%2F`) and offers `/data` + `/sd` at the root; Logs classify
  lines by the IDF level letter; About/pill take the device id from
  `/api/info` (`/api/status` has none); USB page ordered status →
  settings → console.
- **USB GPS receiver (issue #978, 2026-10-11).** A plain receiver on the
  connector (u-blox `1546`, or anything that speaks NMEA) gets a "GPS
  receiver" card on USB > Status (the device, the sentences read, the fix
  rows, where the fix goes; the off state points at the switch), the
  connector card's last row reads "USB serial" (receiver / dongle console /
  not bound), and the LTE & GPS card is shown for the dongle only. The
  component's two switches sit on two tabs from ONE shared values object
  (`settingsForm(..., {values, schema})`): `gps` ("USB GPS receiver", on by
  default) in its own card on the Settings tab, `console` ("ESPNetLink
  console over USB") on the Dongle console tab. The Status page's System
  card gets a GPS row while a fix exists or a receiver is being read
  (`gpsRow()`). Quick Setup's USB step reads the receiver live and stages
  nothing. Probe: `tools/webui_preview/probe_usb_gps.mjs`.
- **The GPS sources and the car's own GPS (2026-12-02, components pull
  request 20; the source named 2026-12-11).** The card on USB > Settings is
  "GPS" and holds a second row under the receiver's switch, "GPS sources,
  in order" (`gpsSourcesRow()`, `usb_acm_cli.gps_sources`; only when the
  build's schema has the key): one line a source with a tick (off = never
  used) and Higher / Lower priority, numbered in the order in use. It
  writes the list into the form's shared values object and stages it, so a
  change waits for Submit Changes like every setting (it applies after the
  restart). A valid `GET /api/gps` says whose fix it serves (`source`), and
  the page says so too (`gpsSrcName()`): the Status page's GPS row reads
  "Car's own GPS" for the car, without a satellite count (a car counts
  none) and with the accuracy only when the car sent its dilution of
  precision; the GPS receiver card on USB > Status shows the fix rows only
  for the receiver's own fix, and "Another source is in use" with the
  source's name and a link to the order when the car or the ESPNetLink
  comes first (until 2026-12-11 the car's place stood there as the
  receiver's, and the Status row read "0 satellites" and "ESPNetLink" or
  "USB receiver" for a fix from the car); the dongle's LTE & GPS card has a
  Source row. Probe: `probe_usb_gps.mjs` (the scenes `car` and `gps_car`,
  the preset `gpsSources`); on the unit `.\test.ps1 cargps`.
- Logger page rework (2026-09-06): the status reads the real card
  state (`/api/status` `sdcard_mounted` + `/api/fs/info`): one chip per
  state (Off / Recording / Paused / Waiting for storage / No SD card)
  and per-stream figures instead of a flat list of dashes; settings
  split into Logger settings · Vehicle parameters · CAN frames (each
  stream discloses progressively, per-format guidance paints live, the
  retention total is checked against the card size, a "nothing
  selected" nudge and a CAN-bus-off warning); the CAN filter is a
  choice (all frames / matching IDs) with 11/29-bit width, sanitised
  hex and the matched ID range spelled out; the newest log files list
  on the page with the write-locked active files marked "in use";
  Files deep-links (`#/files/sd/logs`).
- Dashboard rework (2026-09-06): the header chip shows the real state
  (Automate off / Polling / Paused on battery / Not polling, the old
  page never noticed Automate was off because `/api/autopid` has no
  `enabled`; it reads `/api/status` `autopid_enabled` now); a strip with
  one switch per polling group (runtime `/api/autopid/group`, labelled
  temporary) and chips for PID/filter counts, the measured poll rate and
  failures (+ the sub-floor warning the API asks for); each tile has the
  class icon, a sparkline of the last ~2 minutes, the bar over the
  parameter's min/max from Automate (session autoscale only when unset,
  and it says so), the PID / filter / "External (GPS)" source and the
  value's age: stale values fade. Empty states link to Automate →
  Settings / Parameters. Vehicle-profile import normalises the
  mis-encoded degree sign (`\uFFFD` → `°`).
- Dashboard customisation (2026-09-06): Customise puts a gear on every
  tile, widget (automatic · number · bar · dial · trend · chart), range
  (the parameter's min/max from Automate, or custom), warn below / above
  (amber value and dial arc), decimals, width (1–2 columns), hide, and
  the tiles drag to reorder; the layout is ONE file on the device
  (`/data/dashboard.json`, written through `/api/fs/upload`) so every
  phone and PC sees the same dashboard, and Reset layout deletes it.
  Charts use uPlot 1.6.31 (MIT), NOT embedded: the page downloads the
  pinned build from cdn.jsdelivr.net, checks size + FNV-1a, stores it
  under `/data/cache/www` (or `/sd/cache/www` when flash is short; with
  neither it says an SD card is needed) and loads it from `/cache/www/`:
  the `/cache/*` → `/data/cache` and `/sdcache/*` → `/sd/cache` prefix
  assets `web_ui_v2.c` registers (MIME by extension, ETag/304,
  max-age 3600). Anything under cache/ is re-creatable.
- Dashboard history from the logger (user request 2026-09-06): a chart
  tile backfills its parameter from the data_logger's parameter files in
  ANY of the four formats (window per tile: 15 min / 1 h / 3 h / 6 h),
  then continues live. JSON lines and CSV stream through
  `/api/logger/export?name=<param>` (cursor walked from the newest file
  that starts before the window); binary `.wdl` and SQLite `.db` files
  are fetched whole through `/api/fs/download` (the file being written is
  read after pausing the logger's gate, resumed right after, unpaused it
  answers 409 `file in use`, which the page retries for a few seconds
  because a SQLite commit in flight delays the release) and decoded
  in the browser: the `.wdl` reader mirrors `tools/wdl_dump.py`, SQLite
  uses sql.js 1.14.2 (WebAssembly, 690 KB, MIT) installed on demand under
  `cache/www` exactly like the chart library (`DASH_RES` registry: pinned
  size + FNV-1a, internal flash first, SD card fallback, "insert an SD
  card" when neither has room). Decoded files are cached in memory; record times are shifted by the browser-vs-`/api/rtc` offset so
  an unset device clock still lines up (the note says "device clock not
  set"). Other formats, a logger that is off or `autopid_log=off` get a
  one-line reason with a link to Logger. Samples live in a page-level
  store (`DASH_HIST`, 25k per parameter) that survives navigating away.
  Probe: `probe_dash_history.mjs`.
- WiFi Network card (2026-09-06): while the station is not connected and
  the last attempts failed, a plain-language line says which network,
  why (`/api/wifi/status` `sta_attempt`: reason + failure streak) and what
  the firmware does next (other networks first, then this one again, the
  timed ban is gone), with the hint to correct the password here.
  Probe: `probe_wifi_why.mjs`.
- Access point + Station costs performance (2026-11-18, Ali: "warn user in
  the UI of performance degradation"): the two share one radio, and every
  search for the WiFi network takes it away from the access point's
  clients. The WiFi mode card shows one warning line while that mode is
  picked, with the detail (use Access point only on the road, or raise the
  Search interval) behind an info bubble; the Quick Setup wizard says it in
  the mode's description. `sta_search_interval_s` is a station row behind
  Show advanced. Probe: `probe_wifi_mode.mjs`.
- The Connections card stages the whole `socket_manager` object
  (2026-11-18), not `{servers}` alone: a PUT replaces the object, so any
  other top-level key of that component would go back to its default at
  the first edit of a connection. Probe: `probe_connections.mjs`.
- Size budget (2026-09-06): the build now minifies index.html,
  `gzip_asset.py` runs rjsmin/rcssmin (vendored under `tools/`,
  Apache-2.0, pure Python, so the IDF Python is enough) before gzipping:
  91.6 KB → 82.0 KB gzipped WITH the dashboard customisation and the
  logger history, under the 85.3 KB the UI shipped at before them. `tools/webui_preview/make_preview.py
  --min` builds the preview through the same function so the smoke test
  and probes (`probe_dash_custom.mjs` for the customisation) test what
  ships.
- No OBD chip card (meatpi 2026-09-07): the Advanced page lost the
  `obd_chip` settings card. Its fields (auto sleep, monitor policy, the
  chip's sleep thresholds) only confused users, and the chip UART baud is
  now a firmware constant (`OBD_CHIP_BAUD`; obd_chip settings v3 drops a
  stored value): a user changing it would break the chip and claim
  warranty. The group stays reachable through the settings API / CLI /
  backup; the UI keeps no labels, enums or formatters for it.
- Motion defaults + Power Saving flag (meatpi 2026-09-07): the IMU stays
  on by default, but "Wake on motion" (the sensor's bump detector) ships
  off with a 125 mg threshold. When it is on, the Power Saving page shows
  a warning banner naming it, linking to Advanced, and stating what it
  really does: bump events for rules/MQTT, no wake from sleep. The
  Motion card hides the threshold while it is off and the SMD knobs while
  SMD is off; the help text no longer claims a knock wakes the device.
  Probe: `probe_power_flag.mjs`.
- Live motion data (2026-12-16, mock-up option A, Ali): one switch on the
  Motion card, off as shipped. With it on the card shows the row "Live
  values" (acceleration and rotation, X, Y and Z in columns, about once a
  second from `GET /api/imu`; the bubble says which way the axes point), the
  row "Level and direction" (text at the left, a small button at the right
  edge, no status pill) and, under Show advanced, the samples a second and
  the two ranges. The button opens a dialog of three steps (find level, find
  forward, check) that asks `GET /api/imu` while it is open and sends
  `POST /api/imu/level`; it stages no setting. The stream itself is for
  apps: the page shows no graph. Probe: `probe_imu.mjs`.
- A settings row with a help text on a phone (2026-12-16): `.frow` is one
  column under 860 px, but the help text asked for column 2, which made one,
  and the label was squeezed beside the switch. It asks for column 1 there.
  The panels of Destinations keep their two columns on every width.
- Last wake-up on Status (meatpi 2026-09-07): the System card names this
  boot's cause in plain words from `/api/restart/history`: "Battery
  voltage recovered, woke from sleep", "Periodic check-in, woke from
  sleep" (new restart_tracker reason `periodic_wake`; sleep_manager used
  to file check-ins as power_wake), "Restart requested · web UI",
  "Settings applied", "Firmware update", or the chip's own reset cause
  ("Power-on", "Crash (panic), unexpected", watchdogs, brown-out).
  Motion slots in once wake-on-motion exists. Probe:
  `probe_wake_source.mjs` (the mock's last record is
  `__mockState.lastRestart`).
- File Manager (meatpi 2026-09-07: "improve the UI and UX of the Files
  tab, rename it File Manager"): the page ships as the second on-demand
  chunk (`web/files.js` → `/ui/files.js`, `PAGES.files` stub). Landing =
  storage cards (internal flash / SD card with usage meters, "not mounted"
  when the card is absent); inside a mount: breadcrumb that also drives
  the URL (`#/files/sd/logs` deep links keep working), Up, a usage line,
  filter + sort, multi-select with Delete selected, New folder, multi-file
  Upload with a progress bar (XHR) and drag-and-drop onto the list,
  per-row Preview (text files ≤ 64 KB, JSON pretty-printed), Download,
  Copy path and Delete; the folders users meet carry a one-line
  description; the logger's active file (`/api/logger` dir/file while
  running) is marked "in use" with Delete disabled and a hint to pause
  logging; non-empty folders and in-use files get plain-language errors.
  Bug found on the way: the old page's New folder never worked, it
  posted the path as a JSON body while `/api/fs/mkdir` reads `?path=`
  like every other fs route (bench-verified 2026-09-07).
  Probe: `probe_files.mjs` (the mock lists `__mockState.files` / `dirs`
  dynamically, honours `sdMounted` / `loggerRunning`, and shims
  XMLHttpRequest).
- WiFi settings (meatpi 2026-09-07: "the WiFi mode should not be in the
  AP settings; no open security"): the mode is a tile selector (Access
  point + Station · Station only · Access point only · WiFi off, with a
  warning for off; no tile is labelled recommended, meatpi) above the two cards; each card carries a live chip
  (AP: clients + address; station: connected + IP / not connected / off)
  and folds to a one-line note when the mode does not use it; "Open (no
  password)" is gone from AP security (firmware enum v7 with an
  open → auto migration; the page also filters it out of an older
  schema). Probe: `probe_wifi_mode.mjs`.
- Radio Arbitration + AP auto-off (meatpi 2026-09-07: "these should be in
  wifi settings. And we should recommend to shutdown AP if station is
  connected"): the interface_manager card (Enabled · pause the station while
  a phone is connected over Bluetooth · pause the access point while a phone
  is connected over Bluetooth) left the Advanced page for a fourth card in
  Settings, WiFi, with a note that it only acts while Bluetooth is on.
  `wifi_manager.ap_auto_disable` (drop the AP once the station has an IP,
  back on station loss) left the AP card's advanced fold, is labelled "Turn
  the access point off while the station is connected" with a recommending
  help line, and a banner under the mode tiles ("Recommended: turn the access
  point off while the station is connected", button "Turn it on" = stage
  `ap_auto_disable:true`) shows whenever Access point + Station is selected
  without it. Probe: `probe_wifi_mode.mjs`.
- Factory AP password (meatpi 2026-09-07: "we should not allow submitting
  the password if it is still the default"): while `/api/wifi/status`
  reports `ap_default_password`, the header shows "Factory AP password:
  change it" (links to Settings → WiFi), a warning sits under the AP
  password field, and Submit stops with an explanation whenever the
  staged WiFi settings would keep it (blank = keep, or `@meatpi#` typed).
  The firmware refuses such a write after boot anyway (wifi_manager
  `on_validate`). Probe: `probe_ap_password.mjs` (mock flag
  `__mockState.apDefaultPassword`, PUT counter `__mockState.puts`).
- CAN Monitor (meatpi 2026-09-07: "the monitor tab seems broken: the start
  button is already pressed but nothing shows; bring it as close as possible
  to our mockup"): a fresh WiCAN Pro has the native CAN bus, the `/ws/can`
  channel and the slcan connection all off, so the old page sat "receiving"
  over an empty table. The page is now an on-demand chunk (`web/monitor.js`)
  laid out like the PCAN-style mockup: Connection (bus + WebSocket chips, a
  wiring check that names what is missing and an "Enable CAN monitor"
  button staging `can_manager.enabled` + the `ws_can` channel + a `br_can`
  slcan bridge, Pause/Resume, Reconnect, bit rate and listen-only staged
  into can_manager), Message filter (ID range + data/remote/standard/
  extended switches), Send message (ID, data, extended, remote, cycle,
  Send / Cyclic / Add to list, a persisted transmit list), Trace tools
  (buffer 200/1000/5000, auto-scroll, Clear, Save CSV); the table shows
  Time · Dir · ID · Type · DLC · Data · ASCII (Grouped: bytes with a hot
  highlight, ASCII, cycle, count); the status bar shows RX · TX · Errors
  (from `/api/can` bus_errors, TEC/REC etc. in the tooltip) · Rate · Bus
  load · Connected/Paused · Buffer · Auto-scroll. SUPERSEDED the same day
  by the design below.
- CAN Monitor, second pass (Ali, 2026-09-07: "i found the design i wanted,
  implement this", the Claude Design export "WiCAN PRO Monitor"): the page
  became the design's three-tab PCAN-View style analyzer (see the Pages
  list): receive list with decode panel, transmit list with context menu and
  keyboard shortcuts, edit dialog with byte boxes, trace, settings cards,
  status bar, connect dialog; its own light/dark palette from the design
  (`.pmv` tokens, prefixed `--p*` so the app's tokens stay untouched);
  shipped transmit rows are manual (nothing goes on a vehicle bus by
  itself); the page OPENS DISCONNECTED (Ali: "it should be disconnected
  by default": no socket until Connect… in the page header is confirmed,
  then the stream runs and reconnects until Disconnect); CAN FD
  controls render disabled (the TWAI controller has no FD);
  prefs in localStorage `wican.canmon.v1`. Probe: `probe_monitor.mjs` (mock
  `__mockState.canEnabled`, `wsCanPeriod`, `wsSent`, `wsCanRefuse`,
  `dbcs`, `dbcSignals`).
- Logger robustness surfaces (2026-09-07, data_logger/ROBUSTNESS.md): the
  Logger status shows a warning banner while `*.corrupt` files are set
  aside (what happened, `tools/db_recover.py`, link to the File Manager)
  and a chip "N records recovered after the last reset"; the File Manager
  labels `.corrupt` files; the flush-interval help explains the trade-off.
  Mock: `__mockState.loggerCorrupt` / `loggerSalvaged`.


### PID lists on Automate > Parameters (2026-09-16)

The three PID tables (Standard / Vehicle Specific / Custom) were a fixed-width spreadsheet of inline inputs: a hard 890-960 px grid that clipped the delete button even at 1440 px and hid half the columns behind an unsignposted scroll at the 1024 px phone layout, parameter sub-rows with no headers that did not line up with the PID columns, every single-value PID shown twice, group/init/cycle repeated on every row, thirteen primary Test buttons, and no live values. `pidTable()` now renders a list: one row per PID = enable switch (the firmware's `enabled`, default true), name + request (+ RX ID on std/custom), the live value(s) the poller holds, a ghost Test and delete (the Vehicle Specific list heads with its enable switch, the Vehicle profile row with the Choose profile dialog, and the init chain). Expanding a row (the `▸ n parameters` caret, `Expand all` / `Collapse all` in the toolbar) shows the details panel: group / cycle / PID init (the cycle field is empty with the group's rate as its placeholder while the PID inherits it, `period_ms` 0, so an imported profile never reads as "cycle 0"; 2026-09-17), then the parameter table WITH headers: per-parameter switch, name, expression (red border while empty), unit, live value, delete, `Add parameter`. Live values: `GET /api/autopid` every 2.5 s while the page is open, written into the cells in place (`liveCell()`), so typing is never interrupted; the toolbar counts `N PIDs · M parameters`, filters by name / request / parameter name, and shows an `Unsaved edits` chip until Apply; a rejected Apply prints the firmware's reason under the list as well as in the toast. Layout is CSS grid with `--pidcols` per list (no min-width), flex-wrapping under 860 px; phones at 1024 CSS px fit without horizontal scroll (verified with Playwright against the bench DUT at 1440 and 1024). Kept on purpose: std names/commands read-only, the live-apply model (Apply Configuration + the Submit-staged vehicle name/init), the `▸` caret text the probes key on. The Test button fires ONE shot per PID (`type` + `expressions[]`, no longer one request per parameter) and the modal shows the firmware's transcript (`> sent` / `< received` for the type init, PID init, ATCRA, request, ATCRA off), the payload and every decoded parameter (meatpi 2026-09-16: "show what is being sent and what is received"). `probe_automate.mjs` covers the rows; the profile import is bench-proven by `tools/testbench/obd/autopid_profile_bench.py`.

### CAN link states and the bus guard (2026-10-03)

The native CAN node listens before it talks and `/api/can` says where it is,
so three places changed wording (no layout change): the Status tile
(`canRateText` / `canStateText` in index.html: `Auto` until a bit rate is
proven, `Listening for the bit rate`, `Listening · no traffic yet`, `Bus runs
at another bit rate · listen-only` in the warn colour, then `Normal · active`
/ `Listen-only · active` from `listen_only`, not from the `silent` setting),
the CAN Monitor (`canRate` / `canNote` / `canWhyNoTx` in monitor.js: the bit
rate select gains `Automatic`, the status bar and Device card show the link
state, Send explains WHY nothing goes out) and the `can_manager.baud` field
(label `Bit rate`, `Automatic (from the bus traffic)`, a help line).
Automate: when the firmware's bus guard parks the poller
(`stats.paused_bus`) the dashboard chip reads `Paused: nothing is sent to
this bus` and a warn banner above the tiles prints the firmware's own
sentence (`bus_guard.reason`) with a link to Automate settings; the chip
jobs' HTTP 409 carries the same sentence, which `api()` already shows as
the error. The `std_protocol` help says what Automatic does and that a fixed
protocol pauses instead of transmitting onto another bit rate.

### J1939 vehicles on the pages (2026-10-03, TASK_j1939_wwh.md phase 5)

- **Quick Setup, vehicle step** (`setup.js`): a fourth detection phase,
  `network` ("Listening to the vehicle network"); a J1939-only result reads
  "J1939 vehicle" with the network row (`SAE J1939, 250 kbit/s`, chip
  "Heard"), "identified by its controllers" without a VIN, no profile step
  (profiles carry OBD requests), Continue enabled without a profile choice;
  a result with `j1939_listening:false` announces "One more restart for the
  J1939 listener" and the Reading-the-car Finish stages `can_manager`
  (`enabled`, `silent`, `baud` = the measured bitrate) and `j1939`
  (`enabled`) beside `autopid` in the one restart; an EU truck (OBD dialect +
  `j1939`) gets a "J1939 network as well" note and chip. The store list and
  the Done screen say "SAE J1939".
- **Automate > Parameters** (`index.html`): a row whose command is `PGN:…`
  shows a "J1939" tag where the RX ID would be, no init field (the expanded
  row explains the group instead), Test decodes it from the listener's store;
  "Add PGN" on the Custom tab adds `PGN:F004` / EngineSpeed; a J1939 listener
  line over the standard table (state, bitrate, groups, sources, VIN) when
  PGN rows exist or the listener is up; the notes explain the grammar and
  little-endian words.
- **Trouble Codes**: path chip "J1939, heard (DM1)", the four lamp chips
  (MIL, Stop, Warning, Protect) when the report carries `lamps`, DM1 items
  as `active` with `SA n` in the ECU column and a Count column, SPN-FMI
  explained, and no clear section on a J1939-only vehicle ("WiCAN only
  listens on this vehicle").
- Mock: presets `detect:"j1939"` (+ `j1939Listening`), `dtc:"j1939"`,
  `autopidCfg`, `GET /api/j1939`, `window.__mockSettings`; probe
  `tools/webui_preview/probe_j1939.mjs` (`J1939 PROBE PASS`, 40 checks, plain
  and minified).

### OBD dialects on the pages (2026-10-03)

A vehicle that speaks OBD over UDS (ISO 27145 / SAE J1979-2, the vehicle
store's `dialect: "uds"`) needs no page of its own; three places learned
about it (TASK_j1939_wwh.md phase 3):

- **Trouble Codes** (`PAGES.dtc`): the table is built from the report's
  `items` (one row per code, category and ECU; an `ECU` column appears when
  the firmware names it), a line under it says which ECUs ask for the lamp
  when more than one answered, a chip names the path (`OBD on UDS (ISO
  27145)`), and the clear section is worded for the path the firmware
  reports in `path`: mode 04 on an OBD-II car, "This clears ALL emission
  codes of every ECU" (service 14, group FFFF33) on a `wwh` path, the
  per-code clear on `uds`. Older firmware (no `items`, no `path`) renders as
  before.
- **Automate > Parameters**: "Add selected" in the scan results keeps a
  row's `init` (and `rxheader`). A scanned row of such a vehicle carries the
  address of the ECU that owns the value; dropped, the row would be asked of
  every ECU at once. The results list and the Standard table show that ECU
  beside the request (`22F40C · ECU 58`; `rowEcu()` reads it from the init).
- **Quick Setup** (`setup.js`): the detection steps say what is asked
  (`0100`, then `22 F400`), the result and the store's list name the dialect
  beside the protocol (`CAN 29-bit 500 kbit/s, OBD on UDS (ISO 27145)`); an
  OBD-II car reads as before.

Preview: `mock_api.js` serves the real `/api/autopid/dtc` shape (presets
`window.__mockPreset.dtc = "obd" | "wwh"`) and an ISO 27145 van for the
detection (`detect: "wwh"`). Probe: `probe_wwh.mjs` (38 checks).

- **Code databases, in flash or on the SD card (2026-12-03, components pull
  request 22; our part 2026-12-11).** Trouble Codes > Code databases: with
  a card in the slot an upload asks where it goes ("Store on the SD card" /
  "Store in flash": the two buttons of a dialog the user opened by picking
  a file, each named for what it does), and the list has a Stored column.
  The search field sends one search at a time (each numbered, an answer
  that is not the latest dropped, "searching…" while it waits) and says
  when some files could not be read. Lines under the list: the card could
  not be read, databases beyond the eight not shown, and (2026-12-11)
  files too large to be a database left out (`too_large`). A `.db` file
  that is no database reads "not a database" in the Codes column
  (`unreadable`; the device printed -1 before). The list is read again
  after a failed upload too: two of the device's answers say the file is
  stored all the same. A search with a space finds its lines since the
  device decodes the query (2026-12-11). Probe: `probe_dtc_db.mjs` (13
  checks, the mock preset `dtcDb`); on the unit `.\test.ps1 dtcdb` judges
  the routes.

- **Groups, and rules that hold them (2026-12-11, GitHub issue #1048;
  after pull request 21 of overkillthemighty).** Automate > Parameters has
  a Groups tab (`grpPane()`): a card a group with its rate, "Switched on at
  start and after Apply", its rows, the rules that switch it and what the
  unit says of it now ("Polling", "Polling, stops in N s" from a rule's
  `undo_in_s`, "Switched off"). A row's Group is a select of the groups (a
  name that matches none reads "name (no such group)"). "Poll only
  while..." asks, then switches the group off at start, applies the
  Parameters page and opens the rule builder with a while rule on
  `autopid.group` filled in (`hold_s` 60, `fresh_s` 120). Its dialog says
  all of that (it applies every change of the page, and the group stays
  off until the rule is saved), it stops and puts the group back when the
  apply did not work (`saveCfg()` says whether the tables reached the
  unit), and it leaves no draft behind when the page is not left. A group
  that a rule switches cannot be removed (the button says which rule). The
  editor's explanations and the rule builder's two rows for a while rule
  ("Wait before undoing (s)", "Ignore values older than (s)") sit in info
  bubbles. The rule builder offers the values of CAN filters too (a power
  mode is usually one; only the rows' values were listed).
- **Automate > Settings: "Read main-bus filters with the CAN interface"**
  (`filters_via_can`, 2026-12-11, GitHub issue #1109) is behind "Show
  advanced". Its help says what the user gets (a message the car sends
  only once is not missed) and what it needs (the CAN interface on at the
  car's bit rate). Probes: `probe_groups.mjs` (27 checks),
  `probe_automate.mjs`, `probe_rules.mjs`; on the unit
  `.\test.ps1 grouprules` judges the rule and the feed, not the page.

### Pause VPN per network (2026-10-11, issue #976)

The flags live with the networks under Settings > WiFi > Station: the schema-driven
station form renders `sta_vpn_pause` as a switch labelled `Pause VPN` right under the
password (`LABELS` / `HELP`, the advanced rows sort below the essentials), and
`fallbackNetworks()` draws a `pause VPN` tick beside `trusted` on every backup block
(deleting a block resets the flag). The VPN page sets nothing: `status()` paints the
badge `Paused on <network>` as an info chip while `/api/vpn` says `paused`, the debug
block carries a `Network` row, and one note at the end of VPN Settings
(`data-key="vpn_pause_note"`) names the marked networks (read from
`/api/settings/wifi_manager`) with a link to the WiFi tab; it hides while the VPN is
disabled. The Status page's VPN row goes through `vpnWord()` (Connected / Paused on X /
Waiting for network / Connecting / Disabled). Probe: `probe_vpn_pause.mjs` (mock presets
`vpn` and `wifi`). Mockup Ali decided on: the artifact linked from
`internal/TASK_vpn_pause.md`.

### Routes through the tunnel (2026-10-11, issue #975)

The VPN Settings card shows `routes` as one field, "Routes through the
tunnel", right under the tunnel address (not advanced; `LABELS` / `HELP` /
`PLACEHOLDER`): a comma list of CIDRs, the tunnel's own network included.
`importWgConf()` maps EVERY IPv4 AllowedIPs entry of a wg-quick file into it
and turns `0.0.0.0/0` into Route all traffic (it used to keep the first entry
as allowed_ip + mask). The debug block carries a `Routes` row from
`/api/vpn`. Probe: `probe_vpn_routes.mjs`.

### Configuration backup (2026-10-11, issue #979)

System > Maintenance carries three cards from the on-demand chunk
`web/backup.js` (`PAGES.__backup.cards()`, loaded by `PAGES.system` into
the Maintenance pane after the Maintenance card and the diagnostics (the
Maintenance card leads the page since 2026-10-28, Ali); the old Download Config
and Upload Config buttons and their note are gone). Over
`config_backup/HTTP_API.md`:

- **Configuration backup**: the five parts that may leave the device as a
  list of ticks (`.bk-row[data-part]`, a count and a size each from
  `/api/backup/status`, the certificates row never tickable and saying
  where they are kept), an Everything master tick, Remove sensitive data
  and Encrypt the file switches (`.frow[data-key="bk_redact"|"bk_encrypt"]`),
  and the file line (`.bk-file`: the name as it lands in Downloads, a
  plain text / encrypted / passwords removed chip, the size) with the
  Download backup link at the right (`a.bk-download`, an `href` to
  `/api/backup?include=…&redact=1&encrypt=1` rebuilt on every change; no
  `href` and `.disabled` while nothing is ticked or the key was never
  downloaded, with the key nudge banner carrying the key link).
- **Copies on the device**: the internal flash and SD card rows
  (`.bk-place[data-where]`, refreshed time, parts, size, a Restore button
  each; a card from another WiCAN is named and restores through its key
  file), Refresh the copies now at the right, the `config_backup.auto_copy`
  settings row (a real setting: Submit, restart) and the Backup key row
  (`.frow[data-key="bk_key"]`: the key link, downloaded / never downloaded,
  the nudge until downloaded). The key link is an `<a download>`; the
  device marks the key downloaded when it serves it, so the cards re-read
  the state 1.5 s after a click.
- **Restore from a file**: Choose backup file at the right; the file goes
  to `POST /api/backup/inspect` as a raw body and the manifest opens the
  preview modal (`restorePreview(m)`, 640 px): the facts, the warnings
  (`key_missing` with a Choose key file picker that posts the file's text
  to `unlock`, `bad_key`, `other_device`, `redacted`, `newer`), for another
  device's backup the ticks Keep this WiCAN's own names (on) and Keep this
  WiCAN's VPN settings and keys (off), the six parts with a tick per part
  present, the errors, and Restore and restart (`.bk-go`, disabled while
  locked or refused; posts `include`, `keep_identity`, `keep_vpn_keys`,
  then `expectReboot`). Cancel drops the staged backup.

Rules kept: nothing applies live (the auto switch stages; a restore
restarts), action buttons at the right edge of their row (Ali, 2026-10-11),
no long dash. Mock: `/api/backup/*` in `mock_api.js` with
`__mockPreset.backup` (`keyDownloaded`, `sd`, `sdDeviceId`, `copies`,
`inspectAs`: `plain_this | enc_other | redacted | newer | v1`). Probe:
`probe_backup.mjs` (`BACKUP PROBE PASS`, 44 checks, plain and `--min`).

### The SD card format (2026-10-25)

A card in the slot WiCAN cannot read (exFAT, the factory format of every
card over 32 GB; NTFS; a blank card; a damaged boot sector) used to read
"Not mounted" and "Insert an SD card" everywhere. The status poll's `sd`
summary (`dev_status_manager/HTTP_API.md`) now tells the pages what is in
the slot, and `GET /api/sdcard` + `POST /api/sdcard/format`
(`external_storage/HTTP_API.md`) let the user format it from the page:

- **The bar** (`#sdbar`, the ESPNetLink bar's twin under the header on
  every page but Quick Setup; `paintSdBar()` from the status poll and the
  router): the lead names the problem ("SD card inserted, but WiCAN cannot
  read it." / "but it has no filesystem." / "but it does not answer."), the
  sentence what the card holds with its size and what a format does, then
  **Format the card…** (the dialog) and **Not now** (per card and state, in
  this browser: `localStorage wican-sd-seen` = `<serial>:<state>`). A card
  that does not answer paints the bar red with OK only: no format can help
  it.
- **The dialog** (`sdFormatDialog()`, shared by every entry point): ask
  (the card, what was found, what the result is, the erase warning, **Yes,
  format it** as the danger action), the words (`#sd-phrase`, Continue off
  until `format sdcard` is typed, case and spacing ignored; the page posts
  the canonical phrase), the progress (the device answers 202 at once; the
  page polls `GET /api/sdcard` once a second, no backdrop close), the
  outcome (SD card ready: mounted at /sd, FAT32, the free space, the time
  it took, Open File Manager; or The format failed with the error and Try
  again). A card pulled out mid-way closes the dialog with a toast.
- **The words elsewhere**: the Status page's SD card row (`sdRowValue()`:
  "Inserted, exFAT: not readable" + Format…; "Inserted, not answering" + the
  error), the File Manager's SD card tile (`files.js`: the chip, the card
  and what it holds, a Format… button at the right; a dead card greyed
  out), the Logger's chips ("Not recording" + "SD card inserted, not
  readable" + Format the card…) and its empty file list, the backup copies
  row (`backup.js`: "not readable" + Format…).

Rules kept: nothing is formatted without the typed words, a mounted card is
never offered (the route refuses it too), action buttons at the right edge,
no long dash. Mock: `__mockPreset.sd` = `mounted` (default) | `exfat` |
`exfat_failfmt` | `blank` | `unknown` | `failed` | `absent`,
`__mockPreset.sdFormatMs`; `__mockSd()` for the probes. Probe:
`probe_sdcard.mjs` (`SD CARD PROBE PASS`, 44 checks, plain and `--min`).
Design record: `test-reports/logs/sdformat_20261025/` (the override over a
copy of the preview, the shots, the review page).

### OBD chip and CAN self-test cards (2026-10-28, issue #1023)

System > Maintenance opens with the Maintenance card (Reboot, Restart
History, Run Quick Setup again, Factory Reset: it leads the page since
2026-10-28, Ali; the backup cards used to sit above it), then two cards from
the on-demand chunk `web/diag.js` (`PAGES.__diag.cards()`, loaded by
`PAGES.system` into `#diag-cards` right after the Maintenance card, the
backup cards after them; `internal/TASK_issue_1023_phase2.md`).
Over `GET /api/obd_chip`, `POST /api/obd_chip/update`, `POST/GET
/api/obd_chip/probe`, `GET /api/obd_chip/report`, `POST/GET
/api/can/selftest` (`components/HTTP_API.md`):

- **OBD chip**: the state row (ready at N baud or not up, the chip's
  firmware as its version alone, `firmware V2.3.24`, green at the
  packaged version and amber below it: the chip's own words, `MIC3624
  V2.3.24`, stay in the API's `fw.chip` and in the configuration report,
  Ali 2026-11-01; the packaged image as `device carries V2.3.24`; a
  `last update: <error>` chip only after a failed run), refreshed every
  3 s; a warn banner while the chip is down, with what the bring-up
  received at each speed (`bringup.wire`) and a pointer at the wire tools;
  or, while the chip's firmware is older than the packaged one
  (`fw.outdated`: a chip left on V2.3.22 is accepted at start-up and
  flagged here, Ali 2026-10-28), the banner "A newer chip firmware is
  available" naming both versions with the **Update to V2.3.24** button
  at its right edge (`btn pri`), behind `confirmModal` (Cancel / Continue)
  and then `POST /api/obd_chip/update` with an empty body: the device
  writes the chip only when its image is newer, there is no forced
  rewrite any more (Ali, 2026-11-01: the Rewrite button, its danger
  styling, the help paragraph about it and `force:true` are gone, and the
  button exists only while there is something to update to); the update
  progress bar while `fw.update` runs; "Read the chip configuration" at
  the right edge of its help line (the report route into a read-only
  block with Select all, the text a bug report needs: identity, voltage,
  protocol, the programmable parameters, the sleep settings; 409 = the
  chip is down, shown as a banner); the wire tools folded at the bottom
  (Speed, Send word, Listen seconds; Probe, Scan all speeds, Detect
  speed, Listen; every byte the chip sent as text and hex in a console
  box kept in localStorage `wican-diag-wire`; the chip's own log lines
  from the ring under it). Every text-plus-action row is the
  `actionRow` grid (`minmax(0,1fr) auto`): the text wraps, the button
  never drops under it.
- **CAN self-test**: one help line, the verdict chip, one Run button
  that POSTs and polls, and the result as the same copyable block as the
  chip configuration: the console's `can_selftest` text (the verdict, the
  bus, the three steps with their timings and details, the exchange lines,
  the time taken), stamped with the run's time. The exchange: the chip
  asks `010C` to 7DF, the WiCAN's own CAN controller answers as ECU 7EF
  with 1726 rpm, so one run proves both transceivers, both directions and
  the wiring, with or without a vehicle (`live:true` says a vehicle was
  answering too). A refusal (the chip down, the bus off) is shown as not
  run with its reason, no block. Ali, 2026-10-28: the first cut's tiles,
  step cards and failure table were too much.

Probe: `probe_diag.mjs` (plain and `--min`; the mock presets a chip up,
a chip down with wire notes, a chip left on V2.3.22, and a self-test pass).

### The OBD chip firmware prompt, the destinations table and Active on (2026-11-08, `internal/TASK_chip_prompt_destinations.md`)

- **The OBD chip firmware prompt.** On chip firmware V2.3.22 the warm start
  the bring-up sends kills the chip's automatic protocol search until a
  power cycle (`internal/OBD_CHIP_ATWS_AUTO_SEARCH_2026-11-08.md`), so the
  page asks for the update to the device's image wherever a user lands:
  one shared helper, `chipFw` in index.html (`prompt` = the one-button
  popup, `run` = the Maintenance card's job with its progress in a popup
  that a tap beside it does not close, polling `GET /api/obd_chip` once a
  second and waiting for the chip's fresh bring-up, `done` = the Done
  popup, `banner` = the same offer as a banner). Quick Setup's vehicle step
  (setup.js, `W.chip`) opens the popup once per visit while
  `fw.outdated`, keeps the banner `#qs-chip-banner` and disables Detect
  with the chip `Update the chip first`; the Status page (Ali: a device set
  up before never re-runs the wizard) shows the banner `#chip-fw-banner`
  on every refresh while the chip is outdated and opens the popup once per
  browser session (`sessionStorage`, `wican-chip-prompted-<device id>`).
  **Since 2026-11-21 (GitHub issue #1075, Ali) the update is offered only
  in a start that began with the power coming on** (`fw.power_on` on `GET
  /api/obd_chip`; the device refuses the route otherwise, so a browser
  that still holds an older page cannot start it either). In any other
  start `prompt` opens the other popup (`#chip-fw-unplug`: both versions,
  three numbered steps, unplug WiCAN from the car, wait one minute, plug
  it back in and open the page again, one button OK), `banner` says the
  same in one sentence with no button (`data-wait="unplug"`), and the
  Maintenance card's note (diag.js) likewise. `run` asks the device again
  before it posts: a page whose copy is from before a restart shows the
  way to a start from power-on instead of an error. The Status page's
  once-per-session mark is per popup (`unplug`, then `offer`), so the
  offer still opens once after the power came on.
  The popup rules (`.qs-pop*`, `.qs-spin`) live in index.html since both
  pages use them. Probes: `probe_chip_prompt.mjs` (six scenes); bench:
  `.\test.ps1 chipprompt`.
- **Automate > Data destinations.** One status chip per row in a fixed
  column with a fixed vocabulary (`Not applied yet`, `Destinations
  paused`, `Paused`, `Waiting for <names>`, `Failing · retry in N s`,
  `Waiting for network` / `the broker`, `Waiting for the car`, `Sending ·
  N`, `Waiting for the first send`), the row's facts as a muted line under
  its topic or URL (`.dest-sub`), Options as a named button, the options as
  a panel (`.dest-panel`: Active on first, the type's rows, the two "when
  to send" switches, the Delivery counters last), the Links row with a
  banner while a link is down, a restart notice while a saved table is not
  running yet, Test disabled on a row that is not applied. Probe:
  `probe_destinations.mjs`.
- **When to send (2026-12-14, Ali: option A of the mock-up, two
  switches).** Every type's options carry `Only while the car answers`
  (`only_car_online`) and `Only when a value changed` (`only_on_change`)
  above Delivery, both off on a new row, each with its help line; a row
  with a rule on names it in its facts line (`while the car answers`, `on
  change`; the facts line ends in an ellipsis where the column is too
  narrow for it and carries the whole text as its hover text since then:
  it was cut off without one); with the car rule on and `car_online` false in the status the
  chip reads `Waiting for the car` (its bubble says that nothing answered
  for 30 s and that sending starts again with the next answer), after the
  waits for the broker and the network; the Delivery block gains `Skipped,
  car silent` and `Skipped, no change`.
- **Active on.** `networkPicker()` (beside `certSetPicker`) is a dropdown
  that reads like a select and opens a list with check boxes: All networks
  first, the station networks under Settings > WiFi (`wifiNetworkNames()`:
  the main one and the backups, the connected one marked from
  `/api/wifi/status` `ssid`), a stored name that is not configured any more
  struck through; ticking a network clears All, unticking the last puts
  All back; the value is the `networks` setting (names separated by commas,
  "" = all). `networksRowPicker()` swaps the generated row of the Home
  Assistant card (`settingsForm` + `advancedExcept` naming `networks`),
  whose stats line reads `Waiting for <names>` while `on_network` is
  false. The sleep countdown bar reads "Kept awake while the OBD chip
  firmware is updated" for `activity_why: chip_update`.

### The Bluetooth memory profile and the VPN hold note (2026-10-31, issue #1024)

Settings > Bluetooth is built by `bleForm()` instead of a bare
`settingsForm("ble_manager")`: the `ble_ram_profile` row (label "Memory
profile", words Full (BLE 5 options) / Lean (recommended) / Custom, the
help text with what Lean frees and what Full keeps) sits with the
essentials in the schema's order, right after `advertising`; the three
controller knobs (`ble_max_act`, `ble_acl_tx_bufs`, `ble_scan_cache`) are
advanced rows that the `visible` filter shows only under Custom, the WiFi
card's pattern for its buffer knobs. Under Lean the
firmware accepts legacy advertising on 1M only, so the `advertising` and
`phy` selects are greyed and a note under the advertising row
(`data-key="ble_lean_note"`) says so; picking Lean while a BLE 5 word is
staged puts `legacy` / `1m` back into the staged values (`rows.load()`)
and stages the group, so Submit never meets the firmware's refusal. The
VPN page shows `/api/vpn` `reason` (why a Tailscale tunnel is held in
`waiting`: the internal-RAM floor and the levers the device has) as a
warn note above the settings card (`data-key="vpn_hold_note"`, hidden
while the field is empty) and a `Relay` row (`derp`) in the debug block.
Probe: `probe_ble_ram.mjs` (the mock presets `window.__mockPreset.ble`
for the Bluetooth values and `.vpn` for the tunnel state; 23 checks,
`BLE RAM PROBE PASS`).

### The car's name in the header (2026-11-10, a user's request)

The header pill shows the current car's name as a first line above the id
and the address, and the browser tab reads `<name> · WiCAN Pro`. The name is
the vehicle store's `name` (Quick Setup's Name field, 31 characters), read
from the status poll's `vehicle` summary: no new route, no new setting. No
current car = the pill as before, one line, and the plain tab title. A car
whose setup never finished carries a `not set up` chip beside its name.

Inside the pill, not beside it: measured on the real page, with the sleep
warning and pending changes showing the header has 164 px to spare at
1280 px and none at 1024 px, the width every phone gets (the viewport is
pinned to 1024). A second line costs no width (`.conn-pill.named`: the id
line drops to 11 px).

A click on the name opens a popover (`#cp-name-pop`: the field, the count,
the VIN, the stored cars with a link to Quick Setup's vehicle step). Set
name sends nothing: it stages the rename into the header's Submit button
(`store.veh = {key, name}`, counted and listed as "Car name"; the header
shows the staged name in italics). Submit sends
`PUT /api/autopid/vehicles/<key>` after the settings and restarts the
device even when no setting changed (Ali, 2026-11-10: the rename goes through
Submit and a restart like a setting, so the store file on the flash is
written once per submit, not once per edit). The stored name typed back
unstages the rename; Discard on the unsaved-changes dialog drops it
(`store.clear()`). Probe: `tools/webui_preview/probe_car_name.mjs`.

### CAN filters on Automate > Parameters (2026-11-14)

Ali: "allow users to add filters in vehicle specific and in Custom pids".
From the mock-up he chose a separate list under the PIDs of both tabs, the
vehicle's filters editable with more to add, the tab's switch covering its
filters, Test for a filter, and "Search" on the list's box.

A CAN filter is an entry of the tables' `filters[]` (autopid README
"Filters"): a frame the car sends by itself, a listen time, parameters
over the frame's data bytes. Until this date the page had no editor for
one. `filterTable(type)` in `web/index.html` builds the list of one tab:

- **Which tab.** A filter tagged `profile: true` is the vehicle's
  (`fltKind()`): what a profile brought (`profileToPids()`) and what Add
  CAN filter adds on Vehicle Specific. Choosing another profile replaces
  the tab's filters, as it replaces the vehicle-specific PIDs
  (`importProfile()`), and the staged-profile banner says so ("replace the
  CAN filters of this tab", "are removed (this profile has none)", "custom
  CAN filters are kept"). Every other filter is on Custom PIDs. The
  firmware gates each kind by the tab's switch.
- **A row.** Switch (`enabled`), Name, CAN ID, Listen (ms), the parameter
  count with the live value, Test, remove. `name` is the page's own key on
  a filter (the firmware has none); an empty field shows the single
  parameter's name or the ID and drops the key. The ID shows in hex
  (`fltHex()`: three digits or eight) and is read as the 4.x firmware's
  page read it (`fltParse()`, its `normalizeFrameIdInputToNumber`):
  `0x284` is hex, a plain number is decimal (`644`), letters without `0x`
  are hex (`1DA`); 1 to 0x1FFFFFFF. The field shows the hex reading at
  once, so a `284` meant as hex is seen as `0x11C` before Apply. A field
  the page cannot read as an ID is marked and stored as 0; such a filter
  stops Apply on the page (2026-11-23, below). The listen time is
  held to 50..60000. Opened: Group, Cycle (ms) with the group's rate as
  the placeholder, and the parameter table of a PID (switch, name,
  expression, unit, live value, since 2026-12-11 the arrow of the Class,
  Min and Max line, remove), `Add parameter`.
- **Kept as stored.** A row is never rewritten by being shown: a
  parameter's `mux_expr` / `mux_val` (a DBC file's multiplexed signal, named
  in the expression field's tooltip), its `class`, `min` and `max` while
  nobody edits them in their line (2026-12-11, below), and a filter in a
  shape the page does not know go back as they came.
- **A new filter** (`tbl.add()`): `NewFilter`, no ID yet, 1000 ms listen,
  a 5000 ms cycle, one parameter reading `B0` under a name no row of the
  tables has. The two figures are the 4.x firmware's: it listened for up
  to 1.1 s, which catches a frame sent once a second (the window ends at
  the first frame anyway), and read a parameter every 5 s when no period
  was given.
- **What the 4.x page had and this one does not:** a period per parameter
  (a filter's Cycle here) and a destination per parameter (Data
  Destinations sends the whole parameter set). Its Class, Min Value and
  Max Value per parameter had no field here until 2026-12-11 (kept as
  stored, as for a PID's parameters); they are a line of their own since
  (below).
- **Test** (`testFilter()`): `POST /api/autopid/test` with `filter` (the ID,
  the listen time, the expressions with their mux fields). The dialog is
  the PID's (`testModal()`, shared since this date): the exchange, the
  frame data as the expressions count it, the values, or the reason no
  frame came. Test without an ID asks nothing.
- **The tools above the PID list** drive both lists: the search box
  ("Search by name, request or parameter", a filter matched by its name,
  its ID or a parameter's name) and Expand all / Collapse all
  (`tbl.onSearch`, `tbl.onOpenAll`). Add CAN filter sits in the row of
  Apply Configuration, under the list; Add PID stays under the PIDs.
- **The explanation** is one info bubble beside the list's title
  (`FLT_INFO`, a text per tab that names the tab's switch), not text on the
  page.

Probe: `tools/webui_preview/probe_can_filters.mjs` (86 checks); on the
device `.\test.ps1 canfilters`, whose page leg is
`tools/testbench/obd/can_filters_page.mjs`.

**2026-12-11, Class, Min and Max of a parameter, for the PIDs and the CAN
filters alike.** Ali, on a CAN filter of his own: "looks like we don't have
class, unit and others like PIDs parameters?". No list of the page had a
field for a parameter's `class`, `min` or `max`: a profile, the scan (the
SAE table) or a DBC file brought them, the page sent them back as stored,
and a row typed in by hand could not get them. The 4.x page had the three
as columns of every parameter. From the mock-up (what each of the five
lists carries today, beside two ways to show the fields) he chose the
second line on demand.

- **The arrow** (`prmMore(pr, std)`, called by `pidRow` and `fltRow`).
  Every parameter row of the PID lists (Standard, Vehicle Specific, Custom)
  and of the CAN filters lists ends in a small arrow in front of the remove
  button. It opens a line under the row with Class, Min, Max and an info
  button. The arrow is in the primary colour (`.more.set`) when the
  parameter has a limit or a class other than `none`, and its tooltip then
  names them ("Show Class, Min and Max of this parameter: Class speed, Min
  0, Max 250"). The line's fields are built at its first opening, so a list
  of many rows carries no hidden fields, and it stays open when the list is
  built again (`prmOpen`, a WeakSet of the parameter objects).
- **Class** is a text field that suggests the classes a car's values have
  (`PRM_CLASSES`, one `datalist#prm-classes` for the page) and takes any
  other word: Home Assistant has many more, the integration checks the
  word, the firmware does not. Stored without blanks and in lower case; an
  emptied field removes the key.
- **Min and Max** are number fields (`step="any"`), stored as numbers; an
  emptied field removes the key. Min above Max marks both fields ("every
  value would be outside"); the table is still sent, the device takes it.
- **A field nobody touched goes back as stored.** A profile writes its
  limits as strings (`"0"`, `"105"`) and a class `"none"`; both stay so
  until the field is edited. Opening and closing a line stages nothing. A
  parameter's `type` (a profile's `binary_sensor`) has no field and stays
  as stored.
- **The bubble** (`PRM_INFO`) says what the three do: the class is the
  sensor's kind in Home Assistant and the dashboard tile's icon, Min and
  Max are the tile's range, and a decoded value outside them is dropped (a
  custom or vehicle-specific PID, a J1939 group, a CAN filter) or, for a
  standard OBD PID, set to the limit (the autopid component's
  `autopid_bounds.c`). The standard text goes to a standard row that is no
  J1939 group (`type==="std"&&!isPgn(pd)`).
- **Layout.** The parameter grid has a 30 px column for the arrow
  (`.prm`); the line (`.prm-more`) wraps a label with its field
  (`.pf`) and is one row high from 1024 px, the page's fixed viewport, up.

Probe: `tools/webui_preview/probe_param_class.mjs` (60 checks; on the page
before the change it stops at the first one: no arrow). On the device: the
legs p8 and p9 of the page leg of `.\test.ps1 canfilters` (a filter's
class and limits typed on the unit's own page are on the unit as numbers,
a reading above Max is dropped, a standard PID is set to its limit).

**2026-12-02, a reply that was not whole (GitHub issue #1114).** A PID reads
160 frames of a reply now (1280 bytes), and the test route answers `cut`
with a `note` for a reply that is longer still, and for one the OBD chip
ended early (autopid README, "A reply longer than a row reads").
`testModal()` shows the note in one line in the warning colour, the
firmware's own sentence with a capital first letter (`The reply is longer
than a row reads (...)`, `The reply ended early: 13 of 483 bytes came
(...)`); the values in front of the reply's end stand and the ones behind
it show `-`, as any value the reply did not give. The reply's bytes sit in
a box of their own that scrolls (132 px high), so 1280 of them do not push
the values off the dialog. No line for a reply that came whole, none for a
filter's test. Probe: `tools/webui_preview/probe_test_cut.mjs` (16 checks);
on the device `.\test.ps1 longreply` (the firmware's side).

**2026-11-26, a filter's Bus (components pull request 15, GitHub issue
#1078).** Since that pull request a filter listens on the bus it names
(`bus`: obd, ms, sw, ch, and `bus_kbps`; autopid README "A filter's `bus`"),
and the page could not write either word. A filter's detail now has the two
fields of a PID row beside Group and Cycle: **Bus** (the car's OBD protocol,
MS CAN, single-wire CAN, CH CAN, with the pins) and, on another bus than
the car's, **Bus speed** (the bus's usual speed first). The car's OBD
protocol writes neither word; another bus drops the speed chosen for the
bus before it. `BUSES`, `BUS_OWN`, `BUS_SPEEDS` and `BUS_NAME` moved out of
`pidTable()` so that both lists read them. Test carries the filter's bus
(`busArgs(f)` in `testFilter()`). A profile's filter brings its own `bus`
and `bus_kbps` (`profileToPids()`); the car's `bus`, which says where its
PIDs are asked, is not taken for a filter. A stored word that is no bus
reads as the car's OBD protocol and goes back as stored while nobody
touches the field. The two bubbles say it in a sentence (`FLT_INFO`), and
the note on Pause mode names these filters among what transmits nothing.
Probe: `tools/webui_preview/probe_filter_bus.mjs` (28 checks; on the page
before the change it stops at the first one: no such field).

**2026-11-23, a CAN filter without an ID stops Apply on the page.** A
user's report: on Standard PIDs, with seven scanned PIDs ticked, Apply
Configuration answered "Rejected: filter 0: frame_id required"; the same
PIDs added one by one after a reload went through. Reproduced on the bench
unit's own page (6.0.0-beta.14): one click on Add CAN filter on Custom PIDs
(a row with no ID yet), then Apply on Standard PIDs. Apply sends the tables
of every tab (`PUT /api/autopid/config` takes the whole configuration), the
device refuses it whole for a filter whose `frame_id` is not a number from
1 up, and it can name that filter by its position alone; the line showed
under a tab that has no CAN filters list. The reload dropped the unsaved
row, which is why the second try worked.

- **`saveCfg()` looks first.** A filter whose ID the page cannot read
  (`!Number(f.frame_id)`, the rule that marks the ID field) is not sent,
  and neither is anything else.
- **The page goes to the row** (`askFilterId()`): the filter's tab opens
  (Custom PIDs, or Vehicle Specific for a filter tagged `profile: true`)
  with the row open and the cursor in its ID field. When Apply was pressed
  on that tab the pane is not built again (`curFlt.ask()`: a staged
  profile's banner and its Discard live in the pane), and a search that
  hides the row does not hide it (`matches()`).
- **It says what is missing.** The line under the list (`.flt-ask`): "Not
  sent: the CAN filter NewFilter has no CAN ID. Enter the ID of the frame
  it reads, or remove the filter, then Apply Configuration again." It goes
  when the filter has an ID or is removed. The toast names the filter and
  its tab.
- **Raw Config sends the JSON as typed** (`saveCfg(true)`): there the
  device's own words name the JSON ("filter 2: frame_id required").
- **Not chosen:** leaving such a filter out of what Apply sends. A stored
  filter whose ID field was emptied would be deleted on the device without
  a word.

**2026-11-21, evening (Ali's decisions on the open points of #1075):**

- **The self-test asks first while AutoPID polls.** "Run the self-test"
  reads `/api/autopid`; with `stats.running` true a confirm dialog titled
  "AutoPID is active" says "AutoPID is polling the vehicle. It pauses for
  the self-test (about 2 seconds) and carries on afterwards." Cancel runs
  nothing and frees the button, Continue posts the test. No dialog when
  AutoPID does not poll. The pause itself is the device's (can_selftest
  README).
- **A chip that never answered reads "not checked: the chip did not
  answer"** on the card's state row (`fw.update.no_answer`), where it read
  "last update: ESP_ERR_TIMEOUT". Any other failed run keeps "last update:"
  and the error name.
- **A restart the device refuses is shown, not waited for.** `api()` puts the
  HTTP status on the error it throws (`e.status`); `restartNow()` shows a
  409's text as a toast and returns, and the two inline restarts (the
  Maintenance card's Reboot, the "reboot to apply" link) call it. A request
  that dies with the connection is still read as the restart itself.

Probe: `probe_diag.mjs` (46 checks).
### Share: a vehicle profile as a file for the public list (2026-12-15)

A user's request: the profile edited on the device as "a file ready to
download for a pull request". Ali chose the mock-up's option B: check, then
download (no account, no robot, nothing sent anywhere, nothing changed on
the branch `main`). The button sits beside Choose profile on Automate >
Parameters > Vehicle Specific and loads the on-demand chunk `web/share.js`
(`PAGES.__share.open()`, 9.3 KB gzipped).

The public list (`vehicle_profiles/**` and `.vehicle_profiles/params.json`
on `main`) keeps a profile in another form than the device does: a PID's
parameters are `{NAME: "expression"}`, and the unit, class, min and max come
from the NAME's entry in `params.json`, for every car. Two things therefore
go wrong without a word when a table is copied over by hand, and they are
what the dialog settles before Download opens:

- **A name the list does not know.** One of the list's names (with a
  suggestion by the words and the unit, never chosen by itself), or a new
  name with a description, a unit and a class. Three or more names that
  differ in their number alone (Cell1 to Cell96) are one item, and the
  list's numbered names that have room for them are offered
  (HV_C_V_001 to 096).
- **A unit that is not the list's** (mV here, V there): convert the
  expression in the file, or say that the value is in the list's unit
  already. `convert()` knows the plain scales and the two temperatures; for
  anything else, or where the result would pass the firmware's 95
  characters, it says that it cannot.

What else is in the file, and what is not:

- The browser saves `<make-model>.json`, and `params.json` as a whole with
  the new entries in their places when a name is new. That second file is
  the list's own text plus those lines, so the pull request shows only them.
- Custom PIDs are offered and not ticked (ticked when the Vehicle Specific
  tab is empty). A custom PID loses its tab, so the tab's init commands go
  out ahead of its own (not on another bus, as on the device) and its RX ID
  as the `ATCRA` it stands for.
- Left out and named in the dialog: rows and parameters that are switched
  off, J1939 groups, CAN filters on another bus (the list's schema has no
  place for a filter's bus) and multiplexed signals. Standard PIDs never go
  out.
- A few published profiles have a name in two PIDs; the page's import calls
  the second one `X_2` (`profileToPids()`). It goes out as `X` again, where
  the list does have that name twice, and the dialog says so.
- For a car that is in the list: what the file adds, changes and leaves out
  against the published profile. The device keeps 63 characters of a
  vehicle's name and four published names are longer, so a name that was cut
  is filled in whole from the list.

The two lists are read by the browser, not by the device. Without them the
dialog says that names and units are not checked, and the file can be saved
as it is.

A profile of the list that is made with `extends` (seven today) comes out
whole, not as the difference to its parent: the device has only the built
form.

Probe: `tools/webui_preview/probe_profile_share.mjs` (65 checks); with
`--list` it runs against a checkout of `main`, where every published profile
has to come out as it went in.

## Fault codes and the info bubble (2026-11-12)

The device's fault codes (`GET /api/faults`: `boot_errors`, `internal_ram_low`,
the logger's, and since 2026-11-12 the OBD chip's four) show in two places:
a red chip `N faults` in the header's connection pill (`#cp-faults`, from
`/api/status` `health.faults`; a click opens System Monitor) and the card
"Fault codes" on System Monitor (`PAGES.sysmon`): a table with the code, the
device's detail, the count and the first and last time seen, and `Clear
fault codes` behind a confirm (`POST /api/faults/clear`, every code). The
device stops counting a code, and writing it to the flash, at 10
(`capped` on the route): the Count cell then reads `10+`.

The table stays that lean on purpose (Ali, 2026-11-12, on a mock-up that put
a title, a paragraph and a severity on every row: "has too much information, I
prefer simple and clean design, if we want to add additional info add a
bubble"). What a code means is one click away instead: `faultCode()` puts a
small round button (`infoBtn()`, class `ibtn`) beside a code that has an
entry in `FAULT_INFO` (a title and two or three plain sentences: what
happened, what to do), and none beside a code the UI has no words for.

`infoBtn(label, title, text)` is the UI's info bubble, for any place that
needs more words than a row should carry:

- the bubble (`.ibubble`) is fixed to the viewport and appended to the
  body, so a table's scroll box (`.scroll`) cannot clip it; it opens under
  the button, or above it when there is no room, and is never wider than the
  screen
- one bubble at a time; the button again, another button, a click
  elsewhere, Escape, a scroll, a resize or a page change closes it
  (`closeBubble()`); a click inside does not, so its text can be selected
- the button carries `aria-label` and `aria-expanded`, the bubble
  `role="tooltip"`

A page that repaints on a timer must not repaint a card that holds such a
button while its data is unchanged: System Monitor refreshes every 2 s and
paints the fault card only when the fault list changed (`faultSig`), or an
open bubble would lose its button under the reader.

Probe: `tools/webui_preview/probe_faults.mjs` (`FAULTS PROBE PASS`).

## J2534 over the USB cable: where the page says it (2026-11-20)

A contributor could not get J2534 to work over the USB cable. Nothing was
broken: the connector ships in the Host role, where a PC sees only the
board's console ports, and the cable needs "Connector role" Device and
"USB device class" CDC serial on the USB page. The J2534 page did not say
so, and the USB page spoke of a network alone. Three small changes, no new
text on a page:

- the J2534 page has one info bubble in its header that names the two
  settings by the words of the USB page. In the header, not beside the
  status chips: the status block repaints every 4 s (the rule above), and
  the first version of this change lost its button there
- the role's help and its choice say "network or serial port" (`HELP.role`,
  the option label)
- the device class has a help text (`HELP.device_class`): what each class
  is to the PC, and that CDC serial is the COM port for a J2534 tool

Probe: `tools/webui_preview/probe_j2534_usb.mjs` (`J2534 USB PROBE PASS`,
12 checks; it keeps a bubble open across a repaint). The transport itself:
the firmware checkout's `tools/testbench/usb/j2534_serial_test.py`.

## App tokens under the admin password (2026-11-29, GitHub issue #1106)

With "Require a password" on, an app (the Home Assistant integration)
exchanges the admin password once for a key of its own, an app token
(`http_server_manager/README.md` "App tokens"). The page names the apps
that hold one and can sign one out. It sits where the password is set: All
Settings > Web server, one row "App tokens" under "Admin password"
(`appTokensFoot()`, appended to the group the way the Socket servers note
is).

- a row per app: its name, "made" and the time in the page's date form
  (`created` before 2020 reads "made before the device's clock was set"),
  and `Revoke` at the right edge of the row (a two-column grid: the button
  never drops under the name, on a phone neither). Nothing else: no use
  counter, no secret (the device has none to give)
- no app: one quiet line, "No app holds a token."
- what a token is, how an app gets one and that a new admin password signs
  every app out is in the info bubble beside the label (three sentences;
  the number of apps the device keeps comes from the list's `cap`)
- `Revoke` is an action of its own, not part of Submit: the page's
  confirmation ("Revoke app token", with the app's name), then `DELETE
  /api/auth/token?name=<name>` with the name through
  `encodeURIComponent`, a toast, and the list read again whatever the
  answer was. A refusal is told: 403 (the browser is signed in with an app
  token, which may revoke only itself) as "sign in with the admin
  password", anything else as `Revoke failed:` and the device's reason; a
  device that does not answer keeps the list as it was
- the list is read when the group is opened and after a revoke, not on a
  timer (an open bubble keeps its button)
- the page makes no token: an app asks for its own
- a device that does not answer `GET /api/auth/tokens` (the page in front
  of a firmware without the routes) gets no row at all

Probe: the firmware checkout's `tools/webui_preview/probe_app_tokens.mjs`
(`APP TOKENS PROBE PASS`, 27 checks, in Chrome through playwright because
the button's place is part of the claim; the mock's `appTokens`,
`appTokenDeletes` and `appTokenRefuse`).

## The security log, to read (2026-12-04)

The device files who signed in, what was refused, what was changed and
(2026-12-05) who downloaded trip data (`security_log/README.md`). The page
shows it and does nothing else with
it: All Settings > Security log has one row, "Records"
(`securityLogFoot()`, appended to the group the way the App tokens row is).

- the row says how many records of each kind the device holds ("4 sign-ins
  and refusals, 8 changes, 2 trip data records", the singular for one) and
  has one button, `View`, at the right edge. For the counts it asks for one
  record (`GET /api/security/log?limit=1`), not for the log. A firmware
  whose answer has no `data` count reads as 0 trip data records
- what is kept, how much (the answer's `capacity`), that a record never
  holds a password or a token, that a factory reset starts the log over and
  why a request over Bluetooth reads 127.0.0.1 is in the info bubble beside
  the label
- `View` reads the whole log once (`securityLogView()`) and opens a wide
  window: a filter (All, Sign-ins and refusals, Changes, Trip data: the
  device's three classes) and the records, newest first, in a list that
  scrolls inside the window. The filter works on what was read and asks the
  device nothing
- a trip data record says what it was in the owner's words (`SECLOG_DATA`):
  "Trip data downloaded: the logged values" for the export an app reads,
  "a GPS track" for a track, a log file by its name; "Trip data removed by
  the logger: the oldest log file, to make room for a new one" for the
  logger's own doing ("by the device itself"). A log file that somebody
  deleted ("Trip data deleted: dl_1764892800.db") and a format of the card
  ("SD card formatted (found: exfat)", with what the card was before) are
  changes and are listed under Changes
- a record is one row: what happened in words (`SECLOG_WORDS`, with the
  record's detail behind it; a settings change names the group as the page
  names it; a repeat says ", N times"), when, and from where (`from` and
  the sender's address, or the way in words when the record has none: over
  Bluetooth, at the console, with the button, by the device itself)
- a record filed before the clock was set carries no time: the row says
  "before the clock was set" with the start's number and the seconds into
  it, never a date of 1970
- an event name the page does not know (a newer firmware) is shown as
  "Event of a newer firmware"
- every text of a record goes onto the page as text. The detail of a
  refused cross-site request is the `Origin` that a stranger's page sent
- nothing in the window erases, edits or links: the four filter buttons
  and `Close`. The device has no route that would erase
- a read that fails when `View` is pressed is a toast, and no window opens
- a device that does not answer `GET /api/security/log` (the page in front
  of a firmware without the route) gets no row at all
- the group's own setting (`cli`, the console command) is an advanced one

Probe: the firmware checkout's `tools/webui_preview/probe_security_log.mjs`
(`SECURITY LOG PROBE PASS`, 48 checks, in Chrome through playwright because
the button's place and the list's scrolling on a phone are part of the
claim; the mock's `securityLog` and `securityLogReads`).

## What a change means for the owner's data (2026-12-05)

EN 18031 asks that the user is told about a change that affects the
protection or the privacy of personal information, with what changes and
how it affects that protection (UNM-1, UNM-2). The page does it in two
places.

**At Submit.** `store.apply()` asks `protectNotes(pending)` before its
dialog. `PROTECT` has one rule per settings group that can affect the
data. A rule compares the stored document (read at that moment) with the
staged one and adds a note per change: what changes, what that means, and
whether the change opens something or records or sends more (`lower`).
The dialog shows the notes under "What this changes for your data"
(`protectList()`, a `lower` note in the warning colours) between the
restart sentence and the buttons. With no note the dialog is the plain one
it was. With sleep off, the dialog with the tick carries the notes too.
Nothing has to be ticked for a note: it informs, the buttons stay Cancel
and Continue.

| Group | A note for |
|---|---|
| `http_server_manager` | "Require a password" on or off (not where the password is mandatory: the switch has no say there) |
| `socket_manager`, `j2534_server` | a port switched on or off, opened to every network or taken back to WiCAN's own WiFi and USB (`protectPort()`) |
| `log_sinks` | the device log over TCP (on, off, its reach), over UDP (on, another address, off), to the SD card (on, off) |
| `ble_manager` | Bluetooth on or off, a new passkey, "Secure connections only" on or off; since 2026-12-05 the pairing window: the notes for "on" and for a new passkey say that pairing opens by itself for N minutes after the restart (when it will), and a change that leaves pairing always open (the window set to 0, "Remember paired phones" off) or brings the window back has a note of its own |
| `wifi_manager` | a new access point password; a network made trusted or untrusted; a new network to join when the page asks for no password |
| `vpn_manager` | the VPN on or off |
| `data_logger` | the logger on or off; while it is on, the polled values and the CAN frames each on or off |
| `data_destinations` | a destination that is new, switched on or has another address; one that is gone or switched off |
| `mqtt_manager` | a broker to connect to (new, or another address), none any more |
| `ha_webhooks` | the pushes on (or to another address), off |
| `fw_update` | developer mode on or off (only in a firmware that checks signatures: `signing` of `/api/ota/status`); the automatic check off or on |

Rules of the texts: a name that came from outside (a network's name, a
destination's name, an address) goes onto the page as text; an address is
shown as its host, never whole (a webhook's id and a key in a query stay
out); a password or a passkey is never shown; a hidden value, which the
device serves as `""` or `null`, counts as changed when the staged one is
not empty. A group the device does not answer for adds nothing: its save
fails a moment later and says why.

Changes that do not go through Submit say it in their own dialog: the
admin password (who is signed out), an app token revoked, the factory
reset (what goes), the SD card's format, a backup restored. Quick Setup
saves without the Submit dialog; its review screen has the two lines that
apply there: "The car's values go to this broker" (with "not encrypted on
the way (mqtt://)" when so) and, under a new home network on a device
that asks for no password, "This page asks for no password".

**At the next visit.** A change the owner did not make at this page (an
app that took a token, another computer, the console, the device itself
installing a firmware) is in the security log's change class. At its start
the page asks for the newest change (`changesCheck()`,
`GET /api/security/log?class=change&limit=1`) and compares its number with
the mark this browser keeps for this device (`localStorage`,
`wican-seen-<device id>`). Newer changes whose sender is not this browser
(`who` is not the answer's `you`) are counted in a chip in the header, "3
changes since your last visit" (`#chgnote`). A click opens the security log
on Changes with those records marked "new" and, under each, what it means
for the data (`seclogEffect()`: `SECLOG_EFFECT` per event, and for a
settings change of a group of the table above "This group decides ...",
`PROTECT_GROUPS`). Then the mark is the newest change and the chip goes.

- a browser's first visit sets the mark and shows nothing
- changes that came from this browser's own address move the mark without
  a word: they were announced when they were made
- a record without a sender (the console, the button, the device itself)
  always counts
- a log that started over (its next number is not above the mark: a
  factory reset) counts all of its changes
- a firmware whose answer has no `you`, or that has no security log, gets
  no chip
- a list that cannot be read when the chip is pressed is a toast; the chip
  and the mark stay

Limits: the mark is the browser's (another browser, or one whose storage
was emptied, starts anew and shows nothing); two computers behind one
address look alike to the device, so a change from the other one moves the
mark like an own one; a settings record names the group, not the key, so
the list says what the group decides and not which switch moved.

Probe: the firmware checkout's `tools/webui_preview/probe_change_notice.mjs`
(`CHANGE NOTICE PROBE PASS`, 57 checks, in Chrome through playwright; the
mock's `securityLogYou`).

## The factory reset's dialog (2026-12-04)

System > Maintenance > Factory Reset asked for the word in a browser
prompt. It is a dialog of the page now (`factoryResetDialog(sd)`), because
the reset has an option:

- the first paragraph says what goes (all settings and everything stored
  on WiCAN) and, while the option is not ticked, "The SD card is kept."
- one tick box, off: "Also erase what WiCAN wrote to the SD card, and its
  backup key". That is the full reset, for a WiCAN that changes hands. The
  detail is in the info bubble beside it: what goes from the card (logs,
  GPX tracks, recorded CAN frames, device logs, backup copies), that the
  owner's own files stay, what losing the key means for a backup that was
  kept, and that files are deleted, not overwritten
- with the box ticked and no card that WiCAN reads in the slot
  (`GET /api/sdcard`, `state` other than `mounted`), one more line says
  that only the key is erased and that a card put in later is not touched
- the word `factory-reset` is typed into a field; the `Factory Reset`
  button (right-aligned, red) is off until the field holds exactly that
  word, spaces around it aside
- the request carries `"full": true` only when the box is ticked; an
  unticked box sends no `full` at all, so the page in front of an older
  firmware still resets
- `Cancel`, Escape and a click beside the dialog send nothing; the dialog
  opens fresh every time (not ticked, the field empty)

Probe: the firmware checkout's `tools/webui_preview/probe_factory_reset.mjs`
(`FACTORY RESET PROBE PASS`, 29 checks, in Chrome through playwright: the
dialog's fit on a phone with its extra line is part of the claim; the
mock's `factoryResets` and the preset `sd`). On a unit the request is the
firmware's stage `fullreset`; the dialog itself was not driven on a unit.

## The admin password: the login form and the password dialog (2026-12-04)

The device keeps a salted hash of the admin password and hands a browser
that logs in a session cookie (`http_server_manager/README.md` "Admin
password"). Until then the page had no login of its own: the browser's
Basic prompt did the job, and the password was a field of the Web server
group, staged with Submit.

**The login form.** `boot()` asks `GET /api/auth/state` first. A device
that asks for a password this browser has not shown gets the login form
(`loginShow()`) over everything, and nothing else is asked: no status
poll, no page. The device serves the page's own files without a login, so
the form can load at all.

- one field and `Log in` at the right edge under it; a hidden user name
  field (`admin`) so a password manager files the password under a name;
  `autocomplete="current-password"`
- `POST /api/auth/login`: 200 reloads the page (the cookie is set by the
  device, `HttpOnly`: no script reads it); 401 says "Wrong password.";
  429 says that this device has to wait. A `retry_after` in either answer
  is counted down on the button (`Log in (4 s)`), which stays disabled
  meanwhile; 409 (the password was switched off meanwhile) reloads
- every request of the page to its device carries `X-WiCAN-Page: 1` (a
  wrapper around `fetch`): the device then answers a 401 without the Basic
  challenge, so the browser's own prompt never comes up in front of the
  form. A 401 on any route while the page is open (the login ended: a
  restart, an hour without a request, a new password set elsewhere) brings
  the form back by itself
- `Log out` is a button in the header beside the theme button, shown only
  while this browser is logged in with a session (`how` = `session`):
  `POST /api/auth/logout`, then a reload, which shows the form
- a firmware without `/api/auth/state` is asked nothing: no form, no
  button, the browser's prompt as before
- **on a phone** (2026-12-18): this form, "Set the admin password" and "Set
  up this WiCAN" are read at the phone's own width. The page keeps its fixed
  1024 px viewport for everything else, and these three came up as small as
  the rest of it, for somebody who holds the phone for the first time with
  this device. `formViewport()` sets the viewport to the device's width
  while one of them is on the screen (each of them ends in a reload, which
  brings the page's own viewport back), and the rules under
  `@media(max-width:600px)` give them 16 px fields of 44 px height (a
  smaller font makes iOS zoom in). A form higher than the screen starts at
  its top and scrolls (`place-items:safe center`)

**The password row.** All Settings > Web server has a row "Admin password"
between "Require a password" and "App tokens" (`adminPasswordFoot()`):
one line ("A password is set." or "No password is set. “Require a
password” does nothing until one is.") and one button at the right edge,
`Set password` or `Change password`. The password is no field of the form
and is never part of Submit.

- the dialog (`passwordDialog()`): the new password twice, and the current
  one first while the device asks for a password. The length rule comes
  from the device's `min_length` and is checked before anything is sent,
  as is that the two are the same
- `POST /api/auth/password`: 200 closes the dialog with a toast
  ("Password set" / "Password changed"); a wrong current password (403)
  and a wait (429, counted down on the button) are told in the dialog
- a new password signs every app and every other browser out: the row
  says so in the dialog's text, and the App tokens list under it is read
  again. This browser stays logged in; when the password was set on an
  open device with the switch already on, the page logs in with the new
  password by itself
- a device without the route gets no row

Probe: `tools/webui_preview/probe_login.mjs` (`LOGIN PROBE PASS`, 29
checks, in Chrome through playwright: the form covers the page and nothing
is asked behind it, the countdown, login and logout across the page's own
reload, the dialog with and without the current password, the buttons at
the right edge on a desktop and on a phone, a login the device no longer
knows, a firmware without the routes; the mock's `auth`, `authPosts` and
`authGated`). It found two things on its first runs: the form's message
line had taken the box of the page's `.note` class (it has its own class
now, `.pwnote`), and the hidden `Log out` button was on the screen all the
same, because the header buttons' `display` beats the `hidden` attribute
(`#logoutbtn[hidden]{display:none}`; the probe asks what is on the screen,
not the attribute).

**A firmware that makes the password mandatory: the first password.** `GET
/api/auth/state` says `mandatory` on a firmware built with the first-use
rules (`http_server_manager/README.md` "A mandatory password"; every
release has them since 6.0.0-beta.19). The page then differs in three places:

- **no password stored yet** (`authFirst()`: `mandatory` and not
  `password_set`): `boot()` shows the form "Set the admin password"
  (`firstShow()`) where the login form would be, over everything, and asks
  nothing else, because the device answers 401 to every other route. One
  sentence says why ("This WiCAN shows nothing until it has an admin
  password. This page and every app ask for it. 8 characters at least."),
  the password twice (`autocomplete="new-password"`, the hidden user name
  `admin` as in the login form), `Set password` at the right edge. The
  length and that the two are the same are checked before anything is
  sent. `POST /api/auth/password` with `new` alone; on 200 the page logs
  in with the new password and reloads into the device's page. A 403
  (somebody set a password meanwhile) reloads, which shows the login form;
  any other answer is told under the fields. A 401 on a route while the
  page is open brings this form, not the login form, while the state is
  the first-password one
- **All Settings > Web server** has no "Require a password" switch
  (`opts.hide` of `settingsForm`): the device ignores it. The row "Admin
  password" says "A password is set. It can be changed, not removed."
- **the password dialog** asks for the current password whenever one is
  stored, whatever the stored switch says

Probe: `tools/webui_preview/probe_first_password.mjs` (`FIRST PASSWORD
PROBE PASS`, 20 checks, on a desktop and on a phone: the form covers the
page and nothing is asked behind it, the two checks before sending, the
one request with the new password alone and the login across the reload,
the row without the switch, the dialog with the current password, a stored
password without a login gives the login form and not this one, and a
plain firmware shows none of it; the mock's `auth` preset `mandatory`).

**A device that is not set up: the setup form.** In a firmware with the
factory default mode (`first_setup/README.md`; the same build option) a
device whose access point still has the factory password starts its page
for one purpose. `GET /api/auth/state` says `"setup":true`, and `boot()`
shows `setupShow()` before anything else, in the login form's place
(`#login[data-setup]`), in three views:

- **the form** "Set up this WiCAN": one sentence ("WiCAN starts no Wi-Fi
  and no service until its passwords are set. Nothing is stored before you
  press its button."), the Wi-Fi password twice and the admin password
  twice (each label with an info bubble that says what the password is
  for), the line "The setup closes in m:ss unless it is used." and
  `Continue` at the right edge. The lengths (`ap_min` to `admin_max` of
  `GET /api/setup/state`) and that each pair is the same are checked before
  anything is sent; every other rule is the device's, and its refusal (400)
  is told under the fields. With `admin_set` the admin part is not shown
  and not sent
- **the step** "Press the button on WiCAN", after `POST
  /api/setup/passwords` answered 200: the page waits. `Change the
  passwords` goes back to the form (what was sent stays in the device
  until other passwords replace it or the window closes)
- **the end**: "Stored" (the device said `stored`: it restarts, its Wi-Fi
  has the new password, and the text says to join again and log in), "The
  setup has closed" (the form was open and the device is gone) or "WiCAN
  does not answer" (the same while the page waited for the button: the text
  covers both ways it can have ended)

The page reads `GET /api/setup/state` every 3 s, and that is also what
keeps the window open while somebody is at the form: the device's clock
counts requests to the setup routes. Three reads without an answer end the
form. No other route is asked: the device answers 403 to all of them.

Probe: `tools/webui_preview/probe_factory_setup.mjs` (`FACTORY SETUP PROBE
PASS`, 44 checks, on a desktop and on a phone: the form and its checks, the
device's refusal, the bubble above the form, the press step, change and
send again, stored, a device that has an admin password, a page loaded
while the device waits for the button, a store that failed, a device that
is gone in either step, one missed read, that a device in normal use
and one that waits for its first password show none of it, the three forms
at a phone's width, and Quick Setup after the restart (below); the mock's
preset `setup`).

**Quick Setup follows** (2026-12-18). Quick Setup opened by itself while the
access point had the factory password. The setup form replaces that password
first, so on a firmware with these rules it never did, and the owner of a
new device landed on the Status page. The form now leaves a mark in the
browser when the device took the passwords (`setupNext(true)`, the
localStorage key `wican-setup-next`: the tab is often closed while the phone
changes networks), and the next page without a section opens Quick Setup.
The mark goes when Quick Setup is skipped, left or applied. It belongs to
the address it was set at, the access point's: somebody who comes back over
the home network is not sent there.

## HTTPS: two settings, the way over, the fingerprint (2026-12-05)

The device also answers at `https://` with a certificate it made for itself
(`http_server_manager/README.md` "HTTPS"). The page's part sits in All
Settings > Web server, above "Admin password":

- **Two settings**, staged and sent with Submit like any other: "HTTPS"
  (a switch, on) and "Plain http from the home network" (`Answered` or
  `Sent on to https`). Their help texts say what each does and that WiCAN's
  own Wi-Fi and the USB link are always answered in clear.
- **A row "Encrypted connection"** (`httpsFoot()`, read from
  `GET /api/auth/state`, its member `https`): one line that says which of
  four states holds ("HTTPS is off: the page and the API are served in
  clear only.", "HTTPS is on and did not start. The device log says why.",
  "This page is on an encrypted connection.", "HTTPS is on. This page was
  opened in clear."), and in the last case a button "Open over https" at
  the right edge: a link to the same address with `https://` (and the port
  when it is not 443), which keeps the page's place.
- **A row "Certificate fingerprint"**: the SHA-256 fingerprint in a code
  box that wraps, a Copy button at the right edge, and a bubble ("Is this
  really my WiCAN?") that says why the browser warns once and what to
  compare. No row without a fingerprint, and neither row on a firmware
  without HTTPS (the state has no `https`). Looking stages nothing.
- **The Submit dialog says what a change means** (`PROTECT`, the notes
  above the list of changes): HTTPS switched off (a warning: the admin
  password can be read on the home network), switched on (the browser
  warns once, compare the fingerprint), plain http sent on to https (an app
  that only speaks http stops working there), plain http answered again (a
  warning).
- **A page in clear that the device sends on moves by itself**
  (`followToHttps()`). With "Sent on to https" every request of a page that
  was opened in clear fails, because a page may not follow a redirect to
  another scheme. The reconnect path asks `/api/auth/state` without
  following; an answer that is a redirect moves the page to the same
  address with `https://`. Once in 15 s at most, never while the device
  answers, never in the preview.

Probe: `tools/webui_preview/probe_https.mjs` (`HTTPS PROBE PASS`, in Chrome
over the mock API on a local http server, a desktop and a phone: where the
two rows sit, that the link and the Copy button end at the right edge and
the group adds nothing to the page's width, the four states of the line, a
port other than 443 in the link, no fingerprint row without a fingerprint,
no row on a firmware without HTTPS, nothing staged by looking, the four
Submit notes with their colours, and the move to https).

## A server's certificate: why it was refused, and the dates (2026-12-08)

The EU cybersecurity list's item C6: the firmware checks the dates of a
server's certificate and says which "no" its certificate check gave
(cert_manager's README, "The certificate check of the TLS clients"). Three
places on the pages follow, none of them with a new control.

- **The Home Assistant card** (`PUSH_FAIL` in `web/index.html`, the table
  behind the "Last failure" line of 2026-11-22: a line, a bubble title and
  a bubble text per reason word of `failures` in `GET /api/webhook`). New
  words: `cert_name` ("the server's certificate is for another name"),
  `cert_expired` ("... has expired"; the bubble says to renew it and, if it
  is good, to look at the clock on the Status page, because a clock that
  runs ahead makes every certificate read as expired), `cert_future` ("...
  is not valid yet"; the bubble points at a clock that runs behind).
  `cert_untrusted` now also stands for a certificate that is not under the
  CA selected on the card, so its bubble names both; `cert` is what is left
  ("was not accepted", the code names it). A word the page does not know
  still gets a line.
- **The Updates card** (`FETCH_TEXT` / `fetchText()` in `web/fwupdate.js`):
  a failed check whose `last_check.error` is one of the five certificate
  words reads as a sentence ("check failed 1 min ago (the update server's
  certificate has expired, or WiCAN's clock runs ahead)"); every other code
  is printed as it comes, as before.
- **The Certificates card** (`certDatesNote()`): while `dates.judged` of
  `GET /api/certs` is false it carries ONE warn note: the clock is not set,
  so the dates of a server's certificate are not checked yet, connections
  still work, a certificate that ran out before `dates.floor` is refused all
  the same, and the dates are checked as soon as the time is known. No note
  while the dates are judged (the normal state), none on a firmware that
  sends no `dates`. The Status page's Clock row is unchanged: the note
  lives where certificates are.

Probes over the mock (`tools/webui_preview`): `probe_cert_dates.mjs`
(`CERT DATES PROBE PASS`, the card with and without a clock, without a
floor day, on an older firmware), `probe_push_reason.mjs` (a scene per
certificate word, the bubble and the code with the check's flags),
`probe_fw_update.mjs` (the five sentences of the check line). On the
device the words come from `.\test.ps1 pushfail` and `.\test.ps1 tlsout`.

## The battery warning, the short wake and rules that run asleep (2026-12-10)

Ali's decisions of that day (sleep_manager's README, "The short wake and
the battery alerts"; event_manager's, "While the unit sleeps"): everything
off by default, a warning where the user switches it on, details in the
info bubble, nothing applied before Submit.

- **Power Saving.** One switch, "Warn me when the battery is low"
  (`batt_alert`), shown whether sleep mode is on or off (the battery
  protection works either way), and "Warn below (V)" (`batt_alert_mv`)
  under it while the switch is on. Under Advanced: "Between two wakes to
  send (min)" (`wake_gap_min`) and "Wake the car only above (V)"
  (`car_wake_mv`). The help texts say what a wake costs. The state line
  gains a chip "battery low" while the warning stands. The note on the
  battery protection (the 11.90 V floor) ends with "It last acted on
  <date> at X V (N times in all)." once it has acted (`protect` on
  `/api/sleep`).
- **A banner where the protection acted.** `protectBanner(st)`: while
  `protect.active`, the Status page and Power Saving say "The battery
  protection acted: the battery was at X V on <date>, and WiCAN went to
  sleep to spare it. This goes away once the battery is back at the wake-up
  voltage." Status reads `/api/sleep` for it once per visit.
- **Rules that run asleep are named on Power Saving.** A warn banner: "2
  rules run while WiCAN sleeps (name, name), and may wake the car. A rule
  that sends wakes WiCAN for a moment, and every wake uses the car's
  battery." with a link to Automate > Rules. This is Ali's rule that a
  sleep-related feature is flagged on that page when it is on.
- **The rule editor** (Automate > Rules). The action's class comes from
  `GET /api/events/actions` (`asleep`: `no`, `local`, `net`, `car`;
  `actCls()`), nothing is hard-coded. For every class but `no` the editor
  has a row "Asleep" with the switch "Runs while WiCAN sleeps" / "Does not
  run while WiCAN sleeps", an info bubble whose text depends on the class
  (`SLEEP_INFO`: nothing is woken for a local action; a short wake, the
  gap and the battery limits for a network action; the car for a car
  action) and, switched on, the line "WiCAN wakes for a moment each time,
  and every wake uses the car's battery." For the class `car` a second row
  "Car" with "May wake the car" / "May not wake the car" and "This action
  talks to the car, so the rule needs it. A woken car can use far more
  battery than WiCAN does." Changing the action drops `asleep` when the
  new one cannot run asleep and `wake_car` when it does not reach the car;
  Done refuses a car action with `asleep` and without `wake_car` (the
  device's validation says the same at PUT time). The rule list tags such
  a rule " · asleep" or " · asleep, may wake the car".
- **Two new triggers** in the editor's list: "The battery is low (the
  Power Saving warning)" (`battery.low`) and "The battery protection acts"
  (`battery.protect`), with their sentences.
- **The short wake on the bar.** While `short_wake` is true the sleep bar
  on every page reads "WiCAN woke only to send a message and sleeps again
  once it is sent.", counts `short_wake_s` down and has the button "Keep
  awake" (a hold: the wake becomes a normal one, toast "WiCAN stays
  awake"); the dialog that asks one minute before a sleep does not come up
  in a short wake, and the offline pill then says "WiCAN went back to
  sleep (it had woken only to send a message)". "Last
  wake-up" on Status reads "Short wake from sleep to send a battery warning
  or a rule's message" for the restart reason `alert_wake`.
- **The last low-battery warning stays on Power Saving**: one note on
  the Sleep Mode card, "Last low-battery warning: 12.05 V on (date, time)",
  from `battery_low_last` of `GET /api/sleep`, shown while the device has
  a record of one (the chip "battery low" goes when the battery is back;
  the record stays until the device loses power). No note without one.
- Cost: index.html 637,636 to 644,485 characters, the built page (minified
  and gzipped) 162,547 to 164,439 (1.9 KB) bytes. Probe: `tools/webui_preview/probe_sleep_rules.mjs` in
  the firmware repo (38 checks, `SLEEP RULES PROBE PASS`), against
  `mock_api.js` (the sleep status fields, the two sources, the actions'
  classes).

## Secrets the device does not return (2026-12-03)

The settings route hides four keys besides the passwords since 2026-12-03
(`settings_manager/HTTP_API.md`): the Bluetooth passkey (a number, served as
`null`), the dongle's SIM PIN and the two webhook addresses (served as `""`).
The schema form engine (`formRow`) shows them the way it shows a password:

- **The SIM PIN** joined `SECRET` (the name test): a masked field with
  "show" and the placeholder "unchanged, type to replace".
- **The webhook addresses** are in `HIDDEN_AT` (by component and key, because
  "url" is no secret anywhere else): the same placeholder, typed in clear.
- **The passkey** is in `HIDDEN_NUM`: the number field shows the placeholder
  and sends `null` while nothing is typed. Before, an emptied number field
  sent 0, which is the passkey 000000.
- **Remove.** A blank keeps the stored value, so blanking a field no longer
  removes it. The three text fields (`REMOVABLE`) have a Remove button: the
  key is left out of the save and the device puts its default (empty) in.
  The placeholder then reads "Will be removed when saved"; typing after it
  takes the Remove back.

What a person loses: the stored passkey, PIN and addresses cannot be read
back on the page (the Home Assistant card still prints the registered
address under "Webhook stats", from `GET /api/webhook`).

Test: `tools/webui_preview/probe_hidden_secrets.mjs` (`HIDDEN SECRETS PROBE
PASS`, 26 checks over the mock, which hides and keeps these keys the way the
device does): each field empty with the placeholder, the stored value not on
the page, an untouched save sends back what was served and the mock keeps
its own, a typed value replaces it, a passkey typed and blanked again is
`null` and never 0, Remove leaves the key out of the PUT.

## The pairing row (2026-12-05)

A new phone pairs only while pairing is open (`ble_manager/README.md`, "The
pairing window"). The Bluetooth card says where pairing stands and lets the
owner open it, in one row under the pairing note (`data-key="ble_pair_note"`,
its own row: `data-own="1"`). It is shown while Bluetooth is on in the form
and running on the device, and the device's `GET /api/ble` has
`pairing_left_s` (a firmware without the window gets no row).

| State (`GET /api/ble`) | Text | Button (right-aligned) |
|---|---|---|
| closed (`pairing_enabled` false) | "A new phone can pair only while pairing is open. A phone that is already paired connects as before." and an info bubble "About pairing" (what opens it, how long, the device's button, one phone an opening) | "Pair a new device": `POST /api/ble/pairing {"open":true}` |
| open, with time left | "Pairing is open for 4 min 12 s: connect with the phone and type the passkey. The first phone that pairs closes it." The time counts down each second, and at 0 the row asks the device again | "Close pairing": `{"open":false}` |
| open with no time to count (no window: `pairing_window_min` 0, or "Remember paired phones" off) | "Pairing is always open: no pairing window is set. Anybody in radio range can try the passkey." | "Close pairing" (it stays closed until it is opened again or the device restarts) |

The buttons act at once and stage nothing (they change no setting); the
answer is a toast, and a device that says no ("Bluetooth is off") is a
toast with its words. Two settings sit in the card's advanced part:
"Pairing window (minutes)" (`pairing_window_min`) and "Open pairing by
itself" (`pairing_at_boot`, the old "Pairing at boot" under the words for
what it does now), each with a help text.

The Submit dialog's notes for the Bluetooth group know the window (the
table in "What a change means for the owner's data" above), and the security log's
list has words for the new event (`SECLOG_WORDS.ble_pairing`: "Bluetooth
pairing opened", with its effect line in `SECLOG_EFFECT`).

Test: the firmware checkout's `tools/webui_preview/probe_pairing_window.mjs`
(`PAIRING WINDOW PROBE PASS`, 38 checks over the mock, which takes
`window.__mockBle.pairing = { open, left_s }`, `window_s` and `no_window`
and lists the posts in `__mockState.blePairing`).

## The Bluetooth passkey note and the pairing note (2026-12-04)

Item A7 of the EU cybersecurity list: the device refuses Bluetooth on with
the factory passkey 123456, and failed pairings cost a growing wait
(`ble_manager/README.md`, "A passkey of the owner's and the pairing
guard"). The Bluetooth card (`bleForm()`) says both where the person is,
with two notes spliced in right under the passkey field:

- **The passkey note** (`data-key="ble_key_note"`, a warning): shown while
  Bluetooth is on in the form and the passkey would be 123456. The
  settings serve the passkey as `null`, so the page cannot see the stored
  one: it asks `GET /api/ble` (`passkey_factory`) and shows the note when
  the field is untouched and the device says so, or when 123456 is typed.
  The button "Suggest a passkey" (right-aligned) puts a random number into
  the field and stages it: `crypto.getRandomValues`, 100000 to 999999 (no
  leading zero that could get lost on the way to the phone), never 123456,
  without the bias of a plain modulo. Nothing is applied by the button:
  the person reads the number, and Submit stores it. The field's help text
  says that the factory code is not accepted while Bluetooth is on, and
  that a new code unpairs every phone.
- A Submit that still carries 123456 is refused by the device, and its
  words reach the person through the usual toast ("Apply failed:
  Bluetooth: Bluetooth needs a passkey of your own: ..."). The change
  stays staged.
- **The pairing note** (`data-key="ble_guard_note"`, a warning): shown from
  the third failed pairing in a row (`pair_failed` of `GET /api/ble`; the
  first two cost nothing and a person who mistypes once is not told off).
  It says how many failed, how long WiCAN waits before it listens to a new
  pairing again (`pair_wait_s` as seconds, minutes or hours), and that a
  phone that is already paired connects as before. While a wait runs, the
  button "Allow pairing now" (right-aligned) posts
  `/api/ble/pairing/reset` and repaints; it stages nothing.

**A fault found on the way, fixed in `settingsForm`.** The form's own
`sync()` judged every row of the card by the schema's keys and the
`visible` list. The notes a card splices in between the fields are no key
of the schema, so a click on Show advanced (which calls `sync()` and not
the card's `onDirty`) hid the Lean note and the data-pipe note of the
Bluetooth card until the next change of a field, and under the memory
profile Custom (every key visible) it showed them without a reason.
A card that shows and hides such a row by itself now says so on the row
(`row.dataset.own = "1"`, the Bluetooth card's four notes), and `sync()`
leaves that row alone. A spliced row without the mark is judged like a
field, as before: the logger card names its filter rows in `visible` and
relies on it. Red before the change in `probe_blekey.mjs` (6 checks),
green after. The first form of the fix (leave every row alone that is no
key of the schema) broke exactly that logger card, and
`probe_logger.mjs` said so with 4 red checks: a change in `settingsForm`
is checked against every probe, not against the card it was made for.

Test: `tools/webui_preview/probe_blekey.mjs` (`BLE KEY PROBE PASS`, 50
checks over the mock, which refuses a save the way the device does and
takes `window.__mockBle = { pair_failed, pair_wait_s }` for the guard): a
new device (no note while off, the note with the button when switched on,
the device's refusal on the page, the suggestion 41 times in range and
staged, 123456 typed, a passkey of the owner's stored), a device with its
own passkey (no note, Show advanced under every memory profile), a device
from before the rule (the note at load, a save of another field refused),
the pairing note (none at two failures, the words and the three units of
the wait, the reset, the wait that is over, Bluetooth off).

## The new-car bar (2026-10-26)

Ali set a device up on the simulator (two standard PIDs chosen), took it to
his car, and the Dashboard was empty with no word: the car answered as a new
one, became current with its rows stored off, and his two rows stayed with
the simulator's entry. The identity rule stays (two cars of one make can
share an ECU set); the page says so now. The status poll's `vehicle` summary
(`dev_status_manager/HTTP_API.md`) drives it:

- **The bar** (`#vehbar`, under the header on every page but Quick Setup;
  `paintVehBar()` from the status poll and the router): up while the current
  car's setup never finished (`pending`) and the store holds another car.
  The lead "WiCAN is reading a car it was not set up for.", the sentence
  naming the car ("(no VIN)" when it has none) and what to do, then **Set
  up this car** (`#/setup/vehicle`, where Forget and "Same car as..." live)
  and **Not now** (per car key in this browser: `localStorage
  wican-veh-seen`).
- **The Dashboard** carries the same word as a banner above the tiles
  (`#dash-vehnote`, painted by the same function), since that is where the
  empty tiles are; Not now on the bar leaves it.
- Probe: `probe_newcar.mjs` (the fork from the Dashboard, the wizard without
  the bar, one pending car alone, a set-up car current). Bench:
  `tools/testbench/obd/autopid_newcar_bench.py`.

## The ECU flash lock bar (2026-11-30)

A script that flashes an ECU locks the device from its point of no return
(`script_engine`, meatpi-components pull request 18). A run that fails
there, or a restart in the middle, keeps the vehicle bus locked: no
polling, no OBD app. Until this bar the page said nothing of it and the way
out was a POST by hand.

- **The bar** (`#flashbar`, under the header on every page, Quick Setup
  included; `paintFlashBar()`): up while `GET /api/scripts/status?brief=1`
  says a lock other than `idle`. `refreshFlashLock()` asks at the page's
  start, every 30 s from the status poll, and at once when the device comes
  back (`setConn()`); one small request, no log lines. A device without the
  route (a 404) shows nothing.
- **`failed`, `recovery`** (the fault kind): "An ECU flash did not finish
  ("label"). The vehicle bus is locked: no polling and no OBD apps until
  the flashing tool recovers it, or you release the lock." and one button
  at the right, **Release…**. It opens a dialog (`flashReleaseDialog()`)
  that names the flash, says the ECU may not start and points at the tool's
  recovery first; **Release the lock** posts `/api/scripts/release
  {"ack": true}`. A reply with `record_kept` (the record could not be
  erased: open for this start only) gets a dialog with the device's own
  sentence, not a toast that passes; a refusal is shown in the device's
  words.
- **`committed`** (the warning kind, no button): "A script is writing an ECU
  ("label"). Settings cannot be saved and WiCAN cannot be restarted until
  it ends.", which is why a Save answers 423 at that moment.
- The label is the script's own text: it goes into the page as text, never
  as markup.
- Probe: `probe_flash_lock.mjs` (42 checks). On a unit:
  `.\test.ps1 flashlock` in the firmware repository.

## On-demand page chunks (2026-09-07)

The main page must not grow (meatpi: "we cannot increase the size of the
web UI"), so a heavy, rarely opened page can ship as its own chunk:
`web/scripts.js` is minified (rjsmin) and gzipped by `gzip_asset.py` at
build time, embedded next to `index.html.gz` and served at
`/ui/scripts.js` (`web_ui_v2.c` asset table, `application/javascript`,
`Content-Encoding: gzip`). `index.html` keeps a four-line stub
(`PAGES.scripts`) that `loadScript()`s the chunk the first time the page
opens and then calls `PAGES.__scripts`; the chunk is a classic script, so
it shares the page's global scope (`h`, `page`, `tabbedPage`,
`settingsForm`, `api`, `UI_RES`, …), injects its own CSS and registers its
library in `UI_RES`. Sizes at the split: index.html.gz 84.6 KB (84.4 KB
before the Scripts work; the stub, nav entry, icons and dictionary lines
are the difference), scripts.js.gz 8.5 KB. `make_preview.py` inlines every
chunk after the app script so the jsdom probes run it (the stub sees
`PAGES.__scripts` already defined and never fetches). To add another
chunk: a `web/<name>.js` that sets `PAGES.__<name>`, a stub in
`index.html`, one more custom command + embed in `CMakeLists.txt`, one
more asset row in `web_ui_v2.c`, and its name in `make_preview.py`'s
chunk list. Chunks today: `scripts.js` (Scripts), `files.js` (File
Manager) and `monitor.js` (CAN Monitor, 2026-09-07), `setup.js` (Quick Setup, 2026-10-01)
and `backup.js` (the configuration backup cards of System > Maintenance,
2026-10-11; a chunk that is not a page: the System page loads it and
appends its cards), `fwupdate.js` (the Updates card of System > Firmware
update, 2026-10-18, the same pattern), `diag.js` (the OBD chip and CAN
self-test cards of System > Maintenance, 2026-10-28, the same pattern),
`share.js` (the Share dialog of Automate > Parameters, 2026-12-15: loaded
by its button).

## Firmware updates (2026-10-18, `internal/TASK_fw_update.md`)

Downloads go over WiFi only (Ali, 2026-10-19): on the dongle's mobile
connection the card lists the updates under a warning banner and both
Update buttons stay disabled with the reason as their tooltip; there is no
cellular setting and no dialog that allows a mobile download.

System > Firmware update opens with the **Updates** card from
`web/fwupdate.js` over `GET /api/fw_update` (fw_update/HTTP_API.md): the
legend tools carry "checked N ago" and **Check now** (`POST
/api/fw_update/check`); one row per product (the ESPNetLink row, since
2026-10-19, is the relay's: the dongle's reported version with a USB or
WiFi chip, what its own release list offers, **Release notes** for
`target=dongle`, **Update dongle** behind a dialog that says how the
image travels and that internet through the dongle pauses for about a
minute, `Needs a USB flash` with a docs link for a dongle firmware
without an update route, `No ESPNetLink dongle is connected` when none
is known; its job words name the dongle and the transport, Cancel
disappears once the push started, the outcome reads `Dongle updated to
X (sent in N s)` or a danger banner with the cause and Try again) with
the installed version (its build as
the tooltip, a `Development build` chip when the string is a git describe,
`withdrawn` when the manifest yanked it), a second line "6.1.0 available,
2026-10-20, <summary>" or the reason (Up to date, the stepping stone the
channel does not carry, Needs a USB flash), and at the right edge **Release
notes** (the modal renders the device-proxied markdown with `mdLite`:
headings, lists, bold, inline code, https links; everything escaped) and
**Update** (`POST /api/fw_update/install {target:"self", version}`), which
asks first when the layout verdict is `wipe` (the dialog names the erased
partitions, points at the backup, "Install and erase") and when the uplink
is the dongle's mobile connection (`allow_cellular`). A running job shows
its bar and phase under the rows with **Cancel** (`POST /api/fw_update/abort`),
polled every 2 s; `rebooting` hands over to the page's reconnect screen.
`last_result` paints the outcome after the restart: verifying (10 min or a
planned restart), verified, rolled back (danger, with Try again) or did not
start. The `fw_update` settings form sits under the rows (staged; the
global Submit changes applies it with the restart); `base_url` and
`cert_set` are advanced. The old upload card is **Manual update**, below.
The About page shows the build (`/api/info.fw_build`) and the partition
under the version. Mock scenes: `__mockPreset.fw` = `up_to_date |
available | step | wipe | serial | cellular | job | rolled_back |
no_manifest | yanked`; probe `probe_fw_update.mjs` (`FW UPDATE PROBE PASS`).

## Pages

DEVICE: **Quick Setup** (2026-10-01, chunk `web/setup.js`, `TASK_quick_setup.md` in the
app repo): the first-run wizard. Opens by itself while the access point still has the
factory password, and after the setup form of a firmware with the first-use rules ("Quick
Setup follows" above) (`route()` sends an empty hash to `#/setup`; "Skip setup for now" is a
sessionStorage flag), later from the first sidebar entry or System > Maintenance; the
sidebar hides while it runs (`#app.setup-focus`). Ten screens on a step rail in two
halves: safety rules (three acknowledgements, and a note that says whether this page asks
for a password, from `pwAsked()`), use case (three tiles: Home Assistant, own
MQTT broker, and "Just connect WiCAN to my WiFi" since 2026-10-07 (Ali; it was a small
radio under the tiles before): chosen, the details step is skipped and leaves the rail
(`hide` on the step, the numbers follow), Review has no Home Assistant row, Checks and Done
no Home Assistant card; OBD apps / ABRP / logger greyed as later work), details (the HACS
install steps for the WiCAN integration, or the broker form), AP password (8 to 63,
never `@meatpi#`; a device with its own password may keep it, and is then not told to write
a new one down), home WiFi (scan via
`/api/wifi/scan`, one row per SSID with the strongest signal, `auth_mode`, OPEN networks
cannot be chosen, blank password keeps the stored one for the same SSID; since 2026-10-06
Continue is **Test and continue**: `POST /api/wifi/try` joins the network with the typed
credentials before anything is saved, the page polls `GET /api/wifi/try` once a second with
a 3 s abort per poll (the AP blinks while the radio changes channel, and a page over the
station loses the device for the trial; the page's offline-to-online re-route rebuilds the
step, which picks a running test up from `W.testing`), a pass goes straight to Review with
"Password accepted · <ip>" on the Home WiFi row, a failure stays with its card (password:
the field marked, reason N; not_found; no_ip; refused; timeout; lost contact), Test again,
and a quiet Continue anyway ("Test failed · continuing anyway" on Review, an amber circle);
a pass is remembered for those very credentials, a blank password that keeps the stored one
needs no test, a device in access point only mode skips the test with a note; since
2026-10-08 the POST carries the scan row's `channel` (0 for a hand-typed name) so the
station scans that one channel and the access point's clients see the announced switch
within a second instead of three seconds of silence; **the phone's mobile data** (Ali,
2026-10-08, "ask the user to shut down his 5G/4G before they continue": when the page rides
the access point, `onAp()`, the settings' `ap_ip`): the first screen asks for mobile data
off before the three rules (the two pauses ahead, Settings > Mobile data or Cellular, a
computer has nothing to turn off), and Test and continue opens the page's popup once per
visit (the phone icon, "Make sure mobile data is off on this phone", the why with the
network's and the access point's names, where the switch is, one Continue that starts the
test; a tap beside it closes it without testing; Ali asked for the popup after seeing a tick
on his phone); the Trying card says the phone may drop off the access point for a few
seconds and rejoin by itself; **after it joins** (Ali, 2026-10-07): Station only, recommended and the default on a fresh device, or
Access point + Station, which reveals "turn the access point off while WiCAN is on X",
ticked by default (`wifi_manager.mode` sta / apsta, `ap_auto_disable`); a configured device
already running AP + Station with a network keeps that choice as the default of a re-run;
the choice is free because a station that cannot join is never a lockout: a 5 s press of
the button is button_manager's config mode, the configured access point up for 10 minutes,
and the wizard says so wherever it used to promise the access point), **USB devices**
(2026-10-07, Ali: "quick setup for usb devices such as espnetlink, usb to ethernet and gps";
mock https://claude.ai/code/artifact/14acea5f-2625-4728-8ce3-8e64bb4a26bd): the host side of
the connector is on by default, so the step reads what is plugged in live, before the
restart: `/api/usb`, `/api/espnetlink`, `/api/usb/acm` and `/api/gps` every 3 s
(`usbLive()` / `usbKind()`: an adapter by the Ethernet driver with a known id, the dongle by
the link task's state or 303a:4007, a receiver by the enumerated `device` (u-blox 1546, or a
GPS/GNSS product name: `/api/usb` reports the enumerated device for any class since the same
night, and `/api/usb/acm` says whether it is read (`reading`) and as what (`mode` nmea for a
receiver streaming NMEA, parsed by usb_acm_cli)), else unknown / none);
three information tiles with the found one lit "Found", one card (`usbSummary()`, shared with
Checks and Done) and the one question the device has, default = the device's setting:
ESPNetLink **USB Ethernet (recommended, `usb_rndis`)** with the note that a GPS that never
gets a fix this way wants WiFi modem, or WiFi modem (a dongle already paired keeps the mode
it was paired with), plus the SIM's APN asked on its own (2026-10-28, `apnSection()`: "Your
SIM's APN" with where the provider publishes it, a live verdict under the field from the
dongle's health, refreshed with the connector poll: Online with the APN or on the dongle's
default, Not online yet with the APN named as the usual reason, Waiting for the PIN; the
username and password folded as rarely needed; the SIM PIN row above it when the SIM asks;
until then "Carrier settings (optional)" folded the APN away and a Simbase SIM stayed on the
dongle's default APN; the `espnetlink.apn` / `apn_user` / `apn_password` / `sim_pin` settings
the pairing pass writes to the dongle in every mode); under the dongle card the basics as rows
in the same box (`nlRows()`, `.qs-nlcard`):
SIM (found / not found with what to do / PIN locked, dongle api 8; a dongle without the key
counts as found when attached), network and type, signal in dBm with a word (good above -65,
fair to -80, weak below with the antenna hint), internet with the carrier address, GPS (fix
with satellites, or the sky hint plus the switch-to-WiFi-modem hint on USB Ethernet), APN;
no SIM turns the card to a warning and leaves out the rows that need one. Adapter: internet
over the cable only when WiFi is down (the default) or always (`prefer_usb_route`). GPS
receiver: nothing to ask; a fresh device says it is read after the restart (the save turns
`usb_acm_cli.enabled` on). A connector in device mode offers to switch it back to host at the
restart. Nothing plugged in is a plain Continue. The save carries only what changed
(`espnetlink` enabled / mode / carrier, `usb_host_manager` route preference or host role,
`usb_acm_cli` enabled); Review gets a USB connector row only when there is something to say
(`usbReview()`); Checks and Done read the routes again, so a page that arrived by the link
shows the same card (the pairing's own extra restart is named on it)), Review and
restart (a checklist since 2026-10-07, Ali's sketch after "the location of the green pills
looks off or random": `.qs-rv`, a circle per row (the rail's own: green check = settled by
this save, empty = comes after the restart, amber = a warning), the title in a column of
its own, the value with its short attributes beside it and the verdict or note under it,
joined by middle dots, no pills; the mode on the rows and in the steps: "off after the
restart, hold the button 5 s to bring it up when needed" / "off while WiCAN is on X, back
whenever X is lost"; `store.commit()`: PUT wifi_manager mode sta or apsta (+
`ap_auto_disable` as ticked) + station + `sta_trusted` + AP password, optionally
mqtt_manager + a data_destinations `~/autopid` row, one submit); then, from the address
link `http://<address>/#/setup/checks` on the home network (no mDNS name anywhere in the
wizard since 2026-10-07, Ali: "it's simpler to just use IP"; the address is the connection
test's, usually the same after the restart (same MAC, same lease), else the live station
address when the device is already on that network (a re-run), else the card says the
address is not known yet, that this page shows it as soon as WiCAN joins while the phone
stays on the access point, and that the router's device list shows WiCAN as `wican_<id>`,
its DHCP host name (`routerName()`)): Reconnect (the link, Open WiCAN and Copy link; the
live card watches TWO places since 2026-10-06: the page's own origin, for a phone or PC
that stays on the access point (join status, the station address), and the address, with
a no-CORS `fetch` of `/api/info` every 3 s once the restart has had 12 s, for the phone
that moved to the home WiFi by itself (the AP password changed, or the access point went
off once WiCAN joined), which leaves the page's origin out of reach for good; when the
address answers the card says so and offers `Continue on <ssid>` as a button to the link
(never a jump on a timer, Ali's call: this screen is the user's only map and the back
button cannot return to it, and an opaque answer cannot prove it is WiCAN), and a success
popup comes up once per visit (Ali, 2026-10-07: "popup when the device is connected to the
desired network and ask the user to press"; `.qs-pop`: a large green check, "WiCAN
successfully connected to X", the address and the link, ONE button `Continue on X` with the
open-in-new mark, the only way on; a tap beside it closes it and the card keeps the same
button); the popup also comes when the page's origin stays reachable and the device
reports the join after the restart's time (then it says to join X first when the phone is
still on the access point); until then
the card says what to do meanwhile, and after 40 s points at the way back with the
wrong-password hint: the access point for AP + Station, the router's device list and the
5 s button for Station only; the page pill reads "WiCAN's access point is out of reach
from here" on that screen instead of "Device offline"), Checks (WiFi with the address and
the router's name for it / the access point: "off: Station only" with the button, "off
while WiCAN is on X" for the auto choice, else secured or factory password / Home
Assistant via `GET /api/webhook` / MQTT via `bits.mqtt_connected`, polled every 3 s, Fix
links back into the earlier steps; the mode read from `/api/settings/wifi_manager` after
the restart's reload), Vehicle (second pass, 2026-10-01 evening: DETECT
first, profile last. Since 2026-10-26 the step asks which car it is before that ("1. Which
car is this?"), and the detection carries the chosen profile along: its name, the protocol
of its first `ATSP`, its init and three requests (`probeCmds()`: since 2026-11-10 the
profile's first three MANUFACTURER requests, each with its own init, because the job uses
them only after the standard requests stayed silent; a profile of standard rows only sends
those). The step's words say what the job does: standard requests on each CAN protocol
first, the profile's own requests for a car that answers none; since 2026-11-27 the
protocol phase names SAE J1850 and the K-line too, which the job asks behind CAN. A
detection the device refuses to start (409: the bus guard's sentence, or another job on
the chip) asked the car nothing, and the banner says that since the same day: "WiCAN did
not ask the car." with the refusal's sentence and "Nothing was sent to the vehicle."
(`W.scanStatus.refused`), where every failure read "The car did not answer" with the
ignition and the plug as the advice (GitHub issue #1022). Probe:
`probe_profile_first.mjs` in the firmware repo. "Detect my vehicle" = `POST /api/autopid/vehicles/detect` (falls back to
`POST /api/autopid/std_scan` on older firmware), the phases protocol / vin / pids from
`GET /api/autopid/std_scan`, then the result card from `/std_scan/result` + the store
`GET /api/autopid/vehicles` (VIN or "identified by its ECUs", detected protocol, PID
count, a name field defaulting to the VIN's manufacturer + last 4; the facts as muted text
beside the values, no pills, 2026-10-07), a "Welcome back" card for a known car;
**2. Standard PIDs** (2026-10-07, Ali: the scan found what the car answers, the user
chooses what WiCAN reads): Choose PIDs opens the page's standard-PID picker
(`pickStdRows()` in index.html, the one Automate > Parameters opens on a scan: a scrollable
list, tick | request | name | unit, Select all, Clear, a count, Add selected), nothing
ticked for a new car, a car SET UP before comes with its current rows ticked
(`W.stdDefault` = the config's std rows after the scan, since a re-scan keeps a known car's
own tables; `W.stdPick` once the picker was used), none is allowed and Continue does not
wait for it. A car the store has but whose setup never finished (`pending_profile`: the
device stored its rows at the detection, nobody chose them) starts with none like a new car
(2026-10-09, after Ali's "none chosen, later all enabled": a page reload between the
detection and Finish, then Detect again, had pre-ticked every stored row); the card's
Standard PIDs row says "N chosen" / "none chosen yet"; a J1939-only
vehicle has no requests and no section 2; then the profile as section 3: suggestions
filtered by the VIN's manufacturer code (the `WMI`
table in setup.js), the shared `vehicleProfilePicker()` for the rest, "keep it without a
profile", a protocol-mismatch warning when the profile's init names another protocol than
the detected one, and **Test profile**: one `POST /api/autopid/test` per profile PID
(init chain, type specific, the shifted expressions) shown in a modal, one row per
parameter with value / unit / request, a summary chip, Use this profile. The store list
("Vehicles this WiCAN knows") with Current / Profile pending chips and Forget
(`DELETE /api/autopid/vehicles/<key>`). Finish = `PUT /api/autopid/vehicles/<key>` {name,
profile, specific_init} (empty profile = the chosen standard PIDs only), `PUT
/api/autopid/config` with the standard rows cut to the chosen ones (the firmware stored
every row the scan found under a new car; a chosen row the config lacks is added from the
scan, one row per request, so a request the profile already carries is not added twice; a
car switch snapshots the result into the car's file, so the choice comes back with the car;
since 2026-10-09 a chosen row loses a stored `enabled: false` (the firmware stores a new
car's rows off, every one: nothing reads until ticked), and a Finish without a detection this
session with nothing chosen cuts the standard rows of a car whose setup never finished,
while a car set up before keeps its rows), the profile's rows via `profileToPids()` and, since 2026-10-27, its passive CAN `filters` (tagged `profile`, in place of the last profile's; hand-made filters stay; Test profile names them, nothing to request for them), custom rows kept, staged
autopid {enabled, std_protocol "0", vehicle, specific_init} through `store.commit()`),
Battery and sleep (2026-10-01 night, Ali:
the Power Saving pair measured on the car. `GET /api/battery` once a second into a 90 s SVG
trace; the charging voltage is captured by itself from six stable readings at or above
13.3 V (a smart alternator: a 0.4 V climb then 12 s stable, or "Use the current reading"),
key-off is noticed as two readings 0.5 V under it and the rest is taken once ten readings
sit within 0.04 V (60 s cap); the pure `pwrRecommend()` makes sleep = resting + 0.3 V and
wake = sleep + 0.2 V capped at charging minus 0.4 V, two range sliders keep a 0.1 V band,
warnings for a wake above charging / a sleep under resting / small margins; under 9 V = a
desk on USB, the step explains and keeps the current pair; the skip is a real button since
2026-10-06 (Ali), `Skip, keep the defaults (13.1 / 13.2 V)` beside Continue. Finish stages
`sleep_manager` {enabled, sleep_mv, wake_mv} (wake_mv only when the schema has it:
sleep_manager v3). Reading the car's Finish de-duplicates parameter names across the config
it PUTs (`_2`, `_3`, a toast): the firmware refuses a repeat, and a file written by the old
SAE table could carry one (the loader repairs those since the same day; this is the belt).
Every battery voltage shows ONE decimal (Ali). The Reading the car step quotes the
measured pair; Done lists it), Reading the car (2026-10-01 night: the
autopid polling rules in plain words, prefilled from the device: poll rate 1/2/5/10/custom s
= the default group's `period_ms` in the live config with the rows on the old default
inheriting it (a fresh device gets the recommended 5 s, a device already polling keeps
its rate), `min_event_interval_ms` as "report a change at most every N s", when the car is
off = pause with Power Saving (`pause_follow_sleep`, the sleep voltage quoted from
`/api/settings/sleep_manager`) / below a chosen voltage (`pause_below_mv`, 12 to 14.5 V) /
never (battery warning), `pause_mode` as "while paused, also stop listening", the Standard
PIDs switch reading the vehicle step's choice ("The N of the M the scan found that you
chose"; off and greyed with none chosen; on once a pick was made this session even when the
device has the standard set off, 2026-10-09) and the vehicle-specific one (greyed without a
profile); the Custom PIDs switch left the wizard on 2026-10-07 (Ali) and `custom_enabled`
stays as the device has it; trouble codes (`dtc_enabled` + `dtc_scan_period_min`); Finish
lives here now and stages it all),
Done (addresses, states, the reading rules, the sleep-off note, where to go next). Wizard state lives in the
chunk; the second half rebuilds from device state. Probes: `probe_setup.mjs`, `probe_std_choice.mjs` (2026-10-09: the standard PIDs stay the user's choice through a reload, a re-detection, a skipped detection and a Finish from the URL).
· Status (stat cards + network/system tables; a Quick Setup pointer while AutoPID is off) · Settings (WiFi/AP
· Station & Bluetooth w/ scan · CAN · MQTT) · Automate (autopid
polling switch + pause rules · PID groups with their own
switch/init/protocol · Home Assistant webhook · Data destinations (the `data_destinations` table: MQTT / HTTP / HTTPS + cert set / ABRP rows with auth, live counters from `/api/destinations`, Test per row, one-time import of the older timer-rule destinations; 2026-09-19) · PID
table/scan/vehicle-profile/raw-config) · Power Saving · Logger (per-stream status · gate ·
newest files · settings split per stream) · Dashboard (state chips · group switches + poll stats · sparkline
tiles over the parameter's own min/max, with the PID and the value's age ·
Customise: per-tile widget / range / warnings / width / hide, drag order,
layout file on the device, uPlot charts cached under cache/www, chart history
backfilled from the logger's JSON-lines stream) ·
**CAN Monitor** (2026-09-07, built after Ali's Claude Design "WiCAN PRO
Monitor": sub-tabs Monitor · Trace · Settings; Monitor = ID filter, Pause,
Clear, a RECEIVE list grouped by CAN-ID (type chips STD/EXT/RTR, DLC, bytes
with the changed ones lit, ASCII, cycle, count; sortable, drag-resizable
columns; click a row for the decode panel: DBC signals from the device's
loaded .dbc files decoded with the firmware's bit rules, else the raw
frame) and a TRANSMIT list (on/off, ID, type, DLC, data, cycle, count,
trigger on an RX ID, comment; Send/edit/delete; context menu with
cut/copy/paste/clear + CAN ID and data byte formats; Space/Insert/Enter/
Delete/Ctrl+X/C/V/Shift+Esc); Trace = newest-first buffer with record/
stop, size, CSV, bus errors as error rows; Settings = DEVICE, CAN
INTERFACE (bit rate, mode, the wiring check + one-click enable; CAN FD
shown as unavailable), DECODING (DBC files, upload), SETTINGS FILE
(save/load JSON); status bar connected · bus · load · rx/s · frames · err ·
TEC/REC; page-header connection chip + Connect/Disconnect. Speaks **slcan
over `/ws/can`**; chunk `web/monitor.js`) · Terminal (console `/ws/cli` or
ELM327 `/ws/obd`) · Advanced (IMU only: radio arbitration moved to Settings,
WiFi on 2026-09-07, no OBD chip card
since 2026-09-07)
· System (reboot · backup/restore · restart history · factory reset ·
**Certificates** (cert_manager sets: list w/ part flags, per-part PEM
upload via raw `/api/certs/upload?set&type`, NOT the api() JSON
wrapper: delete w/ confirm; key material is write-only by design; the
MQTT and Home Assistant `cert_set` fields become dropdowns fed from
`/api/certs` via `certSetPicker()`, which MUST share the settingsForm's
staged values object) · OTA with progress) · VPN (settings + keygen +
debug) · **USB** (connector role/uplink status · **ESPNetLink Status**
= legacy-usb_host-tab parity: LTE + GPS panels + full-JSON `<details>`,
polled from the dongle's own `lte -j` / `gps -p -j` console over
`/api/usb/acm/cmd` at the legacy cadences [GPS 5 s, LTE 15 s]; falls
back to the cached AGNSS position when there's no live fix · ESPNetLink
Console for manual commands, serialized against the poll via a shared
`nlBusy` latch so they never 409 each other) · About.
TOOLS: Trouble Codes (scan/describe/clear + databases) · DBC Signals ·
Rules & Events · **Scripts** (2026-09-07: Editor · Examples · Reference ·
Settings, the Editor tab is a full-width "Stored scripts" table (name,
size, Open · Run · Download · Delete per row, the open one highlighted;
meatpi: a stacked side list was not intuitive) above an editor card whose
header names the open file and carries the Saved / Unsaved / Running
chip; scripts are files under `/data/scripts` created, opened, saved,
renamed, run, checked, downloaded and deleted in the browser; Run sends the
editor's text inline (saves and runs by name past the 8 KB inline cap),
Check compiles only; output lines that name `string:<line>:` are
jump-to-line links and a matching hint from the firmware's `errors` table
shows under the output; CodeMirror 5 (highlighting via a simple-mode
Berry grammar, line numbers, bracket matching, autocomplete of the
bindings + globals + keywords, Ctrl-S / Ctrl-Enter / Ctrl-Space /
Ctrl-/) is an on-demand library in the same `UI_RES` registry as uPlot
and sql.js: nine files under `cache/www`, a plain textarea until it is
installed; the Examples gallery and the whole Reference (bindings with
Insert, globals, a Berry primer, the rule recipe, error hints, limits)
are rendered from `GET /api/scripts/reference` + `/examples`, so the page
never drifts from the bindings; CodeMirror runs with its own `wican`
theme so the tokens take the page's colour variables in both light and
dark mode (its stock palette is light-only); the scripting settings
(enable switch, runtime budget, ECU-flashing gate) have their own tab and
go through the header Submit like every setting) · UDS Tool · J2534 ·
**File Manager** (2026-09-07: storage cards, breadcrumb + deep links,
filter/sort, multi-select delete, drag-and-drop upload with progress, text
preview, in-use marking; chunk `web/files.js`) · Logs · System Monitor
(tasks/CPU/heap/temp, the device fault codes) · All Settings
(every component).

## Connections card (Settings page: the bridge builder)

**The list of CAN IDs of a row (`can_ids`, 2026-11-30; Ali chose the layout with a button).** A row with the CAN bus has a
button at the right edge of its second line: `CAN IDs: All`, or `CAN IDs: <entries>` in the primary tint when a list is set.
A click opens the field under the row (`.bridsbox`): the heading with an info bubble (`CANIDS_INFO`), the list as typed, a
line that counts the entries while typing or says why the text is no list, and Clear. `canIdsCheck()` reads the list as the
firmware does (`can_manager/can_id_list.c`) and answers in the same words; a list that does not read opens its field by
itself, shows `CAN IDs: check`, and holds the staging back like every other error of the card. The list is a key of the
row: read from the device, written back by `compile()` for rows of the CAN bus when it is not empty, and kept in the row
while the interface is switched to the OBD chip and back. The second line of every row was regrouped the same day: each
label and its field are one group (`.brf`), so a wrapped line never parts them. Probe: `probe_can_ids.mjs`
(`CAN IDS PROBE PASS`, 28 checks).

**Who a row's port answers ("Reachable from", 2026-12-04, `socket_manager`'s `allow_lan`).** A TCP or UDP server asks for
no password, so it answers WiCAN's own access point and the USB link, and other networks only when its `allow_lan` is on
(`socket_manager/README.md` "Who a server answers"). A TCP or UDP row shows that beside its port: a select with "WiCAN's
own WiFi and USB" and "Every network WiCAN is on" (`BR_REACH`), and an info bubble with the reason and the risk
(`REACH_INFO`). The row's value is its own once it has one, else what the server on its port holds, else off (`lanOf()`);
two rows on one port move together. `compile()` writes `allow_lan` only where the server says something else, so opening
the page stages nothing, and a slot taken over from a server that was switched off does not keep that server's answer
under a row that shows the default. Under the row: "N attempts to reach this port from another network were refused since
the last restart" from `GET /api/sockets` (`stats.refused_lan`), only while the row is not opened. All Settings shows the
same key per server as "Expose on LAN" (the label J2534 had) and the log tail's `tcp_allow_lan` as "TCP sink on every
network" with a help text.

**An edit that is taken back is taken out of the stage (2026-12-04).** `stage()` staged a list when it differed from what
the page had read and did nothing when it was the same again, so the first edit stayed staged: a port set to "Every
network" and back was still opened by the Submit while its row showed the opposite, and the same held for a port number
or a WebSocket path changed and changed back, since the card exists. The card now keeps what the device holds (`held`,
taken before the staged edits are laid over it) and unstages a component whose compiled list equals it. Probe:
`probe_reach.mjs` (`REACH PROBE PASS`, 30 checks; the check "a choice that is taken back is not left staged" was red before
the change).

Pure settings composition, ZERO firmware surface: each row is
[interface ▾] ⇄ [connection ▾] with contextual fields (TCP/UDP → port,
WebSocket → path, CAN → protocol raw/slcan/gvret/realdash) + enabled +
Add (max 4). Compiles into `bridge_manager.bridges` AND maintains the
backing `socket_manager.servers` (reuse by proto+port, else allocate a
free/disabled slot, name `tcp<port>`) / `websocket_manager.channels`
(reuse by path, name `ws_<path>`). Client-side guards: single-consumer rule, port and
`/ws/` path validation, slot caps, "CAN bus disabled" hint. Bridges it
can't model (hand-made relay pairings) show as a "custom bridge" line
with a pointer to All Settings and a Remove button. Everything applies
through the header Submit (reboot-to-apply).

2026-10-29 (the field report in `internal/unable-to-save-config`: two
rows to UDP servers that no longer existed locked a device out of every
settings page and could not be removed):

- the card stages NOTHING until the user edits a row (the shortcut from
  the Socket servers card counts as an edit): the compiled list differs
  from the stored one in order and in the a/b side for a device set up
  elsewhere, and a stage on open carried a list the user never touched
  into every later Submit, from any page;
- a row whose connection side is a jack the device does not have: a name
  of the card's own form (`tcp3300`, `udp3333`) is read back into an
  editable row with a banner ("udp3333 does not exist on this device ...
  Submit re-creates it as UDP 3333, or remove the connection") and the
  row's trash button; any other name stays a custom bridge line with the
  device's `reason` from `/api/bridges` when it has one, and Remove;
- a bridge the device reports as not running (`/api/bridges` `reason`)
  says so under its row;
- `store.apply()`: a refused PUT names its settings group in the toast
  ("Apply failed: Bridges: ...").

The firmware side of the same report: `bridge_manager` no longer refuses
a bridge whose endpoint is not registered yet (a server and its bridge
travel in one submit; a stranded row degrades alone with a W line and
the reason). Bench: `.\test.ps1 connections` (the page leg in Chrome:
`tools/testbench/system/connections_ui_check.mjs`).

## Preview + tests WITHOUT a device: `tools/webui_preview/` (2026-07-13)

The committed harness mocks the whole `/api` + `/ws` surface in-page:

```
cd tools/webui_preview
python make_preview.py     # extracts all 34 components' settings field
                           # tables from the C sources into mocks, and
                           # injects mock_api.js into index.html
start preview.html         # clickable in any browser, zero device
npm i jsdom                # once
node smoke.mjs             # every route, assert 0 JS errors + non-empty view
node probe_automate.mjs    # interaction probe: Automate + Rules editor flows
node probe_destinations.mjs # Automate > Data destinations: rows, options per type, Test, import
node probe_adv.mjs         # advanced-gating visibility probe
```

Last run (2026-07-13): smoke 23 routes 0 errors; automate probe 16/16
(card order, essentials-only gating, scan→results-modal→dedup-merge,
rule-editor modal). The preview is also publishable as a claude.ai
artifact for review. Against a REAL device instead:
`cd components/web_ui_v2/web && python -m http.server 8000` then
`http://localhost:8000/?api=http://<dut-ip>`.
