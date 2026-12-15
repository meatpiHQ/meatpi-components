# data_logger

Generic record logger (successor of legacy `obd_logger`): producers
push timestamped records; this component owns storage on the SD card,
batching, file rotation, retention, and the storage-engine choice.
**Two streams** since 2026-07-09 (TASK addendum): numeric params and
raw CAN frames, each with its own format, file series, rotation and
retention, their rates and tooling differ wildly (autopid ≤ ~19
samples/s vs a 500 kbit/s bus peaking ~4,000 fps).

## Model

```c
dl_param_t rpm;
data_logger_register_param("autopid", "rpm", &rpm);   /* once, cheap */
data_logger_write(rpm, 850.0);                        /* never blocks */
```

Records land in PSRAM rings (drop-oldest + counter); one writer task,
the only file toucher, PSRAM stack (SD-only IO), drains both rings in
batches. A yanked card parks the writer while the rings keep
absorbing; producers never stall. Params and frames have SEPARATE
rings so a CAN flood can never evict param records (frame ring sized
by `ring_len`). What a full ring dropped is counted, kept across a restart
and marked in the file: "A full queue". While the unit sleeps nothing is
logged: "Sleep".

Five files share that work (split 2026-10-13 and 2026-11-29, the
standard's 700-line rule): `data_logger.c` is the lifecycle and the public
API, `data_logger_envelope.c` what a warm reset keeps (the name table and
the two rings, under one lock), `data_logger_registry.c` the name table's
pure rules (host-tested), `data_logger_writer.c` the writer (the task,
the two streams and their engine binding, the batches, the gate, the
clock hooks) and `data_logger_store.c` the card side (open or resume a
stream's file, rotate, retention, the set-aside of a corrupt file, the
faults). The writer decides when, the store decides how; the envelope
never touches a file. The two routes that read the files back
(`data_logger_export.c`, `data_logger_gpx.c`) share the pure rules of
`data_logger_cursor.c` and the record of what they served
(`data_logger_reads.c`, 2026-12-15); their declarations are in
`data_logger_export.h`.

## The name table (2026-11-29, issue #1107)

A record does not carry its name: it carries the number of a slot in the
name table, and the writer looks the `source.name` pair up when it writes
the row. Every producer goes through that table, by a handle it asked for
(`data_logger_register_param()`) or by name with every value (the sinks,
the `logger.write` action).

- **Size:** `DL_MAX_PARAMS` = 2304 names of 15 + 31 characters, fixed, no
  setting (PSRAM is there to be used). AutoPID alone takes 2048
  parameters (`AP_MAX_PARAMS`, names of 31 characters like the table's);
  the other 256 are for the device's own values, the rule-written ones
  and the GPS. Until 2026-11-29 it was 256: a Nissan Ariya config of 351
  parameters logged 256 names and lost 118 parameters.
- **A name is found, not searched for:** an index (`dl_reg_index_t`, the
  slot by the hash of `source.name`, built at boot) answers the lookup
  every sample makes. A walk of the table with two string compares per
  slot was the cost of every value before, and would be up to 129 KB of
  PSRAM read per value at this size.
- **A name the table does not take is told.** The sinks have nobody to
  answer, and until 2026-11-29 a refused name lost its values with
  `dropped` 0, `errors` 0 and no line. Now every refusal counts in
  `names.refused` on `GET /api/logger` (and the `names:` line of the
  `logger` command). The first refusal of a full table is one W line with
  the name and latches the fault `logger_names_full` (detail: the name);
  the first name that is too long is one W line. `ESP_ERR_NO_MEM` and
  `ESP_ERR_INVALID_ARG` go back to a caller that has one.
- **A name lives as long as something writes it.** The table is part of
  what a warm reset keeps (the records queued over a reset point into
  it), and nothing ever took a name out: after a config upload that
  renamed parameters (`PUT /api/autopid/config` applies live) the old
  names kept their slots through restarts and new files, until a power
  cut. Now the boot keeps only the names a carried record points at and
  frees the rest (`dl_reg_sweep`); every producer gives its name again
  with its next value. So a handle is good until the next restart, and
  any restart leaves the table with what is still written. Between two
  restarts names only add up (the unit's sleep is a light sleep: a wake
  is no boot and frees nothing): 2304 are what a unit can meet in one
  run before `logger_names_full`, and a restart, not a power cut, is the
  way out of it. Freeing names while the logger runs was left out on
  purpose: a producer holds a slot number between its lookup and its
  push, so a slot freed and given away in between would put a value
  under another name.
- **Occupancy:** `data_logger_capacity(&used, &cap)`; main prints it as
  `WICAN CAPS logger_names=<used>/<cap>` at boot (standard 12),
  `GET /api/logger` has it live as `names{used, cap, refused}`.

## Producers

- **autopid → params**: the `autopid_log` setting (`off | changed |
  all`). main wires `autopid_set_value_sink(data_logger_autopid_sink)`;
  autopid feeds every accepted sample (with a changed flag), the
  setting picks none / on-change / every-sample. Params appear as
  `autopid.<name>`. For SELECTIVE per-param logging use the rule path
  instead (`on autopid.param match {param} → logger.write`).
- **device → params** (2026-11-22): `data_logger_device_sink(name, value,
  changed)` takes what the unit measures itself, under the key its status
  push uses. main wires the battery voltage: one sample every 10 s as
  `device.batt_voltage`, the number the push carries (two decimals). The
  same `autopid_log` gate decides: `all` takes every sample, `changed` one
  that moved 0.05 V since the last one taken, `off` none. It is there so
  that the record of a drive holds the battery voltage next to the car's
  parameters: the Home Assistant integration fills the device's Battery
  Voltage sensor from it (store and forward), which stayed flat across a
  drive before.
- **CAN → frames**: `can_log` subscribes into can_manager's RX fan-out
  (needs can_manager `enabled`; `silent` mode recommended for passive
  logging). `can_filter`/`can_mask`/`can_ext` (hex strings) select
  ids; empty filter = ALL frames. One small drain task moves the
  subscription queue into the frame ring.
- **rules**: the `logger.write {source?, name, value}` event action,
  any event's values, user-selected (see Events below).

## Storage engines (`format` / `can_format` settings)

Each stream binds its own engine instance (any combination, two files
open at once). Params: `sqlite | csv | binary | jsonl`. CAN:
`binary | csv | sqlite | mf4 | blf | candump | asc | jsonl`:

| format | file | streams | why |
|---|---|---|---|
| `sqlite` | `.db` (`params`+`records` / `frames` tables) | both | legacy-compatible `.db` tooling; ~700 rows/s tuned: CAN only for filtered/slow streams |
| `csv` | `.csv` (`ts_ms,source.name,value` / `ts_ms,id,ext,rtr,dlc,data`) | both | spreadsheet/pandas friendly |
| `binary` | `.wdl` packed + inline dictionary | both | THE busy-bus option (~170× sqlite); convert offline: `tools/wdl_dump.py --to csv\|candump\|trc\|text` |
| `mf4` | `.mf4` MDF 4.10 (ASAM) | CAN | the bus-logging standard: asammdf / CANoe / MATLAB / INCA (CANedge-style). CAN_DataFrame channel group; readable to the last commit (in-place DT/CG patching) |
| `blf` | `.blf` Vector BLF | CAN | Vector-shop native, python-can readable; uncompressed LOG_CONTAINERs v1 (zlib = future); header re-patched per commit |
| `candump` | `.log` SocketCAN text | CAN | can-utils replay / SavvyCAN import; absolute epoch stamps |
| `asc` | `.asc` Vector CANalyzer text | CAN | CANalyzer/CANoe text tooling |
| `jsonl` | `.jsonl` one JSON object per line | both | universal (jq / pandas / anything) |

mf4/blf/asc are **single-use** (relative timestamps / patched headers):
every boot/rotation starts a fresh file, no cross-boot append. PEAK
TRC stays offline (`wdl_dump.py --to trc`) unless users ask.

Files live in `/sd/logs`, rotate at `max_file_mb` / `can_max_file_mb`,
and the oldest are deleted beyond `max_files` / `can_max_files`:
retention is per stream (prefix-scoped) and spans engine switches.
Zero-padded epoch names make lexical order = age order.
Browse/download/delete via the existing `/api/fs` routes. The ACTIVE
file of each stream is write-locked (`CONFIG_FATFS_FS_LOCK`,
2026-07-09): downloading or deleting it fails with an error instead of
corrupting the card (unlink-while-open = orphaned FAT chains), pause
via `/api/logger/gate` (closes + flushes both files) or wait for
rotation, then fetch. Rotated files are always free.

## Settings (`data_logger`, v2, reboot-to-apply)

`enabled` (false), `format` (sqlite|csv|binary|jsonl), `max_file_mb`
(1 to 32, 4), `max_files` (1 to 500, 100), `batch_rows` (16 to 1024, 256),
`flush_ms` (100 to 60000, **5000** since 2026-09-07), `autopid_log` (off|changed|all, off),
`can_log` (false), `can_format`
(binary|csv|sqlite|mf4|blf|candump|asc|jsonl, binary), `can_filter`
(hex id, "" = all), `can_mask` (hex, "7FF"), `can_ext` (false),
`can_max_file_mb` (1 to 128, 8), `can_max_files` (1 to 500, 50), `ring_len`
(512 to 8192, 2048), `cli` (true). v1→v2 migration is a pass-through;
format-enum ADDITIONS are schema-compatible (no version bump).

## Events (event_manager)

Sources: `logger.rotated {file}` (both streams, the prefix tells them
apart), `logger.error {count}`.
Actions:
- `logger.enable` / `logger.disable`: rule-driven gating ("log only
  while driving"). Paused keeps filling the rings, so an enable rule
  also lands the newest pre-trigger records.
  A gate change notifies the writer task (2026-09-06), so the files close
  or reopen right away instead of after the `flush_ms` nap: the export
  relies on that to read the active file.
- `logger.write {source?, name, value}`: rule-selected values into
  the params stream, e.g. `match autopid.param -> logger.write
  {"source":"autopid","name":"${param}","value":"${value}"}`.

## Surfaces

- `GET /api/logger`: status JSON: param-stream fields at the top
  level (enabled/running/paused/storage_ok, file, rows, files,
  written/dropped/errors/rotations, and since 2026-12-10
  `dropped_last_boot`: "A full queue") + a `names{}` block (used, cap,
  refused: "The name table", since 2026-11-29) + a `can{}` block (enabled, file,
  file_rows, files, queued, frames_written, frames_dropped,
  frames_dropped_last_boot,
  rotations) + a `clock{}` block (valid, source, steps_this_boot,
  rotations_by_clock, journal_bytes, journal: the "Time" section) +
  `salvaged`, `salvage_dropped`, `corrupt` (ROBUSTNESS.md).
- `GET /api/logger/export?stream=params&since=<cursor>&limit=N[&name=<param>]`
  (`data_logger_export.c`): incremental pull of the params stream (jsonl
  and, since 2026-09-06, csv: 400 for the other engines, whose files the
  UI fetches whole through `/api/fs/download`; that 400, here and on
  `/api/logger/gpx`, is an expected answer to the Home Assistant
  integration's question at every start and is sent without a log line
  since 2026-11-14, `dl_export_refuse_format()`): a `{"_file":"<name>"}`
  line ahead of each file's rows, the rows verbatim
  (`{"ts":<epoch ms>,"param":"<source>.<name>","value":n}`, or
  `ts_ms,source.name,value` for csv), then a FINAL
  `{"_cursor":"<epoch>:<offset>","more":bool}` meta line. The values of
  `since` and `name` are percent-decoded (2026-11-22, pure
  `dl_export_parse_since()` / `dl_export_unescape()`, host-tested: until
  then a cursor whose colon came as `%3A` was read as a plain epoch and
  answered with the file's first page again, for ever, and a `name` with
  a space, which a browser sends as `%20`, matched no row). `since` takes
  that cursor back (exact: a retired epoch resumes at the next newer file
  from its start) or, since 2026-11-06, a plain epoch (seconds or
  milliseconds: "the rows from that moment", for a client that only
  remembers the time of its last import), which starts at the newest file
  opened at or before it (the pure `dl_export_start()` in
  `data_logger_cursor.c`, host-tested); nothing or 0 starts at the oldest
  file. A `since` that is neither form (`abc`, `12:`, `:5`, a sign, a
  trailing character, a value too long for its buffer) is answered 400
  `since is <epoch> or <epoch>:<offset>`, as plain text and without a log
  line (2026-11-22, pull request #8, GitHub issue #1079; until then it
  was read as far as it parsed, and one that did not parse at all
  exported everything from the oldest file). The GPX route reads its
  `since` through the same `dl_export_parse_since()` and answers the same
  400: it read the value raw until then, so a cursor with `%3A` gave the
  first page of the track again.
  `name` (2026-09-06) filters to one parameter (the value after the
  last `.` or the full `source.name`); the cursor walks every line either
  way, bounded per request by 512 KB read / 64 KB emitted / `limit` lines
  (cap 2000). Every read window re-seeks to the cursor (the old loop
  advanced the file position by the whole window but the cursor by the
  kept part, so a second window in one response started mid-record). A
  client that goes away mid-response stops the card reads. The web
  dashboard's chart tiles backfill from it, and so does the Home Assistant
  integration (below). A page ends at a line boundary, always: a line that does not fit the
  page's byte budget opens the next page (until 2026-11-06 a read window
  whose first line did not fit went out raw, about one page in sixteen,
  its cut tail row glued to the cursor line, and a client stopped paging
  there; the walk is the pure `dl_export_walk()`, host-tested).
  **The files a request walks (2026-12-15).** A request lists up to 64 of
  the stream's files: the oldest ones from its `since` on, in the order of
  their names, wherever they sit in the card's folder (the pure
  `dl_export_files_t` in `data_logger_cursor.c`, host-tested;
  `dl_export_list_files()` reads the whole folder into it). When its list
  is through and the card holds newer files it says `more: true`: the
  reader comes again from the cursor and that request lists the next
  ones. Until then a request took the first 64 entries the folder handed
  over, which is the order the files were made in, while the card keeps
  up to `max_files` of them (100 unless set, 500 at most). From the 65th
  file on, the file being written was not in the list, and the route
  answered every pull with no rows, `more: false` and the cursor at the
  end of the 64th file, with no error anywhere: a user's Store and forward
  filled in the drives for a few days and then stopped, and the web
  dashboard's charts and the GPS track read the same list. Once retention
  deleted the oldest files, new ones took the freed places at the start of
  the folder and were served again, with the files in between passed
  over. Fixed with it: a page whose line or byte budget ran out exactly
  at a file's end answered with that file's start and `more: false` (the
  reader read the file again, and one whose page was as long as the file
  stood still); the cursor now names the next file and `more` is true.
  Bench: `.\test.ps1 logexport` (`LOG EXPORT PASS`).
- **Store and forward (2026-11-06).** A car away from home logs its
  parameters here (`autopid_log` on, `format` jsonl or csv); once it is
  back, the Home Assistant integration (`meatpi-multi-device` branch)
  pulls the rows through the export route from the cursor it kept and
  imports them into each sensor's long-term statistics at the recorded
  hours. The device's part: `GET /api/logger` reports `format`,
  `autopid_log` and an `export{reads, rows, bytes, age_s (-1 = never),
  cursor}` block (what a consumer has read), the `logger` command prints
  the same line, the web UI's Automate > Home Assistant card has a Store
  and forward switch that stages the three keys, and every export read
  that carried rows is reported to the composition root
  (`data_logger_set_reader_cb()`, `data_logger_reader_cb_t`), which hands
  it to `sleep_manager_activity()`: a car at home has its engine off and
  the sleep countdown running, so the read pushes the countdown out a
  minute at a time (ten minutes at most), and the backfill finishes before
  the entry instead of waiting for the next drive. With a VPN on
  (`vpn_manager.enabled`) the card warns that the integration reaches the
  device away from home too and pulls the log over mobile data as well
  (Ali, 2026-11-06: the pull stays as it is, no network rule, a warning).
  Bench:
  `tools/testbench/ha/ha_history_backfill_bench.py` (`.\test.ps1
  habackfill`, `HA BACKFILL PASS`) against the bench Home Assistant.
  **What the unit says about its readers (2026-12-15).** `export{}` also
  carries `recent[]`: the last 8 requests the two routes answered since
  the boot, the oldest first, each `{age_s, route ("export" or "gpx"),
  since (as asked: a cursor, an epoch, or "" for the oldest file), rows
  (points for a track), bytes (0 for a track: that route does not count
  them), files (the stream's files of the format on the card), cursor
  (where the answer ended), more, gone (the reader went away before the
  end), peer}` (`data_logger_reads.c`; RAM only: a
  restart, and so a wake from sleep, starts it empty). The `logger`
  command prints the same entries. A read that carries rows after five
  minutes without one is one I line (`<peer> reads the recorded rows
  again: {...}`): a reader starts to catch up. Every other request is a D
  line. With it "Home Assistant did not fill in the drive" can be read off
  the unit: was it asked at all, from which address, from which cursor,
  and what did it answer. The integration keeps its own record of every
  catch-up, which outlasts the unit's restart (its diagnostics).
- `GET /api/logger/gpx?since=<cursor|epoch>&until=<epoch>&limit=<points>`
  (2026-11-06, `data_logger_gpx.c`): **the GPS track.** The fix is published
  as the AutoPID parameters `gps_latitude`, `gps_longitude`, `gps_altitude`,
  `gps_speed`, `gps_heading` and `gps_satellites`, so Store and forward
  records it; this route gathers those rows by stamp (one fix = one point,
  within 0.2 s: the fields of one fix share a stamp to the millisecond,
  and a 1 Hz track must not merge neighbours) into a static PSRAM table
  of up to 4000 points (sorted;
  rows out of order find their point) and writes a GPX 1.1 document: a
  `<trkpt>` per fix with `<ele>`, `<time>` and `<extensions>` (speed in
  m/s, course, satellites), a new `<trkseg>` after ten minutes without a
  fix, and a trailing comment `<!-- cursor="<file-epoch>:<offset>"
  more="true|false" points="N" -->` to continue from (`limit` default 2000,
  max 4000; 3 MB read per request). jsonl or csv only (400); one request
  at a time (409). It walks the files the export does (since 2026-12-15:
  the 64 from `since` on in the order of their names, `more="true"` when
  the card holds newer ones or the next file is not read yet; until then
  the first 64 of the folder, see the export). It counts as an export read
  (the counters, the list of the last requests as `route: "gpx"`, the
  reader hook). Home Assistant's own history cannot hold a position (no past
  state, no statistics for a location): the time series lives in this
  file. The Logger page's GPS track card downloads it for a window; the
  HA integration's `wican.save_gpx` service saves it under `www/wican/`.
