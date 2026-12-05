# security_log: who got in, who was turned away, what was changed, who read the data

A small log of its own for the events an owner asks about after the fact
(item F1 of the EU cybersecurity list, EN 18031; 2026-12-04): logins and
wrong passwords, the admin password and the app tokens, firmware taken or
refused, a factory reset, a backup taken out or put back, Bluetooth pairing,
developer mode, and (2026-12-05) what was done with the recorded data: trip
data downloaded or deleted, the SD card formatted. Every record has the
time, the way the event came in, the sender's address where there is one,
and a short word. It is kept across a restart, a power cut and a firmware
update, and nothing on the device erases it short of a factory reset: not
the route that clears the log ring, not the file routes, no route and no
command of its own.

It is not the diagnostic log (`log_manager`: the ring, the console, the
card). That one is for finding faults and may be cleared, turned down or
filled by a busy component. This one holds a few hundred records, each one
written on purpose.

## What is filed

| Event | Class | Filed by | Way | Detail |
|---|---|---|---|---|
| `login` | access | `http_server_manager`, the login route | http | - |
| `login_failed` | access | `http_server_manager`: every wrong password, on any route | http | - |
| `logout` | access | the logout route, when it ended a login | http | - |
| `token_refused` | access | an app token that is none or was revoked; a wrong link credential | http | - or `link` |
| `cross_site_refused` | access | a request that another site's page made | http | the `Origin` |
| `ble_paired` | access | `ble_manager` | ble | - |
| `ble_pair_failed` | access | `ble_manager` | ble | `did not succeed`, `ended with the link`, `turned away` (the pairing guard's wait), `pairing is closed` (the pairing window, 2026-12-05: the passkey did not come into play) |
| `password` | change | `http_server_manager` | http, device | `set`, `changed`, `removed`, `set by the setup` |
| `token_created`, `token_revoked` | change | `http_server_manager` | http | the token's name |
| `settings` | change | `api_http`: a `PUT /api/settings/<name>` that changed something | http | the document's name |
| `firmware_installed` | change | the composition root, from `ota_manager`'s event | http (an upload), device (the updater's download) | the version, with ` unsigned` behind it when it was taken without a trusted signature |
| `firmware_refused` | change | the same | http, device | `signature none`, `signature damaged`, `signature unknown_key`, or the reason in words |
| `firmware_rollback` | change | the composition root at the start, from `fw_update`'s job record | device | `after three crashes`, `by the bootloader` |
| `factory_reset` | change | the composition root at the start behind the reset | http, console, button, device | - or `from safe mode`; a full reset: `full, card erased`, `full, no readable card`, `full, card not erased` (via `device` when a power cut ate the restart's own record and only the card's part was left to do) |
| `backup_export` | change | `config_backup`, `api_http` | http | `plain`, `encrypted`, `the key`, `settings` |
| `backup_restore` | change | `config_backup`, `api_http` | http | - or `settings` |
| `ble_passkey` | change | `ble_manager`, when the passkey is a new one | device | `N pairing(s) forgotten` |
| `ble_pairing` | change | `ble_manager`: Bluetooth pairing was opened for a new phone (2026-12-05) | http (the page, with the sender's address), button, console, device (the unit itself at a start) | how long: `5 min`, `no end`; for the unit's own opening the reason: `Bluetooth was switched on`, `a new passkey` |
| `developer_mode` | change | the composition root, at every start while it is on | device | `on at this start` |
| `setup` | change | `first_setup` | device | `window open`, `access point password`, `done` |
| `data_deleted` | change | `api_http`: a file of the logger's folder (`/sd/logs`) deleted, or replaced by an upload (2026-12-05) | http | the file's name |
| `card_format` | change | the composition root, from `external_storage`'s listener: a format of the SD card was accepted (2026-12-05) | http, console | what the card was found to be (the card's `reason`: `exfat`, `ntfs`, `blank`, `gpt`, `fat_corrupt`, `unknown`) |
| `data_read` | data | `api_http`: a file of the logger's folder downloaded; the composition root, from `data_logger`'s listener: the logged values read (`GET /api/logger/export`) or a GPS track built (`GET /api/logger/gpx`), when the answer carried rows (2026-12-05) | http | the file's name, `export`, `track` |
| `data_expired` | data | the composition root, from `data_logger`'s listener: the logger removed its oldest file by its own rule, to make room (`max_files`, `can_max_files`) (2026-12-05) | device | `oldest file, to make room` |

The sender (`who`) is the peer's address as text for every event that came
in over HTTP, IPv4 or IPv6 (39 characters). A request over Bluetooth reaches
the web server through the unit's own loopback, so it reads `127.0.0.1`.
Bluetooth pairing has no address in the record: a phone's address is random
and changes.

A record never holds a secret: no password, no token, no session, no value
of a setting. The detail is the name of the thing, not its content.

