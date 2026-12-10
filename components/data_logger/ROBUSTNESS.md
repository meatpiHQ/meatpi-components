# data_logger: robustness against power cuts, crashes and corrupt files

Written 2026-09-07 after the bench unit's params database went "disk image
is malformed" (many hard resets that day) and the logger sat in a loop
(reopen, insert fails, reopen) dropping every record. meatpi's brief:
*"use the PSRAM to reduce the number of writes; recover as much data as
possible; a corruption must never stop us from booting and must be
flagged; stop writing on a user restart and before sleep; map out the
fail cases and work through them."*

Note on power: the OBD port stays powered with the ignition off, so a
power cut is a battery disconnect, an unplug, a brown-out or a reset,
not every drive. It still has to be survivable.

## Where the data sits

```
producers ──► PSRAM rings (params 2048 rec, frames ≤8192 rec) ──► writer task ──► card
              .noinit envelope: survives warm resets                 one batch per
              (registry + both rings, validated at boot)             flush_ms / batch_rows
```

A record is in exactly one of three places: the PSRAM ring, the batch in
flight (inside one sqlite transaction / one stdio buffer), or committed
on the card. The table below says what happens to each place per case.

## Fail-case matrix

| # | Case | Before | Now | Still at risk |
|---|---|---|---|---|
| 1 | Power cut / EN reset **mid-commit, sqlite** | `journal_mode=MEMORY` and the port compiled with `SQLITE_NO_SYNC`: a torn commit left the file malformed; the logger reopened the same file forever and dropped every record | Meant since 2026-09-07: the port syncs, `journal_mode=PERSIST` + `synchronous=FULL`, a commit is atomic and the next open rolls a hot journal back. **Found 2026-12-03: not so** ("What the SQLite port does not do" below). The flush and `fsync` after each batch are real (`esp32_Sync`), but no PRAGMA runs and the port keeps the rollback journal in RAM, so a cut in the middle of a commit can leave a torn file. A torn file is caught when a table scan at resume or a later write meets the damage (case 5: set aside, salvaged), not before | the batch in flight (≤ `flush_ms` of samples); a file torn by the cut (case 5 for what SQLite can still read). **Counted with 350 power cuts on 2026-12-04** ("A power cut while the SQLite file is written" below): the file was damaged by 66 % of the cuts under a full-rate burst and by 10 % with light traffic, the firmware noticed one damaged file in five, and rows it had counted as written were gone after 23 % of the cuts under the burst |
| 2 | Power cut mid-write, **text** files (csv / jsonl / candump / asc) | the torn last line stayed; the next boot appended after it | resume cuts the file back to its last newline (`dl_recover_text_keep`, `truncate()`) before appending | the torn line + the batch in flight |
| 3 | Power cut mid-write, **binary .wdl** | a torn record made everything after it unreadable; the next boot appended after the garbage | resume walks the file and truncates to the last complete record (`dl_recover_wdl_scan`); files over 16 MB are not resumed (the walk is a full read): a new file starts. `wdl_dump.py` already stops at a torn tail | the torn record + the batch in flight |
| 4 | Power cut, **mf4 / blf** | single-use files with in-place header patches per commit | unchanged: a cut leaves stale header counts, readers see fewer records | the batch in flight |
| 5 | **Corrupt file** found: at resume (`PRAGMA quick_check`, files ≤ 8 MB) or at a write (`SQLITE_CORRUPT` / `SQLITE_NOTADB`) | reopen loop, no flag, every record dropped | the file is set aside as `<name>.corrupt` (its `-journal` deleted, at most 2 set-aside files per stream), fault code `logger_file_corrupt` latches in NVS (System Monitor, `/api/faults`), what sqlite can still read is copied into a fresh file with the **old name** (≤ 120 s budget; it keeps its place in the series. The salvaged file has no `ts` index: the port's VFS has no temp files for the sort, so the index build fails on the device and is logged as a warning, the file is complete, queries walk it; `CREATE INDEX records_ts ON records(ts)` on a PC adds it), logging continues in a **new** file. `/api/logger` reports `corrupt`; the Logger page shows a banner; the File Manager labels the file; `tools/db_recover.py` does the thorough pass on a PC | rows sqlite cannot read |
| 6 | **Crash / watchdog / restart without the clean stop** | the rings were `.bss` (zeroed at boot): every queued record lost | registry + rings live in a PSRAM `.noinit` envelope (magic, version, caps, CRC over the registry names, index sanity, per-record sanity: `data_logger_recover.c`); the next boot writes them **before** anything new and reports `salvaged`. **Since 2026-11-22** (envelope version 3, "The data cache and a reset" below): every record carries a check over its fields and its push number, a record and a ring's indices are one cache line each, and the boot keeps a record only when its check holds for its place (`salvage_dropped` counts the rest). **Since 2026-11-29** (envelope version 4, issue #1107, "The name table and a reset" below): the name table has 2304 slots, a new name and the header reach the chip at once, and the boot keeps only the names a carried record points at | the records whose cache line had not reached the PSRAM chip at the reset (the newest few; none after a planned restart, whose shutdown hook writes the envelope to the chip); the batch in flight is committed or rolled back (case 1) |
| 7 | **User restart** (web UI / CLI / MQTT), settings apply, OTA, factory reset | `esp_restart()` mid-write | an `esp_register_shutdown_handler` hook flushes and closes both files (synchronous `data_logger_stop`, ≤ 3 s) before the reset. Since 2026-12-10 the stop first writes what is queued, until 1.5 s after it was asked for (README, "Sleep": the stop writes what is queued) | nothing |
| 8 | **Sleep entry** | `data_logger_stop()` only flagged the writer; main unmounted the card a few calls later, possibly with files open | `data_logger_stop()` waits for the writer to park (files closed) before returning. Since 2026-12-10 the sleep entry calls `data_logger_stop_for_sleep()`: the intake closes first (the unit does not log while it sleeps: a rule that fires between two naps gets no row, README "Sleep"), then the writer writes what is queued (the same 1.5 s), so the rows from before a sleep are on the card | nothing from before the sleep; by design no row from inside it |
| 9 | Card removed while logging | writer parks, rings keep absorbing (drop-oldest), resumes on mount | unchanged | ring overflow while the card is out |
| 10 | Card full / persistent write errors | errors counted, handle dropped, retried every 2 s (log spam) | same, plus after 3 consecutive open failures a `logger_storage_error` fault and a 10 s back-off | new records once the ring overflows |
| 11 | FAT-level corruption / mount failure | external_storage reports no card; writer parks | unchanged: nothing the logger does runs on the boot path (the writer task is asynchronous), so a bad card never stops the boot | everything until the card is fixed |
| 12 | Clock not set / stepped | monotonic names (`epoch+1`); rows at 1970 + uptime until SNTP, then every later row jumped; the relative formats went negative on a backward step; nothing said so | (2026-10-13, issue #984, README "Time") every record carries its monotonic stamp, the writer re-bases the rows queued before a step, the relative formats take their time from the monotonic clock, the first valid clock and any step of a minute or more rotate the files (a boot without a clock never resumes a synced file), the clock journal `/sd/logs/clock.jsonl` and the in-band markers say what happened, `tools/log_clock.py` re-bases old files from it | rows written before the first valid clock keep 1970 + uptime (journaled); a device that never syncs cannot be re-based |
| 13 | EN-pin reset / flash on the bench | - | PSRAM keeps most bytes but with bit errors: the envelope's CRC rejects it and the logger starts clean (seen: restart_tracker reports a fresh state after every EN reset) | queued records (as cases 1 to 3) |
| 14 | **Internal RAM short** (the heap in fragments or nearly gone, whatever took it) | the 4 KB DMA-capable stdio buffer was taken at every open and freed at every close: a file closed by a rotation, a clock step, a write error or a pause of the gate (the web UI reads the active file that way) could not be opened again once the internal heap had no 4 KB block left; three failed opens latched `logger_storage_error` detail `params`, the Logger page showed no file and Dropped rose, on a good card (field report 2026-11-13: 5.3 KB free, largest block 3.6 KB). With next to nothing free: `fopen()` aborted the unit, the C library found no RAM for the stream's lock (crash report 2026-11-07, task `dl_writer`, the sqlite engine's open); the card's reads and writes failed for want of the SD driver's bounce buffer, and sqlite read the zeros of a short read as a corrupt file, which the logger then tried to set aside | (2026-11-14) the buffer is taken ONCE, at the logger's start (the engine's `reserve` hook, the first open when the start found none), and kept until the reboot: an open asks the internal heap for about 100 bytes, not for 4 KB in one block. Under `DL_OPEN_RAM_MIN` (1 KB in one free block of the DMA-capable internal heap) no open is tried: the stream waits, the rings absorb, nothing aborts; and an engine's "corrupt" is no verdict about the file there (it is closed and tried again, never set aside). The fault's detail says `params: out of internal RAM`, and a fault whose own latch (a task with an internal stack) found no RAM is tried again every lap and paid at the latest when the file opens again. Fixed with it, outside this component: a close that cannot flush no longer leaves the file locked until the card is mounted again (`external_storage`, the `f_close` guard), a download of a card file no longer needs the flash worker (`filesystem`), and the internal RAM guard that latches `internal_ram_low` is started (main) | records while the unit has under 1 KB in one block (the ring overflows after 2048); the batch whose write failed; the other callers of `fopen()` in the firmware |
| 15 | **The writer away for longer than the ring holds** (a pause, no card; until 2026-12-10 also a sleep with rules that log: case 8) | the ring dropped its oldest records; the count was the boot's own, so a restart came back with `dropped` 0, and nothing in the file showed where records were missing | (2026-12-10, issue #1128, README "A full queue") the count goes over the restart (`dropped_last_boot` on `/api/logger`, one W line at the start) and the next batch begins with one row `logger.dropped` = how many are missing there (three limits of the count and the row: README "A full queue") | the dropped records themselves: the param ring holds 2048 |