- `POST /api/logger/gate` `{"enabled":bool}`: runtime (non-persisted)
  gate for BOTH streams; the HTTP twin of the `logger.enable`/
  `logger.disable` event actions. Resets on reboot.
- CLI `logger`: both streams' status, the clock line, the export line and
  the last requests of the export routes (one JSON object a line);
  `logger test <rows> [<source> <name> [<age_s>|@<epoch_s> [<step_ms>]]]`
  queues synthetic records (`i * 0.5`; the default `test.value` stamped
  now, or any `source.name` starting `age_s` ago, or at the absolute
  `@<epoch_s>`, at `step_ms` apart with explicit stamps: the
  store-and-forward bench's known series in past hours, two series on
  the same stamps for the GPS track),
  `logger frametest <n>` synthetic frames (engine throughput without a bus).

## What the logger tells about its data (2026-12-05)

The recorded data is the owner's: where the car was, when, how it was
driven. The firmware's security log files who took it off the device and
when the logger removed some of it (`security_log/README.md`, the class
`data`: `data_read`, `data_expired`). The logger does not know that log. It
tells one listener
(`data_logger_set_audit_cb()`, `data_logger_audit_cb_t`), which the
composition root sets:

| `data_logger_audit_t` | When | The peer |
|---|---|---|
| `DATA_LOGGER_AUDIT_EXPORT` | `GET /api/logger/export` answered with at least one row (also when the reader went away half way) | the reader's address |
| `DATA_LOGGER_AUDIT_TRACK` | `GET /api/logger/gpx` answered with at least one point | the reader's address |
| `DATA_LOGGER_AUDIT_RETENTION` | the writer removed a stream's oldest file because the stream holds more than `max_files` / `can_max_files` | `""` |