The folders whose files are recorded data are a table of the file routes'
rules (`filesystem_api_recorded()`, pure, host tested): `/sd/logs` today. A
file anywhere else is not a record, and an upload that replaces no file is
not one either (nothing left the device and nothing was lost).

## Three classes

`access` (somebody tried to get in), `change` (something was changed) and
`data` (somebody read the recorded data, 2026-12-05) are kept apart: three
rings of `SECURITY_LOG_CAPACITY` (128) records each, three files. Somebody
who tries passwords all night fills the access class and pushes its oldest
records out; the change class is not touched by it. The data class is its
own for the same reason: an app that reads the logged values after every
drive (the Home Assistant integration does, as often as every hour) files
a `data_read` every time, and in one of the other two classes those records
would push the sign-ins or the changes out within days. The sequence number counts over all three, so a reader puts
them in one order. An event's class follows from its number: 1 to 31
access, 32 to 63 change, from 64 data.

**Why a deletion is a change and not a data record.** The first cut of
2026-12-05 had `data_deleted` and `card_format` in the data class. Read
against how the class fills, that was wrong: the record of a log file that
somebody removed would have been pushed out by the reads of five days, or
in a minute by somebody who asks for the export and a track in turn (two
records that never fold into each other). A removal and a format are what
the change class is for: written at once, and out of reach of every reader.
The logger removing its oldest file by its own rule is no change that
somebody made, and it comes as often as the logger starts a file once the
card holds `max_files`: that one stays in the data class as `data_expired`.

A repeat does not take a new record. An event that equals the last record
of its class (the event, the way, the sender, the detail, the start) and
comes within 10 minutes of that record's last occurrence raises its `count`
and its `span_s` (both 16 bits; when one is full, a new record starts).
`developer_mode` is a fact about a start, not something that happened: it
folds into the last record whatever the start and the time, so its count is
the number of starts with the switch on, and a device that wakes fifty times
a day does not push the other changes out with it.

## The record and the files

`/data/seclog/access.bin`, `/data/seclog/change.bin` and
`/data/seclog/data.bin`: the ring's records one after the other, oldest
first, 96 bytes each, little endian:

| Offset | Field | |
|---|---|---|
| 0 | `seq` u32 | counts up over the three classes, 1 = the first |
| 4 | `time` u32 | epoch seconds of the first occurrence, 0 = the clock was not known in that start |
| 8 | `uptime_s` u32 | seconds since the start, at the first occurrence |
| 12 | `boot` u16 | the start it happened in (below) |
| 14 | `event` u8 | `security_log_event_t`, a stored number: only appended to |
| 15 | `via` u8 | `security_log_via_t` |
| 16 | `count` u16 | 1, or how often it repeated |
| 18 | `span_s` u16 | seconds from the first to the last occurrence |
| 20 | `who` 40 bytes | text, zero padded |
| 60 | `detail` 32 bytes | text, zero padded |
| 92 | reserved 2 bytes | 0 |
| 94 | `crc` u16 | CRC-16/CCITT-FALSE of bytes 0 to 93 |

A file is written whole (`filesystem_write()`: a temporary file, synced,
renamed over the old one), so a power cut leaves the old file or the new
one. A record that fails its check when the files are read is left out and
counted (`bad_records`, one W line), the rest is kept, and the file is
written once more without it. A file of a firmware with a larger ring is
read too: the newest records stay. An event number this firmware does not
know is kept and shown as `unknown`. A log of a firmware before 2026-12-05
has no `data.bin`: the class starts empty, and the two other files are read
as they are (the stage `seclog` ran on a unit whose log was written by the
firmware before).

**The time of a record filed before the clock is known (2026-12-04).** A
record takes the clock as it is when it is filed, and only a clock that
`rtc_manager` vouches for (`rtc_manager_time_valid()`: the clock chip was
read, or the network gave the time). The start's own records are filed
before the chip is read: the factory reset that this start follows, a
firmware that went back, developer mode. Until this change they carried no
time at all, on every device, although the clock was known half a second
later. Now the writer task gives such a record its time as soon as the
clock is known in the same start: the clock's reading then, less the
seconds between the record and that moment (`sl_ring_set_times()`, pure).
The task looks every 2 s while a record of this start waits, and at no
other time; the file is written by its class's rule (a change at once). A
record of a start in which the clock never became known keeps `time` 0,
and a reader shows the start's number and the seconds into it. Found by
reading the console of the firmware's stage `fullreset`: the start line of
the log came before the line of the clock chip.

**The start's number** (`boot`) is the log's own count: one more than the
start of the newest record, 1 for an empty log. Not the restart tracker's
boot number: that one lives in RAM that a power cut empties and reads 1
after every cut, and a firmware update can lose it too. A start in which
nothing was filed leaves no record, and its number is used again.

