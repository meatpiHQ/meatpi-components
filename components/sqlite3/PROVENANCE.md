# sqlite3: vendored component

SQLite **3.54.1** (the amalgamation, not one byte changed) with a file layer
for the ESP32 (`esp32.c`). The only user is `data_logger`.

| File | What it is |
|---|---|
| `sqlite3.c`, `include/sqlite3.h` | The amalgamation as sqlite.org ships it |
| `config_ext.h` | The build options, each with its reason. `sqlite3.c` includes it first through `SQLITE_CUSTOM_INCLUDE` (`CMakeLists.txt`) |
| `esp32.c`, `private_include/` | The file layer (VFS): siara-cc's `esp32_arduino_sqlite3_lib` as ported to ESP-IDF by nopnop2002, with the changes listed below |
| `sbom.yml` | The entry in a release's software list. Its version is what the vulnerability check looks up |

## Where the amalgamation comes from

`https://www.sqlite.org/2026/sqlite-amalgamation-3540100.zip`, fetched
2026-12-03 (SQLite 3.54.1, source id `2026-10-16 14:45:20 555e07ef...`).

| File | Bytes | SHA3-256 |
|---|---|---|
| the zip | 2,990,966 | `92281c86e2957f9b9305890f9ac04204caa7b677cc868dc326d942689df28e30` |
| `sqlite3.c` | 9,582,521 | `e2b869d3003b33c942b7dd7063604fbc53553e1b66609570df39b9b7b558ee81` |
| `sqlite3.h` | 695,729 | `15ef3f5dbc4a7a980f828fa0d1e473cee5a124e7bb77e9bc70fc0bfa3f9a2af8` |

The zip's hash is the one on sqlite.org's download page. To check the files
in the repo, hash what git stores, not the working copy (a Windows checkout
turns the line ends into CRLF):

```
git show HEAD:components/sqlite3/sqlite3.c | python -c "import sys,hashlib; print(hashlib.sha3_256(sys.stdin.buffer.read()).hexdigest())"
```

## History

- **2026-07-07**: taken over from the legacy firmware's copy of
  nopnop2002's port. SQLite 3.25.2 of 2018-09-25, with two edits inside
  `sqlite3.c` (an include of the option file, and SQLite's memory calls
  pointed at the external RAM) and an option file that switched off about
  forty parts of SQLite.
- **2026-12-03**: updated to 3.54.1 (the EU radio rules' cybersecurity list,
  item G2: eight years of fixes, among them fixes for database files made to
  harm the reader). Done with it:
  - `sqlite3.c` is unmodified now. The option file reaches it through
    SQLite's own hook, and the external RAM through SQLite's own interface
    (`sqlite3_config(SQLITE_CONFIG_MALLOC)` in `data_logger_db.c`).
  - The two SQL functions of the upstream port (`shox96_0_2c`,
    `shox96_0_2d`: `shox96_0_2.c`, its header, their registration on every
    connection in `esp32.c`) are removed. The second one wrote into a buffer
    whose size came from a number inside the data, and a database file's own
    schema could call them (shown on the bench with the first one, on the
    firmware before this change: `.\test.ps1 logdbfile`, case C2). Nothing
    here used them.
  - `sqllib.c` and `include/sqllib.h` (a demo helper that printed query
    results) are removed. Nothing used them.
  - The option file is rewritten (next section).

## The build options

The rule is in `config_ext.h`: SQLite's defaults, except where a line says
why not.

The list of 2018 held about forty `SQLITE_OMIT_` options. sqlite.org does not
support those on the amalgamation (they are meant for a build from the full
sources and "may not work" otherwise), and one did not: with
`SQLITE_OMIT_TEMPDB`, SQLite 3.54.1 finds a table named `sqlite_master` in
the temporary database first and opens a cursor on a database that does not
exist. The first build of 3.54.1 with the old list crashed the unit at the
first statement on every existing log file, at every boot, until the unit
parked (bench, 2026-12-03, found by the stage `logdbfile`; the unit had to be
flashed over the serial port). So the list went, except for:

- what sqlite.org itself recommends (`sqlite.org/compile.html`, section 2),
- three whole parts nothing here uses (run-time extensions, the write-ahead
  log, JSON),
- `SQLITE_OMIT_QUICKBALANCE`, kept because it was measured: 273 frames/s with
  it, 148 without it (10000 frames into a new file on the bench card). Why it
  costs that much here is not explained; the page cache (below) is the
  suspect.

What the options cost and give, on the bench unit (10000 CAN frames into a
new `.db` file, three rounds; the image is the whole firmware):