The listener is called on the calling task (the web server's worker, the
logger's writer) and must not block: the firmware's one queues a record.
A read at the tail that carries no row (the dashboard's idle poll) is not
reported. A log file fetched whole, replaced or deleted goes through the
file routes, which file it themselves (`api_http/README.md`). Proof on a
unit: the firmware's stage `seclog`, leg m.

## Sleep: nothing is logged while the unit sleeps (2026-12-10, issue #1128)

The unit's sleep is a row of 2 s naps, and between two naps whatever is
ready runs for a few milliseconds. The sleep entry stops the writer (the
card goes down with the rest), but a rule that fires in such a gap still
called `logger.write`, and its row waited in the ring behind the stopped
writer until the boot after the wake wrote it. Nobody had meant the unit to
log asleep; it was what a stop without a closed intake left over. The
report (a rule that logs the 12 V battery every 5 s, a sleep of 13 hours)
came back with the sleep's last 2.8 hours, because the ring holds 2048 rows
and drops its oldest, and in one of two such sleeps without the row a rule
writes at `sleep.state` = `sleeping`.

Ali's decision, 2026-12-10: the unit does not log while it sleeps. What was
logged before the sleep is kept whole, and the rows go on with the boot
after the wake (a wake is a restart). Three parts:

- **The intake closes at the sleep entry.** The firmware's sleep sequence
  calls `data_logger_stop_for_sleep()` in place of `data_logger_stop()`: it
  closes the intake first and stops the writer behind it. From that call on
  no row is taken from any producer (`data_logger_write()`,
  `data_logger_write_at()`, the value sinks, the frame front end): the call
  returns `ESP_ERR_INVALID_STATE`, the answer of a logger that is disabled,
  and no name is taken for a row that is not. The rule action
  `logger.write` returns `ESP_OK` then: a rule that fires asleep is no
  error, and an error would be one W line of the rule engine per firing,
  all night. The next `data_logger_start()` opens the intake, which after a
  sleep is the next boot's. A plain `data_logger_stop()` (a restart) and a
  pause leave it open, as before: their rows wait and are written. CAN
  frames the bus had handed over and that still sat in the front end's own
  queue (256 frames) when the intake closed are not taken either: the sleep
  entry stops the bus one call earlier, so on a busy bus that is the last
  few milliseconds before the entry.
- **The stop writes what is queued.** `data_logger_stop()` closed the files
  at once, and the rows of up to the last `flush_ms` stayed in the ring.
  Now the writer writes what is queued before it closes
  (`flush_at_stop()`: only into files that are open, the parameters first,
  until 1.5 s after the stop was asked for and with a look at the time
  every 256 records, because the caller waits 3 s for the park and then
  takes the card away. The time counts from the request, not from the
  moment the writer gets to it: a lap the stop found under way has had its
  share by then, and one that ran longer than the 1.5 s leaves nothing for
  this write). What does not fit stays queued and is written by the next
  boot: on the bench card three batches of sqlite fit at the most, 768
  rows, which is more than `flush_ms` lets queue up unless it is set to
  tens of seconds under a heavy load (the stage `logsleep` does that: 14
  rows a second and a flush every 60 s; its run of 2026-12-10 08:40 left
  81 rows of one sleep entry for the boot after the wake and none of the
  other). They are rows from before the sleep either way. A
  pause by `logger.disable` or the gate writes nothing at its start: the
  rows from before the trigger are what a pause keeps.
- **`sleeping` is said before the entry.** In `sleep_manager`: a sleep by
  request, by the critical floor or by the boot-loop guard published
  `sleep.state` = `sleeping` behind the entry sequence, and the sequence is
  where the logger stops. Now every path publishes it first, so a rule's
  row for it is queued before the intake closes and on the card before the
  unit goes down.

What a file shows of a sleep: the rows up to the entry, the row of
`sleeping` if a rule writes one, then nothing until the first row of the
boot after the wake. A state the unit reaches asleep (`wake_pending`, when
the voltage is back) has no row. Measured on the bench unit before the
change, 2026-12-10: 14 rules on a 1 s timer wrote 14 rows a second awake
and about 1.6 a second asleep.

Proof: the firmware's stage `logsleep` (Testing).

**The one exception is the user's own choice (Ali, the same day).** A rule
with "Run while WiCAN sleeps" (`asleep`, event_manager's README, "While the
unit sleeps") whose action is `logger.write` logs asleep: the rule engine
adds `"asleep": true` to the action's `with`, and the action then writes
past the closed intake (`dl_write_asleep()`, the same push with the gate
open). No other producer has that door, and a rule's own `with` cannot
open it (the engine takes a key of that name out of every rule's `with`).
The row goes into the parameter
ring with the time of that moment and waits there: the card is down, the
writer is stopped. The ring lies in PSRAM that outlives the wake's
restart, and the boot after the wake writes it. `logger.write` is of the
class `local`: no wake is asked on its account. What that costs is the
ring: 2048 rows, the oldest dropped when it is full and counted ("A full
queue"), so a rule that logs every 5 s through a night keeps the last 2.8
hours, and one that logs every 5 minutes a week. The rule engine's floor
of one firing a minute asleep makes that 34 hours at the least for one
rule (the rules share the ring). A power cut while asleep loses the rows
that waited. Proof: the firmware's stage
`sleeprules`.

## A full queue (2026-12-10, issue #1128)

The param ring holds 2048 records (`DL_RING_LEN`) and drops its oldest when
it is full. That takes a writer that is away while the producers go on: a
card that is out or slower than the producers, a pause (`logger.disable`,
the gate, an export that reads the file). Until 2026-12-10 it went unsaid:
`dropped` lived in the ring's header and a restart set it to 0, and nothing
in the file showed where rows were missing. (The unit's sleep was the third
such case and the one of the report; it is none any more: "Sleep".)

- **The count goes over the restart.** The boot that adopts the ring keeps
  the number first: `dropped_last_boot` (and `can.frames_dropped_last_boot`)
  on `GET /api/logger`, `the boot before: dropped P+F` in the console's
  `logger`, and one W line at the start when it is not 0 (`the last boot's
  queues were full: N row(s) and M frame(s) dropped, the oldest ones`). Every
  boot adopts the ring, with the logger disabled too, so the number is the
  boot before's. A power cut loses the envelope and the count with it.
- **The file says where.** The ring counts its dropped records a second
  time (`gap`: those the file has no marker for yet). They all lie in front
  of the next record the writer takes, so the next batch starts with one row
  of its own: `logger.dropped` = how many are missing there, with the time
  stamp of the row that follows it (`write_gap_row()`, the pure
  `dl_recover_gap_marker()`). The count is taken off when the batch is on
  the card, so a batch that failed writes the row again. It is an ordinary
  row of the params stream in every format, also in the export (a reader
  that only knows its own names skips it: Home Assistant's import counts it
  among the names without a sensor). The frame stream has no row for it (a
  frame file holds frames only): its count is `frames_dropped`. With the
  name table full the row cannot be written (no name for it): that hole
  stays unmarked, and the counters tell.

Proof: the host test `test_gap_marker_takes_the_next_records_place_and_
carries_the_count`, and the firmware's stage `logsleep` (Testing).

Three limits, read out of the code in the review of 2026-12-10. None was
seen on the bench and none was made there (the first needs a push inside a
window of microseconds, the second a boot that ends within moments of its
start, the third a memory fault), so nothing was changed for them:

- **A marker can be one short, and the one behind it one batch late.** The
  writer reads the count, then takes the batch's first record. A record the
  full ring drops in between (a producer pushing while the writer writes)
  is missing in front of that first record but counted by the next batch's
  marker. The same holds for records dropped while a batch is being
  written: their marker opens the next batch. The numbers of all markers
  together are right.
- **`dropped_last_boot` can be said a second time.** The adoption sets the
  ring's own count to 0 in the processor's cache; the PSRAM chip gets that
  with the line's next write-back (the first batch, a restart through the
  shutdown hook, or the cache giving the line up, which a running system
  does within moments). A boot that ends before that hands the old count to
  the boot after it once more.
- **The two counts have no check of their own.** The envelope's checks cover
  its header, the name table, a ring's positions and every record, not
  `dropped` and `gap`. A bit that flips there in an envelope that passes
  otherwise is a wrong number on `/api/logger` and in one marker row.

## Time (2026-10-13, issue #984)

Every stamp is **UTC epoch milliseconds from the system clock** at the
moment the record was taken (`gettimeofday`; file names carry the epoch
of their open). The system clock is rtc_manager's business (restored from
the RX8130 at boot, SNTP on every connect, a manual set); the logger's
business is what happens to rows when that clock is set or moves:

- **Every record carries the monotonic time it was taken at** beside its
  wall stamp (`mono_ms`, in what used to be the record's padding: 32
  bytes as before). Before every batch the writer catches up with
  rtc_manager's clock steps by generation and **re-bases the rows queued
  before a step** (adds the step's delta), so rows produced before an
  SNTP sync and written after it carry corrected stamps. A record with
  an explicit stamp (`data_logger_write_at`) or one salvaged from before
  a reset is never re-based (`DL_REC_ABS`).
- **The relative formats (asc, mf4, blf) take their time from the
  monotonic stamps**: a wall step cannot make them negative or run
  backwards. mf4 and blf re-patch their header start at every commit and
  at the close from the wall clock as it is then, so a file whose clock
  was set or stepped while it was open carries the corrected start; asc
  keeps the date it was opened with (the journal has the rest).
- **Rotation on the clock**: the first valid clock of a boot and any step
  of a minute or more (`DL_CLOCK_ROTATE_MS`) close both files and open
  new ones named by the corrected clock (a backward step keeps the names
  monotonic: `newest + 1`, the order on the card stays the order of
  writing). Smaller steps are journaled and marked, not rotated. A boot
  without a valid clock never resumes a file whose rows were stamped by a
  real clock: it opens its own (named `newest + 1`, the rows at 1970 +
  uptime), and the first valid clock rotates again.
- **The clock journal `/sd/logs/clock.jsonl`**, one JSON object per line,
  written only when something happens (standard 11), bounded to the
  newest 32 KB past 64 KB: `boot` (the restart tracker's boot count, the
  wall and the uptime at the writer's first lap, whether the clock was
  valid), `valid` (the first valid clock of the boot) and `step` (every
  later set) with `ts_before`, `ts_after`, `delta_ms`, `source` and the
  files that were open, `rotate` (from, to, why). The device's own record
  of what its clock did: `tools/log_clock.py --show` prints it,
  `--journal clock.jsonl --rebase <file>` re-bases a jsonl, csv, candump
  or .wdl file written before a step from it (no guessing per boot).
- **In-band markers** where the format has room: jsonl `{"ts","event":
  "clock_step","delta_ms","source"}`, params csv `ts,logger.clock_step,
  delta`, sqlite table `clock_steps(ts, delta_ms, source)`, `.wdl` record
  `0x04` (only as the last record before a close: an older reader stops
  at it as at a torn tail). candump, asc, mf4, blf and the CAN csv rely
  on the journal alone. `/api/logger/export` never emits a marker as a
  point and names each file's rows with a `{"_file":"<name>"}` line.
- `GET /api/logger` `clock {valid, source, steps_this_boot,
  rotations_by_clock, journal_bytes, journal}`; `logger` prints the same
  line; the web UI's Logger card says how the clock was set and what
  moved, the Files table labels files the journal lists ("clock not set
  until ..."), the dashboard history re-bases points per file with the
  journal.
- Not changed: stamps before the first valid clock stay 1970 + uptime
  (the journal and the UI say so); the logger never withholds rows
  waiting for a clock (a car-only unit without internet still logs). The
  unsynced rows of a device that never syncs cannot be re-based (no step
  ever): the journal's `boot` lines segment them per boot.

## Robustness (power cuts, crashes, corrupt files)

See `ROBUSTNESS.md` (2026-09-07): the fail-case matrix and what each
case costs. In short: a sqlite batch is flushed and synced to the card, but
a commit is not atomic across a power cut (found 2026-12-03: the port keeps
the rollback journal in RAM and runs no PRAGMA, `ROBUSTNESS.md` "What the
SQLite port does not do"); a `.db` file from the card is resumed only when
its schema is the logger's own, word for word, and is set aside like a
corrupt one otherwise (`ROBUSTNESS.md` "A database file that is not the
logger's"); text and `.wdl` files get
their torn tail cut on resume; a corrupt file is set aside as
`<name>.corrupt` (fault `logger_file_corrupt`, best-effort salvage into a
fresh file of the old name, `tools/db_recover.py` for the thorough pass)
and logging goes on in a new file; the name table and both rings live in a
PSRAM `.noinit` envelope so a crash or watchdog loses as little of what
is queued as can be (`salvaged` in `/api/logger`); the boot keeps the
names those records point at and frees every other one (2026-11-29, "The
name table"); every queued record
carries a check and the next boot drops one that did not reach the PSRAM
chip whole before the reset (`salvage_dropped`, case 6: without it such a
record was written under another parameter's name); `data_logger_stop()`
is synchronous and an `esp_restart` shutdown hook calls it and then
writes the envelope to the chip, so sleep entry and every planned restart
close the files first and carry the rest over intact. The sleep entry's own
stop closes the intake first (`data_logger_stop_for_sleep()`, 2026-12-10:
"Sleep").

**A unit short of internal RAM (case 14, 2026-11-14).** The logger takes
the internal RAM its files need once, at its start, and keeps it: the
4 KB DMA-capable stdio buffer of each active stream that writes through
one (every format but sqlite). Until then the buffer was taken at every
open and freed at every close, and a file is closed more often than it
looks: a rotation, a clock step, a write error, and every pause of the
gate, which is how the web UI reads the active file (the Logger page's
download, the dashboard's history). On a unit whose internal heap had no
4 KB block left by then the next open failed, three in a row latched
`logger_storage_error`, and every record from there on was dropped on a
good card (the field report of 2026-11-13: 5.3 KB free, the largest
block 3.6 KB). Below `DL_OPEN_RAM_MIN` (1 KB in one free block of the
DMA-capable internal heap) no open is tried at all: `fopen()` needs a
lock from the C library, and the C library aborts the unit when it cannot
have one (the crash report of 2026-11-07, task `dl_writer`, in the sqlite
engine's open), and every card transfer of a sector the file system keeps
in PSRAM needs a one-sector bounce buffer from that heap. The fault's
detail then reads `params: out of internal RAM` (or `can: ...`), not
`params`, and a fault whose own latch found no RAM is tried again every
lap and paid at the latest when the file opens again. Under the same
floor an engine's "this file is corrupt" is no verdict about the file:
the card reads fail for want of the bounce buffer and sqlite takes the
zeros of a short read for "file is not a database"; the file is closed
and tried again, never set aside (or deleted when the rename fails the
same way) on that word. Two neighbours of the same state were fixed with
it: a close that cannot flush no longer leaves the file locked
(`external_storage`, the `f_close` guard), and a download of a card file
no longer depends on the flash worker (`filesystem`, the stream helpers).

## Testing

- Host: `host_test/` (64 tests: file-name/prefix rules, the export's start, `since` parse, line and window rules,
  the files a request lists (2026-12-15: from the request on, the same
  list in any folder order, a walk over 500 files that reaches every one
  in 8 requests, the edges, the record of a request as JSON and its
  longest form), hex filter
  parse, `.wdl` + csv frame-encoder golden vectors, the recovery
  helpers (torn text/.wdl tails, set-aside names, salvage sanity, CRC,
  the floor under an open, the fault's detail, no corrupt verdict under
  the floor),
  and the clock rules (the 32-byte record layout, the re-base incl. the
  modulo-32 stamp compare, the monotonic relative time under a backward
  wall step, the rotation rule, the journal lines and markers byte-exact,
  the mf4 start offsets), and the name table's rules (`test_registry.c`,
  2026-11-29: the name rule, a name found at its slot, every one of 2304
  names taken and the next refused, the check that follows a new name
  with one value and catches a changed, a missing and a swapped name, a
  table from PSRAM judged before it is walked, the sweep that keeps what
  a queued record points at), and the row that marks dropped records
  (2026-12-10: the count, the stamps and the flags of the record behind
  the gap)).
- A sleep, and a full queue: `tools/testbench/system/log_sleep_gap_bench.py`
  (`.\test.ps1 logsleep`, `LOG SLEEP GAP PASS`, 2026-12-10, issue #1128):
  rules that write 14 rows a second and one row at every `sleep.state`; a
  sleep by request and one by voltage (the row of `sleeping` and every row
  before it on the card before the unit went down, no row stamped inside
  the sleep, nothing dropped, no marker, rows again after the wake), and a
  restart with the queue full (the count on `/api/logger` and in the log,
  ONE marker row with the number of rows missing, in front of the first row
  kept, as large as the hole is long). TESTING.md.
- A card with many files: `tools/testbench/system/log_export_bench.py`
  (`.\test.ps1 logexport`, `LOG EXPORT PASS`, 2026-12-15): 80 parameter
  log files uploaded beside the logger's own (81 on the card, the file
  being written is entry 82 of the folder); the export walked from the
  start and from a kept cursor, the track route document by document:
  every file served in the order of the names, every seeded row and fix
  exactly once, the walk ends in the file being written and the next pull
  gets the rows written since; a page as long as a file goes on with the
  next file; the same after the ten oldest files were removed and ten
  newer ones took their places at the start of the folder; `export.recent[]`
  names the requests. TESTING.md.
- The name table: `tools/testbench/system/log_names_bench.py` (`.\test.ps1
  lognames`, `LOG NAMES PASS`, issue #1107): 400 new names from the
  console (`logger names`) all held and in the file with their records,
  the table filled to its cap and 50 names beyond (counted, one W line,
  the fault), a plain restart that frees the names while 5 records queued
  behind the paused gate are written under their own name. TESTING.md.
- A burst right after a restart: `tools/testbench/system/log_burst_bench.py`
  (`.\test.ps1 logburst`, `LOG BURST PASS`, 2026-12-03): 8 rounds of a
  planned restart and three bursts of 20000 frames from the console
  (`logger frametest`); every burst queued, no reset, nothing dropped, and
  the round's files hold all 60000 frames once and in the order they were
  queued (ROBUSTNESS.md "A cache line written back while the other core
  uses it"). TESTING.md.
- Live: `tools/testbench/data_logger_bench.py` (`test.ps1` stage
  `live datalog`), the full format matrix with CONTENT validation
  (python sqlite3 / csv / wdl_dump byte-exact vs PCAN-sent frames),
  the autopid sink leg, the id filter leg, rotation/retention, the
  runtime gate, and the paced CAN-rate benchmark. CAN legs self-skip
  without a PCAN.
- The clock: `tools/testbench/system/log_clock_bench.py` (`.\test.ps1
  logclock`, `LOG CLOCK PASS`): an SNTP actor on the Pi steps the DUT's
  clock forwards and backwards while the logger writes (the journal, the
  markers, the re-based rows, the mf4 times), the unsynced boot after
  `rtc --forget` and a PSU power cycle, the re-base tool. TESTING.md.

## Why the sqlite pragmas look like that

Legacy toggled `journal_mode` per store call and got the DELETE-journal
worst case; setting the pragmas once + batching was the 5.6× fix
(`BENCHMARKS.md`: legacy 130 → tuned 724 rows/s; littlefs-on-SD
rejected, 7 to 13× slower everywhere). Since 2026-09-07 `sq_open` asks
for `journal_mode=PERSIST` and `synchronous=FULL` (ROBUSTNESS.md case 1).

Read this with one fact found on 2026-12-03: **the port runs no PRAGMA at
all** (its file layer answers each one itself, `sqlite3/PROVENANCE.md`
"What the port does not do"). So the gain measured in `BENCHMARKS.md`
cannot have come from a pragma: what is left is the batching and the
prepared statements (not measured again). The statements stay in the code
as the record of what is meant, and become live the day the port passes
them on.

## Footprint

PSRAM, static, measured from the link map on 2026-11-29: the envelope
456,864 B (`.ext_ram_noinit`: the name table 129,024 B = 2304 names of
56 B, the param ring 65,536 B = 2048 records of 32 B, the frame ring
262,144 B at the 8192 cap, the header) and the name table's index 8,192 B
(`.ext_ram.bss`). The name table was 14,336 B until that day: the change
of issue #1107 costs 122,880 B of PSRAM (the bench unit's PSRAM heap had
2.4 MB free at its lowest before it). Not measured again: the writer's
10 KB and the drain's 3 KB stacks and the CAN queue. Plus ALL sqlite heap
(SQLITE_CONFIG_MALLOC → PSRAM). Internal: one 4 KB
DMA-capable stdio buffer per ACTIVE stream of a format that writes
through one (csv, jsonl, binary, candump, asc, mf4, blf; not sqlite):
heap, taken when the logger starts and kept until the reboot (since
2026-11-14; until then per open file, freed at close: see Robustness),
4 KB with the params stream alone, 8 KB with the CAN stream too, nothing
with the logger off; it must be DMA-capable or sdmmc bounce-buffer
allocs fail under pressure. Plus the FreeRTOS objects. The
writer/drain PSRAM stacks are safe because they only touch the SD
card via SDMMC, never internal flash (§2 corollary doesn't apply).