**When a file is written** (`sl_write_within_ms()`, pure): a change at
once. A new access record within 5 seconds, a raised count within 60
(somebody trying passwords costs one write a minute, not one per try). A
new record of the data class within 5 seconds, a raised count of it within
ten minutes. The ten minutes are on purpose: a reader that comes every few
seconds for hours is the ordinary case in this class (the dashboard's
history while the car drives, an app's backfill), it raises one record's
count the whole time, and a write a minute for that is the pattern the
firmware's flash watch latches as `flash_churn` (flash erases in ten
minutes running). A power cut can cost such a count up to ten minutes of
reads; the record with the reader's address and its first time is on the
flash five seconds after the first read.

Before every planned restart whatever is still in RAM is written (a
pre-restart hook of `restart_tracker`). A power cut can therefore lose the
access events and the reads of the last seconds and never a change that was
answered more than a moment ago. A write that fails is counted
(`write_fails`), said once per minute at most (W) and tried again after a
minute; the records stay in RAM meanwhile.

A factory reset erases the log with everything else in `/data`. The start
behind it files `factory_reset` as the first record of the new log.

## API

- `security_log_init()`: the log descriptor, the queue, the settings
  registration. After `restart_tracker_init()`; no flash access.
- `security_log_start()`: reads the three files, numbers this start, starts the
  writer task and takes its pre-restart hook. After `filesystem_init()`.
- `security_log_event(event, via, who, detail)`: any task, never blocks,
  also before `start` (the queue holds 24 events; one that does not fit is
  counted in `dropped`). Texts longer than their field are cut; a control
  character or a byte above 0x7E becomes `?`.
- `security_log_read(out, max)`: the three classes as one list, newest first.
- `security_log_stats(out)`: the counts, the next number, the start's
  number, `dropped`, `write_fails`, `bad_records`, `loaded`.
- `security_log_flush(timeout_ms)`: writes what is still in RAM; true when
  the files hold everything.
- `security_log_event_name()`, `security_log_via_name()`,
  `security_log_class_name()`.
- `security_log_register_http()`, `security_log_register_cli()`.

There is no function that deletes a record and no switch that turns the log
off.

## Dependencies

`filesystem` (the files; it marshals flash work for a caller on a PSRAM
stack), `restart_tracker` (the pre-restart hook), `rtc_manager` (is the
clock set), `http_server_manager` (the route), `cmdline_manager`,
`settings_manager`, `log_manager`, `esp_timer`, cJSON. `http_server_manager`
does not depend on this component: it hands its events to a listener that
the composition root sets (`http_server_manager_set_security_sink()`),
because the log's route depends on the server. `data_logger` and
`external_storage` do not depend on it either: each tells a listener of its
own (`data_logger_set_audit_cb()`, `external_storage_set_format_cb()`), and
the composition root files the record.

## Route (`HTTP_API.md` of the firmware)

`GET /api/security/log`, behind the admin password like every route (an app
token reads it too). `?limit=N` gives the N newest, `?class=access`,
`?class=change` or `?class=data` one class (anything else: 400
`{"error":"class is access, change or data"}`). `Cache-Control: no-store`.
No other method is registered.

```json
{"capacity":128,"clock_set":true,"now":1796332987,"uptime_s":23,"boot":2,
 "next_seq":3,"dropped":0,"write_fails":0,"bad_records":0,"loaded":true,
 "you":"10.42.1.1","counts":{"access":0,"change":2,"data":0},
 "events":[{"seq":2,"class":"change","event":"firmware_refused","via":"http",
            "who":"10.42.1.1","detail":"not an application image",
            "time":1796332984,"iso":"2026-12-03T21:23:04Z","boot":2,
            "uptime_s":21,"count":1,"span_s":0}]}
```

`events` is newest first. `iso` is `time` in UTC, `""` when the clock was
not set: then `boot` and `uptime_s` say when (the answer's own `boot` and
`uptime_s` are the present start's). `you` (2026-12-05) is the address of
the one who asks, written and cut as a record of his carries it in `who`:
a reader tells its own records from the others' by it (the page's chip
"changes since your last visit", `web_ui_v2/README.md`).

The folder `/data/seclog` is hidden from the file routes
(`filesystem_api_hidden()`): not listed, 404 for a download, an upload and a
delete.

## Console

`seclog [-n N] [-c access|change|data] [--flush]`: the counters and the newest
records (20 unless `-n` says more), one line each:

```
[2] 2026-12-03T21:23:04Z change firmware_refused via http from 10.42.1.1 (not an application image)
```

`--flush` writes the files now. No option erases anything.

## Log

Tag `security_log`. I: the start line (`started: N access, N change and N
data record(s), start B, next number S`). W: records that failed their check, a
write that failed, no pre-restart hook. D: the writer task's stack headroom
at a flush. Nothing at E: a log that cannot be written degrades to RAM and
says so in its counters.