## Fewer writes

The rings already batch in PSRAM; the write cadence is `batch_rows` (256)
or `flush_ms`. `flush_ms` now defaults to **5000 ms** (was 1000): five
times fewer commits, each one the changed pages and a sync, so the card
sees far fewer, larger writes (not atomic ones: case 1).
The trade: a power cut costs up to 5 s of samples; a crash or a restart
costs nothing (cases 6 to 8). The param ring grew to 2048 records so a
5 s batch at the fastest autopid rate is a small fraction of it.

## Two rules learned on the bench (2026-09-07)

- **No flash writes from the writer task.** Its stack is in PSRAM; a
  flash write turns the cache off and the stack with it (the
  `cache_utils.c:126` assert). Fault codes are latched from a short-lived
  internal-stack task (`dl_store_fault`, data_logger_store.c), never inline.
- **Trust nothing that answers nothing.** With `SQLITE_OMIT_INTEGRITY_CHECK`
  in the port, `PRAGMA quick_check` returned no row and the first build
  set every good file aside. The port now builds the check, yet it still
  answers nothing (`rc 101`), so a missing answer counts as *unknown*,
  never as corrupt, and the effective resume check is the
  `SELECT COUNT(*)` scan of each table that `sq_open` runs anyway: it
  walks a b-tree and returns `SQLITE_CORRUPT` on a torn one. The open
  question was answered on 2026-12-03: the port's file layer answers
  every PRAGMA itself, so none runs ("What the SQLite port does not do"
  below). And SQLite may count a table by its smallest index, so the scan
  does not see all damage to the table itself.

