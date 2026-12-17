# script_engine

Berry scripting for WiCAN: a stored script (`/data/scripts/<name>.be`) or
inline source runs on the engine's own PSRAM-stack runner task against
the device bindings (UDS/OBD requests, a claimed multi-step conversation,
raw CAN, trouble codes, events) with a runtime budget and a kill switch.
The bindings ARE the scripting API; there is no privileged path (design:
`event_manager/SCRIPTING.md`).

Settings (`script_engine`, reboot-to-apply): `enabled` (default **off**),
`max_runtime_ms` (100 to 3600000 since 2026-11-27, was 120000; default
10 s; above 120000 it counts for async runs alone: a run that is not async
holds its caller, the web server's one task included, and stops at 120000,
`se_run_budget_ms()`, 2026-11-30),
`allow_reflash` (default off: gates UDS 0x34 to 0x37, `obd_transfer_file` and
every `flash_*` binding that transmits), `exclusive` (default
**on**, 2026-09-16: from a script's first ECU access to the end of the run
AutoPID polling and DTC scans stay off the bus: obd_gate's diagnostics
hold, independent of the UDS Tool's switch), `cli`.

## The engine describes itself (2026-09-07)

The web UI's Scripts page (editor · examples · reference) renders what
the firmware reports, so the page never drifts from the bindings:

| Route | What |
|---|---|
| `GET /api/scripts/reference` | `{language, enabled, allow_reflash, limits{src_max,file_max,out_max,sleep_max_ms,name_max,resp_max_bytes,max_runtime_ms}, groups[{id,title}], bindings[{name,sig,group,ret,doc,ex}], globals[{name,doc}], primer[{title,code,note}], errors[{match,hint}], rules{action,with,event}}` |
| `GET /api/scripts/examples` | `{examples:[{id,title,desc,needs,level,size}]}`: the gallery |
| `GET /api/scripts/examples?id=` | one example's Berry source (`text/plain`; 404 unknown): the same handler as the list |
| `POST /api/scripts/check {src}` | compile only → `{ok}` or `{ok:false,error:"syntax_error: string:3: …"}` |

`script_engine_doc.c` holds the reference tables (one line per binding,
the readable globals, a Berry primer, hints keyed on error-message
substrings) and `script_engine_examples.c` the example programs. Both are
PURE and host-tested (`host_test/main/test_doc.c`): every binding must be
documented in a known group with a signature that names it, every example
must be a valid script name under the inline cap. The function table in
`script_engine_bind.c` is cross-checked against the docs at boot
(`se_bindings_selfcheck()` logs any binding without a reference line, or
vice versa). **Adding a binding = one line in each table.** Every example
is run on the bench against the ECU simulator; keep them runnable.

## Run surface

| Route | What |
|---|---|
| `GET /api/scripts` | `{scripts:[{name,size}], dir, busy, enabled, max_runtime_ms}` |
| `POST /api/scripts/run {src}` or `{name}` | run inline source (≤ 8 KB) or a stored script → `{ok, output}` (output ≤ 4 KB, `ERROR: <type>: <message>` + Berry's stack traceback appended on failure); 404 unknown name, 409 busy/disabled |
| `POST /api/scripts/run {src\|name\|path, async: true[, params]}` | start a run and return at once: `202 {ok, async, run}` (`run` names it in the status). 400 no source or a bad name/path, 404 no such script, 413 over 64 KB, 503 no SD card, 409 busy/disabled. `path` is a script on the SD card (`/sd/....be`). `params` (an object) reaches the script through `flash_param(name)`. The only run that may start while an ECU flash holds the lock (a recovery run): a synchronous one then gets `423` |
| `GET /api/scripts/status[?since=n]` | the last async run: `{lock, running, async, run, phase, progress{done,total}, ecu_state, commit, abort_requested, prompt{text,choices}?, result{run,ok,error}?, log[{n,ms,msg}], next, allow_reflash, output}`. `since` is the last log `n` you have: the lines after it come back (the last 96 are kept). A `since` at or past `next` means the device restarted: the whole log comes back. Synchronous, rule and console runs leave it alone. `?brief=1` (2026-11-30): the lock alone, `{lock, commit, running}`, for a page that shows it on every view and asks again and again (the web UI's bar) |
| `POST /api/scripts/answer {value}` | answers an open `flash_ask()` prompt, once: 409 when none is open (a second answer included) |
| `POST /api/scripts/release {ack: true}` | leaves a failed (or restart-interrupted) flash's lock: the NVS record is erased first, then the lock opens: `{ok}`. 400 without `ack: true`, 409 when nothing is held or a run owns it. When the record could not be erased the lock opens all the same, for this start: `{ok, record_kept: true, note}`, and the next start locks again (2026-11-30; it was a 500 with the lock kept, which an NVS gone bad made permanent) |
| `POST /api/scripts/stop` | kill switch (checked at every binding call); after `flash_commit()` a request the script reads with `flash_abort_requested()`: `{ok, abort_requested: true}` |

Script files are plain files: create/replace with
`POST /api/fs/upload?path=/data/scripts/<name>.be` (raw body), read with
`/api/fs/download`, remove with `DELETE /api/fs/file`. Names:
`[A-Za-z0-9_.-]`, ≤ 40 chars, no `..`.

Error messages name the line of the inline source as `string:<line>:`
(syntax errors) and in the traceback (`string:<line>: in function
\`main\``); the editor turns those into jump-to-line links.

## Rules

A rule runs a script with the `script.run {name}` action (or the sugar
`{"on":"…","script":"name"}`); the trigger event reaches the script as the
`evt_source` / `evt_name` / `evt_<field>` globals: a field exists only
when the trigger carries it (`import global` + `global.contains('evt_param')`
to test; a bare undeclared name is a compile error in Berry). Scripts
publish `script.done {value}` through `emit()` for rules to chain on.
Since 2026-12-10 `script.run` is of the class `car` for a rule that runs
while the unit sleeps (event_manager's README, "While the unit sleeps"): a
script can reach the car (`obd()`, `uds()`, `can_send()`), so such a rule
needs "May wake the car" (`wake_car`) as well, whatever the script does,
and the run is kept for the short wake that the battery allows for the
car. A script never runs between two naps. After that wake the kept run
waits until the OBD chip is up (the action's `output()` says
`EM_OUT_WAIT` while `obd_chip_ready()` is false), so a script's first
`obd()` does not meet a chip that is still starting.
Event-triggered runs block the dispatcher for their duration: keep them
short.

## Files

| File | Role |
|---|---|
| `script_engine.c` | VM lifecycle, runner task, run/check/kill, stored-script loader (internal-stack marshal) |
| `script_engine_bind.c` | the device bindings + the function table |
| `script_engine_bind_can.c` | the bindings on the CAN controller itself: `can_rx`, `can_start`, `can_stop`, `digitalWrite`, `digitalPWM`, and the epilogue of every run; `can_send` (2026-11-21), a raw frame on any bus of the OBD connector |
| `script_engine_gpio.c` / `.h` | the pin rule and the pulse sender of `digitalWrite` / `digitalPWM` (the rule and the pulse plan are pure) |
| `script_engine_doc.c` / `.h` | the reference tables + JSON builders, the engine limits (pure) |
| `script_engine_examples.c` | the built-in examples (pure) |
| `script_engine_obd.c` | the claimed-conversation core over an injected port (pure) |
| `script_engine_name.c` | script-name guard (pure) |
| `script_engine_http.c` | `/api/scripts*` |
| `script_engine_events.c` | the `script.run` action + `script.done` source |
| `script_engine_settings.c` / `_cli.c` | settings descriptor, the `script` console command: `run <name>`, `test`, `stop`, and since 2026-11-30 `status` and `release yes` (the ECU flash lock) |
| `script_engine_flash.c` / `.h` | ECU flashing: the run's state (phase, progress, prompt, log), the lock, what the TX / HTTP / sleep gates answer |
| `script_engine_flash_record.c` | the lock's NVS record (`se_flash`/`commit`), read and written through `flash_jobs`; split from `script_engine_flash.c` at the 700-line limit (2026-11-30) |
| `script_engine_flash_bind.c` | the `flash_*` bindings: sessions, raw frames, the commit, the table |
| `script_engine_flash_bind_data.c` | the `flash_*` bindings on SD files |
| `script_engine_flash_bind_run.c` | the `flash_*` bindings that describe the run: state, phase, progress, log, prompts, parameters |
| `script_engine_flash_core.c` / `.h` | the lock's states and rules, the reading of the NVS record, a run's budget (pure) |
| `script_engine_tp_core.c` / `.h` | ISO 15765-2 frames: segmentation, reassembly, flow control, extended addressing (pure) |
| `script_engine_tp.c` | ISO-TP sessions and raw frames on the runner: queue subscriptions, consecutive-frame pacing, waits that a Stop ends |
| `script_engine_flash_file.c` | SD-card reads and writes through `flash_jobs` (an internal stack) |
| `script_engine_doc_flash.c` | the reference entries of the `flash_*` bindings (pure) |
| `script_engine_http_flash.c` | async runs, `/api/scripts/status`, `answer`, `release` |

Host suite: `./test.ps1 host script_engine`, 54 tests (name guard, obd core,
reflash streamer, reference + examples, the pin rule and the pulse plan,
ISO-TP frames, the flash lock: its states, its three gates, the reading of
its record, a run's budget); since 2026-12-15 the `led()` argument rules (the modes, the bounds,
each refusal with its sentence).

## ECU flashing: the `flash_*` bindings and the lock (2026-11-27)

A script can run an ECU's whole programming sequence, UDS (`34`/`36`/`37`)
or a manufacturer's own loader, with the per-frame work in C. The vehicle
knowledge stays in the script; a desktop tool uploads the script and its
data to the SD card, starts it with `"async": true`, and follows it through
`/api/scripts/status`. **A flash is an async run:** `flash_commit()` and
`flash_ask()` raise in a synchronous, rule or console run (those block the
HTTP server, the event dispatcher or the console for their whole length,
and a prompt could never be answered).

**Bytes in, bytes out.** `flash_isotp(tx, rx, opts)` opens an ISO-TP
session on any IDs (11 or 29 bit), with extended addressing (`ae_tx`,
`ae_rx`: a different byte each way is allowed), padding, the BS/STmin it
advertises (a block size gets our flow control after every block), and
`gap_us`: the least time between its own consecutive frames, whatever the
ECU's flow control allows. PDUs up to 4095 bytes; a receive timeout runs
until the first frame, then between frames; a script waits through
`7F xx 78` itself. `flash_can_send/recv` handle raw frames: the raw
subscription opens before the first send, and a
send drops what was queued before it. Options and ids are checked: a wrong
type or a value out of range raises rather than being read as something
else. Everything runs on the runner task, so the frames are paced from one
place and the lock can admit exactly them. `can_stop()` closes the
sessions (the bus's subscriber table goes with it).

**Stop and a long wait (2026-11-30).** A receive may wait up to an hour.
The wait is taken in slices of 100 ms (`frame_before()`,
`script_engine_tp.c`), and a Stop before the commit ends it there: the
transport returns as on a timeout, and the binding (`flash_recv`,
`flash_send`, `flash_can_recv`) checks the budget right behind a wait that
brought nothing, which raises `killed`. Without that check the script got
the `nil` of a timeout and could end well on it: the bench's first run on
the sliced wait ended 0.1 s behind the Stop and was still reported ok. In
one piece, a Stop 2.3 s into a `flash_can_recv` of 20 s was served at
20.2 s and the run reported ok (2026-11-28). Behind `flash_commit()` Stop
is a request the script reads, never a kill, and no wait is cut: keep the
waits of a committed script short enough to look at
`flash_abort_requested()` between them.

**Data on the SD card.** `flash_file_size`, `flash_file_read` (4 KiB a
call) and `flash_file_write` (a backup, a readback). They run through
`flash_jobs`, on an
internal stack, as a precaution: one run reading SD through
`obd_file_read` on the runner's PSRAM stack ended in a "Cache error" reset
(2026-11-27, firmware 6.0.0-beta.12) whose cause is not established. On our
bench it did not come: 1500 `obd_file_read` calls of 512 bytes on the
runner's stack, no reset (2026-11-28). Not a known issue until somebody
reproduces it.
No checksum is computed in C. The tool that stages a job checks its staged
files (reading them back through `/api/fs/download`) and corrects an
image's own checksums before staging it. A check the ECU's protocol needs
can be computed by that tool and passed as a param, or summed in Berry.

**Memory in a long pass.** A script that holds an image in memory (a
Toyota engine's records are about 1.3 MB of 1 KiB `bytes` pieces) has to
collect its own garbage. Berry collects by itself only once its heap has
doubled since the last collection, which such a script puts past the
WiCAN's PSRAM, so its collections start from failed allocations instead.
Those skip the destructors (`be_gc.c`), and a `bytes` buffer is only freed
by one, so every reply buffer collected that way is lost until an
allocation fails for good. That error is not a Berry exception and no
`except` catches it. Call `gc.collect()` (an explicit collection runs the
destructors) every few dozen requests. Empty a big list (`.clear()`) before
dropping it: the last `for` loop over it stays reachable from Berry's saved
traceback until the next exception. Measured with the Toyota script in
YotaFlash's simulator: a two-part write peaked at 3.4 MB without these
steps and at 1.7 MB with them.

**The point of no return.** `flash_commit(label)` is called just before the
first erase. It is refused (nothing new locked) in a synchronous run, while a
firmware update of the WiCAN or its OBD chip runs, with an `obd_claim()`
open, or when Stop came before or while it was being recorded (a lock a
recovery run already held stays as it was, its record too). Otherwise it writes
an NVS record (`se_flash`/`commit`, the label cut to 63 bytes) and only
then locks the device:

- Only the runner may transmit on the WiCAN's CAN controller:
  `can_manager`'s TX gate refuses every other sender (SLCAN, J2534, GVRET,
  RealDash, MQTT, other components), counted in `tx_gated`.
- The OBD chip, the second node on the same bus, sends nothing:
  obd_gate's bus lock refuses an app's bytes (`obd_chip_send`) and, on the
  firmware's own path (`obd_chip_request`), every bus request, protocol
  switch and wake-up message (the bridged ELM327 apps, AutoPID, the chip
  transports of J2534 and uds_manager), and a diagnostics hold of the
  lock's own keeps AutoPID's pollers paused. The chip's own words pass
  since 2026-11-30 (its sleep word, its resets, what it reads about
  itself): the lock can outlive its run for days, and the device must still
  be able to put its chip to sleep (obd_chip's README).
- `dtc_desc(code)` reads the stored DTC databases where they are
  (autopid, since 2026-12-03): a flash job for a database in `/data`, in
  line on the runner's stack for one on the card. It waits for storage, so
  it checks Stop and `max_runtime_ms` like every binding that waits
  (2026-12-11: a loop of it ran 96 s against a limit of 3 s). The answer
  for the code asked last is kept by autopid for up to 30 s, so a loop
  over one code reads the files once.
- In the script, the bindings that reach the bus through other tasks
  (`uds`, `obd_*`, `dtc_*`, `can_tx`, `can_send`, `can_start`, `can_stop`)
  raise: past the commit only `flash_*` reach the bus.
- While the committed run is under way, HTTP requests that change anything
  get `423 Locked`, except `/api/scripts/stop|answer|release`: no reboot,
  OTA, settings or file changes under an ECU that is being written
  (http_server_manager's lock gate). No rule, console or synchronous run
  starts while the lock holds, in any of its states.
- `sleep_manager` holds the low-voltage countdown away for as long as the
  run lasts (reason `ecu_flash`; the critical floor keeps its cap), and
  `script_engine_busy_reason()` is there for the composition root's
  restart hold.
- `max_runtime_ms` stops counting and Stop becomes a request
  (`flash_abort_requested()`): the script decides how to leave the ECU
  recoverable.
- The run ends without an error and without an abort request: the record
  is erased and the lock opens. Any other end (an error, or a return after
  Stop) keeps the lock (`failed`). The WiCAN restarts in between: it comes
  back locked (`recovery`; a record it cannot read counts as one). Either
  is left by an async recovery run that commits and ends well, or by
  `POST /api/scripts/release {"ack": true}`.

**A flash that did not finish (`failed`, `recovery`), since 2026-11-30.**
Nothing is being written then, and the record is in NVS. What stays
locked is the bus: only the runner transmits (so no polling, no ELM327
app, no J2534, no `can.send`), and no rule, console or synchronous run
starts. What does not stay locked is the device: its settings, its
firmware update and a restart work, and it comes back in `recovery`. As
written on 2026-11-27 every change got `423` there too, with the text "an
ECU is being flashed": the owner of a device whose flash had failed could
not change its WiFi, and no page told them why. They are told now: the web
page shows a notice with the commit's label and a Release button on every
view (web_ui_v2), `script status` and `script release yes` do the same on
the console, and `GET /api/scripts/status` carries `lock` and `commit` as
before. Two more rules of that day:

- A start without any NVS (`nvs_flash_init()` failed, `main` goes on
  degraded) is no record: one W line, no lock, and `flash_commit()` refuses
  there because it cannot write its record first. Taken as a record, it
  locked a device that had never flashed anything, and its release needed
  the same NVS (`se_lock_record_found()`).
- A release whose erase fails opens the lock for this start and says so
  (the route's `record_kept`); the next start locks again.

`flash_state('untouched'|'loader'|'unknown')`, `flash_phase`,
`flash_progress`, `flash_log` and `flash_ask` (an operator prompt, e.g.
"turn the ignition off, then on"; one answer per prompt) fill the status a
tool shows.

```berry
# a UDS download, sketched (the real sequence is the vehicle's)
var ecu = flash_isotp(0x7E0, 0x7E8, {'pad': 0xAA})
var img = flash_param('image')                     # '/sd/flash/app.bin', checked by the tool
def request(h, req, timeout)                       # the reply, waiting through 7F xx 78
  while flash_recv(h, 0) != nil end                # what an earlier request left
  flash_send(h, req, timeout)
  var r = flash_recv(h, timeout)
  while r != nil && r.size() >= 3 && r[0] == 0x7F && r[2] == 0x78 r = flash_recv(h, timeout) end
  return r
end
request(ecu, bytes('1002'), 1000)
var seed = request(ecu, bytes('2701'), 1000)
request(ecu, bytes('2702') + my_key(seed), 1000)
flash_commit('erase')
request(ecu, bytes('3101FF00'), 30000)
flash_state('loader')
# 34 / 36 per block from flash_file_read(img, off, n) / 37 / 11 01 ...
```

Needs `can_manager` enabled (the WiCAN's own CAN controller) and Allow
reflash. Memory (estimated): PSRAM ~51 KB static (4 session buffers of
4095 B, 5 frame queues of 128, the 96-line log, a 4 KiB read buffer, the
async output); internal RAM ~0.5 KB (queue and semaphore objects); no new
task (the SD jobs ride the `flash_jobs` worker, at most 784 B of frame).

Tests: the rules are pure and host-tested (`script_engine_flash_core.c`,
`script_engine_tp_core.c`; `host_test/main/test_flash.c`, 51 tests in the
suite). The lock on a unit is `.\test.ps1 flashlock` in the firmware
repository (`testing/flashlock.md` there: the committed state and its three
gates, a failed flash, a restart in the middle, the release, Stop inside a
long wait, a recovery run, a sleep entry under a running flash; no ECU is
written by it).

## Dependencies

`PRIV_REQUIRES`: berry, uds_manager, can_manager, event_manager,
filesystem, obd_gate, flash_jobs, autopid, settings_manager, log_manager,
esp_timer, esp_mm, http_server_manager, esp_http_server, espressif__cjson,
cmdline_manager, console, the GPIO/RMT drivers, esp_hw_support,
esp_system, and since 2026-11-27 nvs_flash, external_storage, esp_rom,
ota_manager and obd_chip.

Order: `script_engine_init()` reads the flash record (through
`flash_jobs`), so `nvs_flash_init()` and `flash_jobs_init()` must come
before it (they do in main), and it sets obd_gate's bus lock. The three
gates that carry the lock to other components are the composition root's
to wire, right behind that call and before any component starts
(`main_glue_wire_flash_lock()`, since 2026-11-30; the init called the three
setters itself before, and required sleep_manager for that alone):
`script_engine_tx_allowed()` into `can_manager_set_tx_gate()`,
`script_engine_http_allowed()` into `http_server_manager_set_lock_gate()`,
`script_engine_busy_reason()` into `sleep_manager_set_busy_check()` and
into the restart hold (`restart_tracker_set_hold()`). So a device that
restarted mid-flash is locked before anything can transmit, whatever the
script engine's own settings say. `script_engine_start()` creates the
runner, the one sender the transmit gate then admits.

## A raw frame on any bus: `can_send` (2026-11-21, GitHub issue #1072)

`can_tx(id, ext, hexbytes)` reaches WiCAN's own CAN controller, which is on
pins 6 and 14 and off as shipped. `can_send(bus, id, hexbytes[, wake[,
ext]])` is autopid's can.send (`autopid_can_send()`, the autopid README,
"can.send"): `'obd'` = the car's OBD protocol through the OBD chip, `'ms'`,
`'sw'`, `'ch'` = MS, single-wire and CH CAN through the chip, `'can'` =
that controller. One frame a call; a sequence is several calls with
`sleep_ms()` between them (each call through the chip takes the chip to the
bus and home again, 0.25 to 0.6 s).

- An id above `0x7FF` is a 29-bit one; `ext = 1` makes a small id one.
  `wake = 1` on `'sw'` sends the frame in the single-wire transceiver's
  high-voltage wake mode.
- Returns true when the frame is on the bus (CAN: acknowledged). False with
  the reason in the global `can_send_error` when nobody acknowledged, the
  chip is with an app or another job, or the CAN controller is off. A
  malformed call (a bus that does not exist, bad hex) raises `can_error`
  with the sentence.
- The script's own Exclusive bus hold does not stop it (the rule action
  `can.send` is the one a diagnostic hold stops).

Bench: the `script` leg of `.\test.ps1 cansend` in the firmware repo.

## Raw CAN receive, bus stop / start, the CAN_TX pulse (2026-11-17)

Pull request 2 (Elias Kotlyar) added five bindings: `can_rx(id,
timeout_ms[, ext])`, `can_start()`, `can_stop()`, `digitalWrite(pin,
value)` and `digitalPWM(pin, ontime_ms, offtime_ms[, rounds[, idle]])`;
the reference (`script_engine_doc.c`) is the description a user reads.

- `can_rx` subscribes a queue to that one id for the length of the call.
- `can_stop()` is `can_manager_stop()`: the controller uninstalled, the
  transceiver in standby, the pins free. Whatever the script does next,
  the runner's epilogue after EVERY run (`se_script_epilogue`, beside
  `se_obd_autorelease`) drops a `can_rx` subscription, hands the pins back
  and starts the bus again if the script stopped it. The `can` bridge jack
  joins the bus again by itself (bridge_endpoints).
- **The pin rule (`se_gpio_check`): a script drives `CAN_TX` and nothing
  else**, and only while the bus is stopped. On the WiCAN PRO every other
  GPIO the module brings out carries a function of the device (the OBD
  chip's reset, power and UART lines, the card, I2C, the USB switches, the
  battery sense, the LED), none is on a header, and handing a pad back at
  the script's end (`gpio_reset_pin`) would leave that function dead until
  a restart. `CAN_RX` is the transceiver's output: a second driver on it is
  a short between two outputs. The pull request's own list refused the
  module's flash, PSRAM, USB, strapping and console pins and left the
  board's lines open; the board rule sits on top of it. A board with free
  pins adds them in `se_gpio_check`.
- `CAN_TX` is bit-banged with a busy loop (the first thing that drives the
  pad is the on-level; a level is timed in steps of 1 us and other work of
  the device can stretch it by a few microseconds). The RMT sender in the
  same file (hardware-timed edges) is for other pins and is not reached on
  the WiCAN PRO.
- The pulses are dominant levels on the vehicle bus: they destroy the
  frames of the other nodes for as long as they last. One `digitalPWM` is
  capped at 1 s; nothing caps a script that calls it in a loop but the
  script's run time (`max_runtime_ms`).

Bench: `python tools/testbench/can/script_can_bench.py` (in the firmware
repository; PCAN as the witness, prints `SCRIPT CAN PASS`).

## `led()` and `led_clear()` (2026-12-15)

`led(r, g, b[, mode])` sets the status LED, `led_clear()` releases it: the same
thing as the rule actions `led.indicate` / `led.clear`, in the ALERT slot of the
LED arbiter (never STATUS or CRITICAL). `r`, `g`, `b` are integers 0..255;
`mode` is `solid` (default), `off`, `blink_slow` or `blink_fast`. Both return
`true`, or `nil` when the LED manager refused. A wrong type or a value out of
range raises `led_error` with the sentence of the field and its range, for
example `led(r, g, b[, mode]): r must be 0..255`. A script started by a rule on
`status.changed` (event_manager README) can set the colour from its own logic.
The two are not in the reference table of the web UI (`script_engine_doc.c`):
`se_bindings_selfcheck()` in `script_engine_bind.c` reports a documented binding
that is not in its own list, and that file is over the line limit; they are
registered after the others, from `script_engine.c`. Files:
`script_engine_led.c` (the Berry glue, `led_manager` is a new requirement),
`script_engine_led_core.c` (pure, host-tested).