## Settings

Component `security_log`, version 1: `cli` (the console command, on by
default). Nothing about the log itself is a setting: its size, its rules and
that it is on are part of what was assessed.

## Memory footprint

From the link map of 2026-12-05 (the plain build, with the third class):

| Where | What | Size |
|---|---|---|
| Flash, code | the component | 6.7 KB |
| Internal RAM | the task's control block 360 B, the control blocks of the queue and of the two semaphores 92 B each, a spinlock 8 B: FreeRTOS objects and a spinlock cannot live in external RAM | 644 B |
| PSRAM `.bss` | the three rings 35,340 B (11,780 B each; two rings and 23,560 B before the data class), a file's image 12,288 B, the task's stack 6,144 B, the queue's 24 events 2,208 B, the counters, the handles and the command's argument table about 70 B (in internal RAM until 2026-12-05) | 56.0 KB |
| PSRAM heap | `GET /api/security/log`, for the request: the three rings and a line of JSON | 35.8 KB |
| `/data` | the three files | 36.9 KB at most |

The data class cost 11.8 KB of PSRAM and 12.3 KB of `/data` at most, and no
internal RAM.

One task, `security_log`, priority 3, on a static PSRAM stack: it sleeps on
its queue and writes through `filesystem_write()`, which does the flash work
on an internal stack.

**Flash writes at a start** (the component standard, section 11). A start
by itself writes nothing: the three files are read, and a start in which
nothing is filed leaves no record. Three facts about a start are records,
and the start that has one writes `change.bin` (12 KB) once, and once more
if a new record gets its time a moment later: the start behind a factory
reset, the start after a firmware went back, and every start while
developer mode is on. The first two happen once per event. Developer mode
is off unless the owner turned it on, and that write per start is what the
record of it costs (its count is raised in place, it takes no new record).
A file that held a damaged record is written once more without it. The
data class writes nothing at a start: a logger that removes its oldest file
when it opens a new one files a `data_expired`, which is one write of
`data.bin` for a file removed, not a write per start.

## Tests

- Host: `.\test.ps1 host security_log`, 21 tests of the pure half
  (`security_log_core.c`): the record's bytes against two records made by an
  independent implementation, the refusals, the ring, the fold and its
  limits, the start fact, a file's image whole, damaged and longer than the
  ring, the next number, the start's number and the merge over three rings,
  a flood that leaves the changes, a flood of data records that leaves the
  two other classes (a removed log file and a format of the card among the
  changes), when each class is written, the time of a record filed before
  the clock was known (`host_test/README.md`). Which folders hold recorded
  data: `.\test.ps1 host filesystem`.
- Device: the firmware's stage `seclog` (its `TESTING.md`,
  `testing/seclog.md`): one record per event over HTTP, the views, nothing
  erases it, the console, the recorded data (a log file downloaded, the
  logged values and a GPS track read and the logger making room are data
  records, a log file replaced and removed is a change; a read with no row,
  a file beside the folder and a refused format file nothing), a planned
  restart, a power cut, an upload, a flood. The stage `factory` reads the
  log after a factory reset and the setup.
- The page: `web_ui_v2/README.md` "The security log, to read", with its
  probe over the mock API.
- `firmware_rollback` after three crashes is run on a unit: the firmware's
  stage `fwupdate`, leg f10 (one record via `device` with `after three
  crashes` beside the `firmware_installed` of the image that went back, and
  the next start does not say it again). The full reset's records: the
  stage `fullreset`.
- Not run on a unit: the Bluetooth pairing events (they need a phone on the
  air), a rollback by the bootloader's own fallback, a factory reset from
  safe mode, a format of the card that is accepted (`card_format`: the
  firmware formats only a card it cannot read, and the bench has none; the
  stage runs the request up to its refusal on a mounted card).

## What it does not do

- A setting changed at the console is not filed, and safe mode files
  nothing: both need the device in the hand. (A factory reset typed at the
  console is filed by the start behind it, as `factory_reset` via console.)
- A certificate set, a vehicle profile, a script or a file on the card
  outside the logger's folder is not a record.
- Recorded data that leaves the device on another way than its own routes
  is not a record: a card taken out and read in a computer, a Berry script
  that reads a log file, a destination the owner set up (MQTT, Home
  Assistant, ABRP), the live values of the dashboard.
- A full factory reset that erases the card's logs is filed as
  `factory_reset` with `full, card erased`, not as a `data_deleted` per
  file.
- The data class holds the newest 128 reads, not all of them: with an app
  that reads every hour that is about five days. A repeat folds only into
  the class's last record and only within one start, so a device that wakes
  for every read files a record per wake.
- It is not sent anywhere. Reading it needs the admin password.