## Boot safety

- `data_logger_init` only adopts the PSRAM envelope and registers
  settings; `data_logger_start` creates the writer task. No card IO on
  the boot path.
- A corrupt or unreadable file is set aside inside the writer task; the
  main loop, HTTP and everything else never wait for it.
- `quick_check` is asked only for files ≤ 8 MB (≈ a few seconds on the
  card); bigger files are trusted until a write fails. It does not run
  today ("What the SQLite port does not do" below).
- Salvage is attempted **once**, right after detection: a crash during
  salvage leaves `<name>.corrupt` (never retried) and a valid, partial
  `<name>.db` that the next boot simply resumes.

## The data cache and a reset (case 6, 2026-11-22)

PSRAM sits behind the CPU's data cache. A write lands in a cache line
(32 bytes as this project configures the S3) and reaches the chip when
the line is evicted or written back on purpose. `esp_restart()` on the
ESP32-S3 disables the cache and resets (`esp_restart_noos()`, IDF 6.0.2
and 6.1; the P4 port calls `Cache_WriteBack_All()` first, the S3 port
does not): what was still in the cache is gone, **one line at a time**.
`log_manager` and `restart_tracker` write their PSRAM state back after
every change (`esp_cache_msync`); the logger's envelope had no such call.

What that did to the rings, found by the Home Assistant drive bench
(`hadrive` run 3: `autopid.EngineRPM` = 95 in the log, 95 being the oil
temperature of that moment) and reproduced with
`internal/issue_wrong_log_row/repro_restart_rows.py` on the bench unit:

- The records lay across two cache lines each: the envelope put
  `param_slots` at an address 16 bytes into a line, so a record's stamp
  and value sat in one line and its parameter number, kind, flags and
  monotonic stamp in the next. **A record whose first line reached the
  chip and whose second did not came back with the right stamp and value
  and the parameter number of the record that slot held a ring length
  (2048 pushes) before.** Range checks pass it; it was written under the
  other parameter's name. 2 of 24 planned restarts (`POST /api/restart`,
  the logger on: the records pushed between the clean stop and the reset).
- **A slot the indices counted while neither of its lines had reached the
  chip came back whole with its previous record**, which was then written
  a second time, minutes after the first (its stamp 4 s to 22 min behind
  the row before it). After a crash (`restart_tracker --panic`, no
  shutdown hook) this was the common case: wrong rows after 15 of 25
  crashes, 19 rows in all.