| Build | Frames/s | Image |
|---|---|---|
| SQLite 3.25.2, the old list (the rate: 6.0.0-beta.17 as released; the size: the same tree as the row below, built with 3.25.2) | 263 | 4,258,896 B |
| SQLite 3.54.1, the options of this file | 263 | 4,401,744 B |

The update costs 143 KB of flash (767 KB of the 5,169,152-byte slot stay
free). The files look the same (pages of 4096 bytes, 540,672 bytes for the
10000 frames), a file written by the earlier firmware is carried on, and
going on in a 0.5 MB file takes 0.3 s as before.

## What the port does not do (found 2026-12-03, not changed)

These were found while the update was tested. They are how every release so
far has behaved, with 3.25.2 and with 3.54.1. Each one is a decision of its
own, so none was changed with the update.

1. **No PRAGMA runs.** `esp32_FileControl` answers `SQLITE_OK` to every
   request. SQLite hands each PRAGMA to the file layer first
   (`SQLITE_FCNTL_PRAGMA`) and takes `SQLITE_OK` to mean "handled", so the
   statement ends without doing anything and without a row. The answer a
   file layer is meant to give is `SQLITE_NOTFOUND`. What data_logger asks
   for and does not get: `journal_mode=PERSIST`, `synchronous=FULL` (the
   default is FULL anyway), `temp_store=MEMORY` (compiled in anyway),
   `cell_size_check=ON`, `quick_check` at resume (the log line "quick_check
   gave no answer (rc 101); trusting the file"), and the salvage copy's
   `journal_mode=MEMORY`, `synchronous=OFF` and `cache_size`.
   Measured with a test build whose port answers `SQLITE_NOTFOUND`: the
   check of a resumed file runs and says "ok" in 0.8 s for a 0.5 MB file
   (going on in that file takes 1.2 s instead of 0.3 s; at that rate a file
   at the 8 MB limit would take about 12 s, not measured), the stream writes
   260 frames/s against 263 to 273, and `.\test.ps1 logdbfile` passes.
2. **The rollback journal is in RAM.** `esp32_Open` gives a journal file
   (`SQLITE_OPEN_MAIN_JOURNAL`) to `esp32MemMethods`, a list of 64-byte
   blocks on the heap, never to the card. A power cut in the middle of a
   commit therefore leaves no journal to roll back with: the commit is not
   atomic. What protects a file today is the flush and `fsync` after each
   batch (`esp32_Sync`, always on: `SQLITE_NO_SYNC` is read by no code that
   is compiled here), the table scans at resume, and the set-aside and
   salvage of a file SQLite calls corrupt (`data_logger/ROBUSTNESS.md`,
   cases 1 and 5). **Counted with 350 power cuts on 2026-12-04**
   (`data_logger/ROBUSTNESS.md` "A power cut while the SQLite file is
   written", the firmware repo's `testing/log_powercut_bench.md`): a cut
   during writing left a damaged file in 164 of 250 cuts under a full-rate
   burst (66 %) and in 10 of 100 with light traffic (10 %); the firmware
   noticed 32 of those 174 files and went on writing in the other 142;
   rows it had counted as written were gone after 59 cuts; 3 files were
   lost whole. The port was not changed with the count.
3. **The page cache holds no pages.** `SQLITE_DEFAULT_CACHE_SIZE -1` means
   1 KB, less than one 4096-byte page. Every page that is fetched pushes a
   changed page out to the card. This is the likely reason for the 263
   frames/s and for the quick balance result above. The RAM is external and
   plentiful; a real cache was not tried.
4. **No temporary files** (`esp32_Open` refuses a file without a name;
   `SQLITE_TEMP_STORE 3` keeps temporary data in memory) and **no file
   locks** (they do nothing; `SQLITE_DEFAULT_LOCKING_MODE 1` and one
   connection per file make that safe).

## Updating SQLite again

1. Fetch the amalgamation zip of the new version from sqlite.org and check
   its SHA3-256 against the download page.
2. Replace `sqlite3.c` and `include/sqlite3.h`. Change nothing inside them.
3. Update the table of hashes above and the version in `sbom.yml`.
4. Read the release notes for new defaults; `config_ext.h` should not need a
   change.
5. Build, and run on the bench unit: `.\test.ps1 logdbfile` (a file that is
   not the logger's, and a file of an earlier firmware), `.\test.ps1
   lognames`, `.\test.ps1 logburst`, the logger bench
   (`data_logger_bench.py`), and compare the rate with the table above. A
   wrong build can crash the unit at every boot: have the serial port ready.