- A logger that a settings write enabled starts its writer at the next
  boot only: its records queue until the restart of the submit and the
  shutdown hook was not even registered (it was registered at the
  writer's start). That is how the first case showed in the field path:
  Store and forward switched on, Submit, and the last record of the
  seconds in between took another name.

The fix (envelope version 3; an older envelope is dropped once):

- `dl_record_t` gains `check` (16 bits, in what was padding: the record
  stays 32 bytes), made by `dl_recover_record_check()` over every field
  of the record's kind and over the ring's push number (`dl_ring_t.seq`).
  A record that is there in part fails it; so does a whole record of
  another push (the slot's previous one).
- `param_slots`, `frame_slots` and each `dl_ring_t` are aligned to the
  cache line: a record is in the chip whole or not at all, and a ring's
  head, tail, fill and push number move together.
- `ps_commit()` writes the indices, the registry and the queued part of
  both rings to the chip (`esp_cache_msync`); the shutdown hook calls it
  after the clean stop. The hook is registered as soon as the logger is
  enabled (`dl_core_apply`), started or not.
- `ps_adopt()` keeps a record only when it is of the ring's kind, in
  range, passes its check for its place and (a param record) names a
  registry slot in use (`dl_recover_ring_keep()`, pure, host-tested); the
  kept ones are moved together, marked absolute and checked anew. What
  is dropped is counted and logged ("N queued record(s) did not reach the
  PSRAM chip whole before the last reset: dropped").

- `dl_core_commit_indices()` writes the two rings' indices to the chip
  after every batch the writer committed to the card. Without it a crash
  could find the chip's copy of a ring's read position from before that
  batch: the boot adopted the batch's records again (they pass their
  checks, they are the records of those places) and wrote them a second
  time (seen on the bench with the checks in place: 1 of 21 crashes, the
  row's stamp 4.6 s behind the row before it).

What stays as it was: a reset that no code sees coming (a crash, a
watchdog, a brown-out) loses the records whose lines were still in the
cache: the newest ones, at most what was queued since the last batch
(`flush_ms`), and here and there one in the middle of them (the boot
drops it, the rows around it are written). A reset between a batch's
commit to the card and the write-back of the indices leaves that one
batch twice in the file.

## The name table and a reset (case 6, 2026-11-29, issue #1107)

A record names its parameter by a slot number of the name table, so the
table rides in the envelope with the rings: a record carried over a
reset is written under the name its slot holds. Two things followed from
that, and neither had been seen as a fault of the envelope:

- **A name was kept for ever.** Nothing took a name out of the table, and
  a warm reset kept the table whole. A unit that never loses power (the
  OBD socket of a car) collected every name it ever logged. With 256
  slots a config of 351 parameters did not fit to begin with, and after
  an upload that renamed parameters the old names held slots the new ones
  needed, through restarts and new files; only a power cut (the envelope
  fails its check) cleared them. The reporter's routine had become "new
  log file, then pull the power for 30 s".
- **A full table said nothing.** The sinks returned, the value was gone,
  `dropped` and `errors` stayed 0.

Since envelope version 4:

- The boot adopts the rings first and then keeps only the names a
  carried record points at (`dl_reg_sweep`, pure, host-tested); every
  other slot is freed. A producer gives its name again with its next
  value, so nothing is lost by it, and the table after any restart holds
  what is still written (a wake from the unit's light sleep is no boot
  and frees nothing). A carried record keeps its slot and
  its name: the kept slots stay where they are, new names take the free
  ones.
- The table's check in the header is a fold of one value per name (the
  CRC of its source and name, mixed with its slot number by a
  multiplication: a plain XOR of CRCs is the same with two names in each
  other's slots, which the host test caught). A new name updates it with
  that one value, and the name and the header are written to the chip at
  once (`esp_cache_msync`), so the envelope on the chip fits a reset at
  any moment. The sweep's result goes to the chip the same way, and so
  does a clean start: without it the header of a later name would sit on
  the chip beside slots still holding what the power-up left there.
- An envelope of version 3 is discarded once, at the first boot of the
  new firmware (a planned restart: its shutdown hook had flushed the
  files, nothing was queued).

What stays as it was: between two restarts names only add up. 2304 are
what a unit can meet in one run; then the first refused name is a W line
and the fault `logger_names_full`, every refusal counts in
`names.refused`, and a restart (not a power cut) frees the table.

## A cache line written back while the other core uses it (2026-12-03)

The write-back of the indices (above, 2026-11-22) brought a fault of its
own, in the firmware from 6.0.0-beta.15 to beta.17: with the logger on and
a busy CAN stream the unit restarted on its own, and frames could be
written wrongly.

Found by the `live` stage's logger bench (leg 4: three bursts of 20000
frames from the console right after a restart) when it ran again; every
`live` report from 2026-10-14 to 2026-12-03 had skipped it ("USB-NCM
192.168.82.1 not up"). Measured with a loop of that leg (a planned restart,
the log files removed, three bursts; `internal/dl_ring_race/tools/dl_loop.py`):

| Image | Rounds | Ended in a reset nobody asked for |
|---|---|---|
| 6.0.0-beta.17 as released | 14 | 8 |
| the same code in the build of 2026-12-03 | 14 | 7 |
| a test image, the write-back as released | 10 | 5 |
| the test image, the write-back under the lock | 14 | 0 |
| the test image, the write-back through the IDF's frozen path | 14 | 0 |
| this change | 20 | 0 |

The crashes had no one place: `IntegerDivideByZero` in the push (the ring's
length read as 0), `StoreProhibited` in the push's copy (the ring's buffer
read as NULL, or as a wild address), `LoadProhibited` in the pop and in the
binary engine's write (a record of no known kind), once `Cache error`. In
rounds that went through, the count of written frames ran up to 61010,
where it is 60110 to 60122 in every round with the fix (the 60000 queued
and the bench bus's own): more frames were written than had arrived.

**The cause** is the ESP32-S3 erratum CACHE-126, "Cache Hit Error During
Cache Write-Backs" (chip revisions v0.0 to v0.2, no fix scheduled): while a
cache line is written back, an access to that line by an interrupt of the
same CPU or by the other CPU counts as a miss. The line is loaded a second
time, and from then on a read can take the wrong copy and a write can be
lost. The errata page says the IDF works around it; the source says how far
(`Cache_WriteBack_Addr` in `esp_rom/patches/esp_rom_cache_esp32s2_esp32s3.c`,
the same in IDF 6.0.2 and 6.1): the cache is frozen for the other CPU only
for the partial lines at the two ends of a range that is not aligned to the
line size. A whole line goes through the ROM's plain write-back, with this
CPU's interrupts off (`esp_cache_msync`) and nothing that keeps the other
CPU away. `dl_core_commit_indices()` wrote two whole lines back, the two
rings' indices, after every batch and without the lock, while the CAN drain
task on the other core pushed records and read and wrote those very lines.

A probe settled what is at risk (`internal/dl_ring_race/`, two PSRAM lines,
a task that owns their content, a task on the other core that writes them
back, 6 s a mode): on one core, under one mutex, and through the frozen
path there was no wrong word in 27,000 to 210,000 write-backs; a task that
works on OTHER lines (of the same cache set or another) is not disturbed
(226,000 write-backs each); the plain write-back against the SAME lines
from the other core took the unit down every time, also when the other
task only read them. So the lines that are being written back are the ones
at risk, and a reader counts as much as a writer.

**The rule since** (`data_logger_envelope.c`, the notes "The lock and the
write-backs"): whoever reads or writes a line that is written back while
the logger runs holds the logger's lock, and so does the write-back.

- `dl_core_commit_indices()` writes the two index lines back under the
  lock. A push or a pop on the other core waits for it: the write-back
  itself takes a few microseconds.
- The readers of those lines that took no lock take it now: a ring's fill
  and its dropped count (the writer's loop, `GET /api/logger`, the
  console's pacing), the live length of the CAN ring.
- The header's line (the names' count) and a name's lines go to the chip
  when a name is added, under the lock as before. Their readers hold it
  now: the names' count for `/api/logger`, the "is this name in use" of
  every value pushed (`dl_core_param_used()`), and the writer's sweep of
  the file ids at a new file, which takes the lock in steps of 64 names so
  that a producer never waits for the whole table.

What stays as it was:

- The writer reads and writes a name's lines without the lock when it
  writes one of the name's records. A name's own lines go to the chip
  once, when the name is added, and no record of it exists before that
  call returned; a neighbour's write-back shares only the partial lines at
  its ends with it, which the IDF covers.
- The write-back at a restart (`dl_core_commit()`) waits 200 ms for the
  lock and then runs without it: a restart never waits for a producer, the
  reset that follows drops the cache, and what reached the chip has its
  checks (the record's CRC, the rings' sanity, the names' check).
- `log_manager` and `restart_tracker` write their PSRAM state back the
  same way (after every log line, at every change of the restart record)
  while tasks on the other core can touch it. No fault is tied to them;
  they are not part of this change.

## A database file that is not the logger's (2026-12-03)

The card comes out of the unit, and a file can be uploaded to it
(`/api/fs`). A SQLite database file carries SQL of its own, its schema:
triggers, views, the expressions of an index or of a default value. SQLite
compiles that text and runs it when the file is used. Until this change the
logger went on in any `.db` file that had the name of its series, so SQL from
a file on the card ran inside the unit (bench, `.\test.ps1 logdbfile`, the
firmware before the change):

| What the file carried | What happened |
|---|---|
| a trigger on `frames` | it ran with every frame the logger wrote: 255 rows written by the file's own SQL |
| a trigger that calls a SQL function of the port (`shox96_0_2c`) | it ran, 277 rows: the port's functions could be called from a file |
| a view in the place of a table | the stream stood still: "views may not be indexed", a retry every 10 s, no frame written, 7 errors, no fault |

Now a file from the card is not trusted:

- **Every connection is hardened** (`dl_sq_harden` in
  `data_logger_db_schema.c`: the writer's, and both ends of the salvage
  copy) with the settings sqlite.org names for a file
  that is not trusted (`sqlite.org/security.html`): no trigger fires, no
  view opens, a function in a schema runs only if SQLite marks it
  harmless, the schema table cannot be written, and the limits (statement
  length, columns, expression depth, the parser's stack and more) are
  sized for the logger's own statements. The build options set the same
  as the floor (`sqlite3/config_ext.h`).
- **A file is resumed only when its schema is the logger's own, word for
  word** (`dl_sq_file_verdict`: every row of `sqlite_master` must be one of
  the seven objects the logger creates, with the SQL text the logger
  writes). Anything else makes the file a stranger. So does a schema that
  cannot be read, for example a file that asks for the write-ahead log,
  which this build does not have.
- **A stranger is treated like a corrupt file** (case 5): set aside as
  `<name>.corrupt`, byte for byte as it was, the fault
  `logger_file_corrupt` names it, the rows SQLite can read from the
  logger's own tables are copied into a fresh file of the old name (by a
  hardened connection: nothing of the file's SQL runs), and logging goes
  on in a new file.
- **An error that says nothing about the file** (the card, the unit's
  memory) gives no verdict: the file is closed and tried again, never set
  aside for that.
- **The port's own SQL functions are gone**, and SQLite itself is 3.54.1
  with eight more years of fixes (`sqlite3/PROVENANCE.md`).
- **A file written by an earlier firmware is the logger's own**: its
  schema has the same words, and the logger goes on in it (the bench keeps
  a file of 6.0.0-beta.17 as a fixture for this).

What this does not cover: a file whose schema is right and whose pages are
made to hit a fault inside SQLite. Against that stand SQLite 3.54.1's own
checks and the hardened settings; the per-page check the logger asks for
(`cell_size_check`) does not run today (next section).

## What the SQLite port does not do (found 2026-12-03)

Found while the SQLite update was tested, true for every release so far, and
not changed with the update: each is a decision of its own. The details and
the measurements are in `sqlite3/PROVENANCE.md`.

1. **No PRAGMA runs.** The port's file layer answers every PRAGMA itself,
   so SQLite takes it as handled. For the logger: `quick_check` at resume
   and `cell_size_check` never ran, and `journal_mode` and `synchronous`
   are SQLite's defaults whatever `sq_open` asks for. With a port that
   passes them on (a test build) the check of a 0.5 MB file took 0.8 s
   and the stream wrote 260 frames/s against 263 to 273.
2. **The rollback journal is in RAM**, never on the card. A power cut in
   the middle of a commit leaves nothing to roll back with (case 1). What
   that costs was counted on 2026-12-04, next section.
3. **The page cache holds no pages** (1 KB against pages of 4 KB). This is
   the likely reason the SQLite stream writes about 260 frames/s.

## A power cut while the SQLite file is written: the count (2026-12-04)

The bench `log_powercut_bench.py` (firmware repo, `testing/log_powercut_bench.md`)
cuts the unit's supply while the writer commits and reads every file a cut
left with SQLite on a PC: the integrity check, the rows from before the cut,
the frames' numbers without a gap, and the rows the unit had counted as
written. 350 cuts on the bench unit with its own card, SQLite 3.54.1, the
port unchanged, `flush_ms` 5000, `batch_rows` 256:

| | Under a burst (20000 frames, about 0.8 commits a second) | Light traffic (a commit every 5 s) |
|---|---|---|
| Cuts | 250 | 100 |
| The file clean | 86 (34 %, 95 % range 29 to 40 %) | 90 (90 %, 83 to 94 %) |
| The file damaged | 164 (66 %) | 10 (10 %, 6 to 17 %) |
| ... and the firmware noticed (case 5: set aside, a fresh file) | 30 | 2 |
| ... and the firmware went on writing in it | 134 (54 % of the cuts) | 8 (8 %) |
| Rows counted as written that are not in the file | after 57 cuts (23 %): 2118 rows, median 42 | after 2 cuts: 81 rows |
| A whole file lost (no row readable, on the unit or on a PC) | 2 | 1 |

What follows for the cases above:

- **Case 1 is real and frequent**, not a corner. The commit is not atomic:
  rows of the batch in flight are in a clean file in part (86 of 86 clean
  files under the burst), and a commit that had returned is not on the card
  for certain.
- **Case 5 catches one damaged file in five.** The firmware meets the
  damage only when its table scan at the reopen or a later write runs into
  it. `quick_check`, which it asks for at every reopen, is one of the
  PRAGMAs the port does not run (`quick_check gave no answer (rc 101);
  trusting the file` in every silent case).
- **A damaged file that is not noticed is written on.** Of the 142 such
  files, 96 are whole again after `REINDEX` (only the time index
  `frames_ts` was wrong) and 46 have damage in the table or its tree. A
  read by time fails with an error on 50 of them and gives another row
  count than the table holds on 88.
- **The rows are nearly always still readable on a PC**: `tools/db_recover.py`
  (firmware repo) read every row a walk of the table reads from each of the
  142 files and from 29 of the 32 the unit had set aside. In 3 cuts the unit
  took the file for one that is not the logger's and set it aside whole,
  and no row of it can be read.
- Every boot behind a cut was a power-on, the unit was back in 8.1 s, and
  it logged no E line of its own.

Not covered: one unit and one card; a hard cut only (no slowly sagging
supply); the SQLite format only. **The port was not changed with this
count**: it is the base for that decision and for the repeat run behind it.

**Decided on 2026-12-04: the port stays as it is for now.** The manual's
Logger page says what a power cut can do to a SQLite file and names
`tools/db_recover.py`. Looked into, nothing built: whether the firmware can
see the supply fall early enough to hold back the next write. The battery
voltage it reads sits ahead of the input diode and its capacitors, so a
threshold on it (the chip's ADC monitor interrupt) fires within about 1 to
5 ms of an unplug, and the capacitors behind the diode carry the unit for
about as long (estimated from the schematic, not measured). The count says a
file is open to damage for some hundreds of milliseconds of every batch (one
random cut in ten hit it with a commit every 5 s). So a voltage watch can
keep a write from starting on a supply that sags slowly (a starter motor, a
weak battery), which this count did not try; it cannot let a write that is
running finish when the plug is pulled. That takes a commit that is atomic
on the card (the journal) or more energy on the board.

## Surfaces

- `GET /api/logger`: `names{used, cap, refused}` (the name table: what it
  holds, what it can hold, the names it did not take since boot).
- `GET /api/logger`: `salvaged` (records carried over the last warm
  reset), `salvage_dropped` (carried records the boot dropped: their
  check did not hold), `corrupt` (set-aside files on the card).
- `GET /api/logger`: `dropped_last_boot`, `can.frames_dropped_last_boot`
  (what the full rings of the boot before dropped, case 15), and in the
  params file the row `logger.dropped` where those records are missing.
- Fault codes: `logger_file_corrupt` (detail = the file), `logger_storage_error`
  (detail = the stream, `params` or `can`: the card; `params: out of internal
  RAM`: the unit's memory, the card is not the problem, case 14),
  `logger_names_full` (detail = the first name the full table refused; a
  restart frees the table, 2026-11-29).
- Events: `logger.error {count}` fires for "corrupt" as it does for
  "write".
- Logger page: a banner while set-aside files exist; a chip when records
  were salvaged. File Manager: `.corrupt` files carry an explanation.
- `tools/db_recover.py <file.db.corrupt>`: the thorough PC-side recovery
  (`sqlite3 .recover`, falling back to a row walk).

## Verification

- Host: `host_test/`, text tail, .wdl resync, set-aside names, record
  and ring sanity, CRC, the record check and the ring's keep rule
  (test_recover.c), the export's query values (test_main.c); 49 tests
  pass (2026-11-22). The name table's rules (test_registry.c, 7 cases,
  2026-11-29); 58 tests pass.
- Bench, 2026-12-10, a sleep and a full ring (case 15, and the stop's write
  of cases 7 and 8): `.\test.ps1 logsleep`
  (`tools/testbench/system/log_sleep_gap_bench.py`) on the bench unit. Red
  on the firmware before (no count after a full queue, no marker, the row
  of `sleeping` among the rows the wake carried over), and red on a build
  with everything but the closed intake (55 rows stamped inside 38 s of
  sleep, 65 inside 43 s); `LOG SLEEP GAP PASS` with the change, 710 s: no
  row stamped inside either sleep, `sleeping` on the card before the unit
  went down, 332 rows counted and marked behind a queue that overflowed
  awake (`test-reports/2026-12-10_0840_logsleep.md`). The records: the
  firmware's `testing/logsleep.md`. Host: the marker's row
  (test_recover.c); 59 tests pass.
- Bench, 2026-12-03, a file that is not the logger's and the SQLite update
  ("A database file that is not the logger's"): `.\test.ps1 logdbfile`
  (`tools/testbench/system/log_dbfile_bench.py`) on the bench unit. Per case
  a file is put on the card under the name the logger would go on in, the
  logger is started and 200 frames are sent from the console.

  | Build | Verdict | What happened |
  |---|---|---|
  | before (image `58e5ef90...`, SQLite 3.25.2) | `LOG DBFILE FAIL` | the table of that section: a file's trigger ran with every frame (255 and 277 rows), a view stopped the stream; no file was set aside, no fault. The earlier firmware's own file passed |
  | SQLite 3.54.1 with the option list of 2018 | not reached | the unit restarted at the first statement on every existing file and parked after three crashes (`SQLITE_OMIT_TEMPDB`, `sqlite3/PROVENANCE.md`) |
  | this change (image `96616a1f...`, SQLite 3.54.1) | `LOG DBFILE PASS`, 35 checks, 118 s (`test-reports/2026-12-03_2230_logdbfile.md`) | the four stranger files (a trigger, a trigger calling a function of the port, a view, a file that asks for the write-ahead log) set aside byte for byte, each with its fault; 0 rows written by a file's SQL; the 200 frames of every case in a file of the logger's; the rows of the logger's tables copied (3 of 3); the file of 6.0.0-beta.17 carried on from 400 to 600 frames, no fault |

  On the same image: `.\test.ps1 lognames` and `.\test.ps1 logburst` pass,
  the logger bench over the USB link passes (`DATALOG PASS`, 25 checks),
  and 10000 frames go into a new `.db` file at 263 frames/s, as on
  6.0.0-beta.17 as released. No E line of data_logger besides the ones the
  cases ask for, no unexpected reset, stack headroom `dl_writer` 5280 B and
  `dl_can` 1008 B, the internal heap's floor 44 KB.
- Bench, 2026-12-03, a burst of CAN frames right after a restart ("A
  cache line written back while the other core uses it"): `.\test.ps1
  logburst` (`tools/testbench/system/log_burst_bench.py`) on the bench
  unit: per round a planned restart and three bursts of 20000 frames from
  the console; the round's files are decoded and must hold every frame
  once, in the order it was queued.

  | Build | Rounds | Verdict | What the files held |
  |---|---|---|---|
  | 6.0.0-beta.17 as released (image `6a7c9f0c...`) | 1: the rounds end at the first reset | `LOG BURST FAIL`, twice (over the bench AP, `test-reports/2026-12-03_1940_logburst.md`, and over the USB link) | not reached: the unit restarted during the bursts both times (`LoadProhibited` in `dl_writer`, 10 s after the start) |
  | this change (image `58e5ef90...`) | 8 | `LOG BURST PASS`, 39 checks, 253 s (`test-reports/2026-12-03_1934_logburst.md`) | 60000 of 60000 frames in every round, once each and in order, none damaged; 69 to 73 frames of the bench bus besides; nothing dropped. Round 1 went on in a file that was on the card (268 KB) and crossed its rotation |

  No E line of data_logger, no unexpected reset in 10 planned restarts,
  stack headroom `dl_writer` 6880 B and `dl_can` 1104 B, the internal
  heap's floor 40 KB.

- Bench, 2026-11-29, the name table (issue #1107): `.\test.ps1 lognames`
  (`tools/testbench/system/log_names_bench.py`) on the bench unit, the
  logger on as sqlite with `autopid_log` changed (the reporter's
  settings), the names from the console.

  | Build | 400 new names | Names in the file | `names` on /api/logger | Table filled to its cap + 50 | After a plain restart |
  |---|---|---|---|---|---|
  | 6.0.0-beta.15 | 225 held, 175 refused | 256 | not there (`dropped` 0, `errors` 0, no line) | not run: no cap to read | a new name is refused; taken only after a 30 s power cut (`internal/issue_1107/tools/registry_repro.py`) |
  | this change | 400 held, 0 refused | 432 (the 400, the restart leg's one, the unit's own 31) | used 31 -> 432, refused 0 | 1872 held, 50 refused, refused 51 with one more name, ONE W line and the fault `logger_names_full`, both naming `lognames.f1872`; 2304 names in the file | used 32, a new name taken, 5 records queued behind the paused gate written under their own name (`salvaged` 5) |

  No E line of data_logger, no unexpected reset in 3 planned restarts, the
  writer's stack headroom 5680 B, the internal heap's floor 42 KB.
- Bench, 2026-11-29, the records carried over a reset with envelope
  version 4 (the names are swept at every boot now, so every boot gives
  the names again while carried records still point at the kept ones):
  the loop of 2026-11-22 below, `internal/issue_wrong_log_row/
  repro_restart_rows.py`, on the image `d190232c...`.

  | Reset | Resets | Wrong rows | Records carried over | Dropped by their check | Places with a row missing |
  |---|---|---|---|---|---|
  | a crash (`restart_tracker --panic`) | 12 | 0 | 47 | 18 | 2 |
  | `POST /api/restart` | 12 | 0 | 154 | 0 | 0 |

  With the logger switched off again the records queued at that restart
  stay queued (12 after the loop, `names.used` 12: the names they point
  at are kept); they are written when the logger is next switched on, or
  gone with a power cut.
- Bench, 2026-11-22, the records carried over a reset (case 6 and "The
  data cache and a reset"): `internal/issue_wrong_log_row/repro_restart_rows.py`
  on the bench unit with ECU sim v2 standing still (30 parameters, a row
  each every 7.8 s, so every row's value is known by its name), the logger
  on as JSON lines with every sample. After each reset the log is read
  through the export route; a row whose value is not its name's, or whose
  stamp lies before the row in front of it, is a wrong row.

  | Build | Reset | Resets | Wrong rows | Records carried over | Dropped by their check |
  |---|---|---|---|---|---|
  | 6.0.0-beta.14 | `POST /api/restart` | 24 | 2 (another parameter's name) | - | no check |
  | 6.0.0-beta.14 | a crash (`restart_tracker --panic`) | 25 | 19, after 15 of the crashes (old rows written again, and names) | 205 | no check |
  | check + alignment + the shutdown hook's write-back | `POST /api/restart` | 40 | 0 | 648 | 0 |
  | the same | a crash | 21 | 1 (a batch written twice: the read position, fixed next) | 145 | 19 |
  | + the indices written back after each batch | a crash | 17 | 0 | 129 | 13 |
  | the same | `POST /api/restart` | 30 | 0 | 335 | 0 |
  | the same | the logger enabled by a settings write, then the submit's restart | 8 | 0 | 93 (every queued record) | 0 |

  After a crash a dropped record leaves the place of one row empty in the
  log (1 place in the last 17 crashes); after a planned restart nothing
  is dropped and nothing is missing.
- Bench, 2026-09-07, the unit's own malformed params DB (3.4 MB):
  - **Case 5**: resumed, the first INSERT returned "database disk image
    is malformed", the file was set aside as `dl_1784563547.db.corrupt`,
    `logger_file_corrupt` latched (header badge "1 fault", System
    Monitor), the salvage copied **101,547 rows in 75 s** into
    `dl_1784563547.db` (PC: `PRAGMA integrity_check` = ok, 11 params; no
    `ts` index, see case 5), and again 101,547 rows in 73 s on a re-run,
    logging continued in `dl_1784563548.db`. `/api/logger` `corrupt:2`,
    `errors:1` (that one INSERT), the Logger banner and the File Manager
    hint show. No panic, no boot impact.
  - **Case 7**: a settings submit and a `POST /api/restart` both logged
    "restart: flushing and closing the log files" → "stopped: log files
    flushed and closed" before the reset; the next boot resumed the
    file with no error.
  - **Case 6**: `restart_tracker --panic` over the console bridge →
    boot with `reset=panic`, "salvaged 47 record(s) queued before the
    last reset", `/api/logger` `salvaged:47`; after the clean API
    restart the records produced between the stop and the reset came
    back the same way (51).
  - **Case 8**: `sleep test 8` → "entering sleep (13.38 V)" →
    "data_logger: stopped: log files flushed and closed" → naps → wake
    by reboot; the next boot resumed the file with no error.
  - **Case 13**: every EN-pin reset that day gave `restart_tracker`
    "prev state invalid": the envelope starts clean the same way.
- Not bench-tested: the text/.wdl torn-tail repair (host-tested), card
  removal (unchanged code), card full.
