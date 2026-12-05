# filesystem

## Summary

The firmware's general-purpose file API (core layer, ARCHITECTURE.md §5). Owns the
internal-flash data filesystem (LittleFS on the `storage` partition, mounted at
`/data`) and presents one path-based interface that routes logical paths to the
right backend. `/sd/...` is reserved for the SD card backend and reports
`ESP_ERR_INVALID_STATE` until `external_storage` exists and is wired up (v1 ships
the internal backend only). The `settings` partition is deliberately **not** served
here: `settings_manager` owns it for fault isolation.

Pinned design decisions (closes REVIEW.md §6.1):

- **Path namespace:** callers address a backend by logical prefix (`/data`, `/sd`).
  No transparent fallback between backends.
- **SD absent:** operations on `/sd/*` fail with `ESP_ERR_INVALID_STATE`; callers
  decide their own fallback policy.
- **Writes are always atomic:** `filesystem_write()` = temp file + `fsync` +
  `rename`, and auto-creates parent directories.
  On the card's FAT a `rename` over an existing file fails (errno 17), so
  the replace there is unlink + rename (`fs_rename_replace`, 2026-10-11,
  found under config_backup's copies): a power cut between the two calls
  leaves the temp file beside no target, which readers treat as absent. A power cut leaves the old file
  or the new one, never a torn one.
- **`list` is part of the API**: the settings UI needs it to enumerate candidates
  for the schema `format:"file"` keyword.

## API

| Function | One-liner |
|---|---|
| `filesystem_init()` | Mount the internal data FS (formats on first use). |
| `filesystem_start()` / `filesystem_stop()` | Uniform lifecycle; `stop` unmounts (re-`init` allowed, test flows). |
| `filesystem_wipe()` | FACTORY RESET (2026-10-26): unmount and erase the `storage` partition raw (nothing of `/data` stays on the flash); the SD card untouched; every call answers `ESP_ERR_INVALID_STATE` afterwards, the caller restarts and the next boot formats the blank partition. Works before init (safe mode). |
| `filesystem_write(path, data, len)` | Atomic replace; creates parent dirs. |
| `filesystem_read(path, buf, buf_len, *out_len)` | Whole-file read; `ESP_ERR_INVALID_SIZE` + required size if `buf` too small. |
| `filesystem_size(path, *out)` | File size in bytes. |
| `filesystem_exists(path)` | `bool`; false on any error. |
| `filesystem_delete(path)` | Unlink file / remove empty dir. |
| `filesystem_delete_tree(path, *out_files)` | Remove a directory with everything in it (2026-12-04, the full factory reset's part for the SD card). `ESP_OK` removed, `ESP_ERR_NOT_FOUND` no such directory, `ESP_ERR_INVALID_ARG` a backend's root or a file, `ESP_FAIL` something stayed (`out_files` still says what went). Only for a tree nobody has open. |
| `filesystem_mkdirs(path)` | Ensure a directory chain exists. |
| `filesystem_list(dir, cb, ctx)` | Enumerate entries (name, is_dir, size); cb can stop early. |
| `filesystem_open(path, mode)` | Validated `FILE*` for streaming (chunked HTTP serving). Streaming writes are **not** atomic. |
| `filesystem_info(prefix, *total, *used)` | Backend capacity in bytes, `uint64_t` (a card is bigger than 4 GiB: a 32 GB card read as 976 MB and the 16 GB bench card as 2.83 GB through a `size_t` until 2026-10-11, issue #982). |

Errors: `ESP_ERR_INVALID_ARG` (bad path, wrong prefix, `..`, `//`, trailing `/`,
≥128 chars), `ESP_ERR_INVALID_STATE` (not inited / backend unavailable),
`ESP_ERR_NOT_FOUND`, `ESP_ERR_INVALID_SIZE`, `ESP_ERR_NO_MEM`, `ESP_FAIL`.

## Dependencies

- `joltwallet/littlefs` (managed, private): the internal FS.
- `vfs` (private): POSIX layer.
- Init order: `filesystem_init()` runs in `main` after `external_storage_init()`
  (once that exists) and before anything that reads/writes files
  (`download`, `http_server_manager`). See ARCHITECTURE.md §11.

## Settings (`"filesystem"`, version 1)

Minimal descriptor, one knob: `cli` (bool, default true), register the
`fs` console command with cmdline_manager on the settings boot apply
(reboot-to-apply). Registered via `filesystem_register_settings()`,
wired by main right after settings_manager_init because this component
inits before it (the log_manager_register_settings pattern,
2026-07-05).

## HTTP API (requirement: full endpoint reference: `HTTP_API.md` in this directory; conventions: `components/HTTP_API.md`)

Read-only in v1, via the `api_http` glue: `GET /api/fs/list?path=…` (drives
the settings-UI `format:"file"` picker) and `GET /api/fs/info?path=…`
(capacity). Path validation is this component's own (`fs_path_resolve`).
Write/delete/upload routes are deliberately deferred until an auth story
exists.

## Concurrency & memory

- One recursive mutex serializes all operations. `filesystem_open()` handles are
  caller-owned stdio streams outside that serialization.
- All file data bounces through a 2 KiB **internal-RAM** scratch buffer
  (`// internal: cache-off during FS write`), so caller buffers may live in PSRAM.
- **The stack rule is the component's job since 2026-10-13.** Every `/data`
  operation (reads included: a LittleFS read goes through `esp_partition_read`,
  which disables the flash cache too) needs a task stack in internal RAM. An
  operation called from a task whose stack is in PSRAM is run on an
  internal-stack worker instead: synchronous, one job at a time, the caller
  waits (`fs_run_internal` in `filesystem_stream.c`; the public function
  notices the PSRAM stack and re-enters itself on the worker). Since
  2026-10-31 that worker is the shared `flash_jobs` one (created at the
  first marshalled job, gone 5 s after the last; `fs_writer` carried the
  jobs on its own 5 KB internal stack from 2026-10-13 until then, and lives
  on a PSRAM stack now, draining the async pipe with each chunk's write
  marshalled like any other `/data` write). A `filesystem_list()` callback
  then runs on the worker's 6 KB stack: keep callbacks small. `/sd`
  operations never touch the flash cache and run on the caller's stack. A
  stream from `filesystem_open()` is the caller's: its open runs on the
  worker for a `/data` path, and `filesystem_fread()` /
  `filesystem_fstat()` / `filesystem_fclose()` carry the rule for the
  reads, the stat and the close of a `/data` stream. An `/sd` stream's
  calls run in line whatever the caller's stack is: the helpers know a card
  stream by its descriptor, noted at the open (`fs_fdset_t`, pure,
  host-tested). Until 2026-11-14 they marshalled an `/sd` stream's calls
  too, which made every card download from the HTTP server task depend on
  the flash worker, a task with a 4 KB internal stack created on demand:
  on a unit short of internal RAM the worker is refused, the download read
  nothing (an empty 200) and the stream was never closed, so the file
  stayed locked (FATFS FS_LOCK). When that file was the logger's active
  one, the logger could not open it again until the restart
  (`logger_storage_error`). A `/data` stream whose worker is refused at
  the close is tried again for a second and then given up with an E line.
  The streaming writes (`filesystem_write_open/chunk/commit/abort`) carry
  it for `/data` streams. This is what let `config_backup`'s copies worker
  move its 8 KB stack to PSRAM (2026-10-13) and the HTTP server task its
  stack (2026-10-31).
- Files: `filesystem.c` (lifecycle, the factory wipe, write, delete, mkdirs,
  the shared internals), `filesystem_read.c` (read, size, exists, list, open,
  the stream helpers, info), `filesystem_stream.c` (the atomic streams, the
  async pipe, the writer task and the job service's entry), `filesystem_path.c`
  (PURE), `filesystem_mount.c`, `filesystem_settings.c`, `filesystem_cli.c`.

## Memory footprint (estimated: replace with measured before release)

| Where | What | Size |
|---|---|---|
| Internal `.bss` | scratch buffer + mutex + the pipe's semaphores | ~2.3 KiB |
| PSRAM `.bss` | state struct, the writer's 5 KB stack (2026-10-31) | ~5 KiB |
| Heap (internal) | LittleFS mount (esp_littlefs caches) | ~4 to 8 KiB while mounted |
| Task stacks | `fs_writer` 5 KB in PSRAM (the async pipe's drain; its chunk writes run on the `flash_jobs` worker); the marshalled `/data` jobs of PSRAM-stack callers run on that worker's 6 KB internal stack, which exists only while jobs come; everything else runs in the caller's context | 0 internal at idle |

## First boot, and a partition that is not ours

A never-formatted `storage` partition reads as erased flash (0xFF). Letting
`esp_vfs_littlefs_register()` discover that makes `lfs_mount()` log
"Corrupted dir pair" at **E** level before `format_if_mount_failed`
formats it: two E lines that latched a `boot_errors` fault on every
brand-new unit (fresh-unit bench 2026-08-31). Since 2026-09-05 the mount
probes the superblock pair (blocks 0 and 1) first and formats a blank
partition explicitly (one **I** line, no mount attempt). Since 2026-10-06
the probe is `fs_lfs_probe()` (`filesystem_path.c`, pure, host-tested) and
`fs_mount_prepare()` (`filesystem_mount.c`) also formats, with one **W**
line, a pair that holds a LittleFS superblock of another block count or no
superblock at all: a unit that ran the factory firmware (legacy v4.5x)
keeps that firmware's 6 MB LittleFS under our layout, `settings` starts on
its superblock and this partition starts in its middle (data blocks, or
erased ones). LittleFS mounts a superblock whatever block count it claims
(the ESP port takes the count from the superblock), which is how the
factory filesystem "mounted" on the 256 KB settings partition until that
day (83 E lines, a `boot_errors` fault, no setting persisted: Ali's fresh
unit). A LittleFS of our own size that fails to mount still takes the loud
path on purpose: that is real corruption. settings_manager does the same
for its `settings` partition with its own copy of the probe (it sits
below this component). Verified: erase-flash + first boot = 0 E lines,
`WICAN FAULTS active=0`; a factory-style filesystem under a first boot
(`tools/testbench/system/factory_flash_bench.py`, `FACTORY FLASH PASS`
2026-10-06) = 0 E lines, the two W lines, no fault, the defaults persisted.

## The factory reset (2026-10-26)

`filesystem_wipe()` is the data partition's part of the device's factory
reset (main's `main_factory_reset()`: the settings partition, this, NVS;
the SD card is never touched). It unmounts (`filesystem_stop()`, so nothing
writes `/data` afterwards) and erases the whole partition raw on an
internal stack (the writer task's job service, or inline when the caller's
stack is internal: safe mode, where the service never started). A LittleFS
format alone would rewrite the superblock pair and leave every data block
in place; the raw erase leaves nothing. The caller restarts; the next boot
takes the first-boot path above (one I line) and the components make their
directories again. Proof: `config_backup_bench.py --factory` leg `b9`.

**The erase runs in pieces (2026-12-04).** One erase call over the whole
partition (5888 KB on the WiCAN PRO) took 8.8 s, and in that time the idle
task of the erasing core never ran: the task watchdog reported it 5 s in,
with two E lines and a backtrace in the middle of every factory reset
(found by the firmware's stage `factory`, whose last check reads the whole
console; the reset itself went through). The flash driver's own yield, one
tick every 20 ms, goes to the tasks that queued up during the 20 ms. The
erase is now done 256 KB at a time (about 0.4 s) with a 30 ms pause after
each piece, about 0.7 s more in all. Proof: the same stage, no E line over
a run with a factory reset.

## Removing a folder with everything in it (2026-12-04)

`filesystem_delete_tree(path, out_files)` is for one caller's need: the
full factory reset removes what the device wrote to the SD card
(`/sd/logs`, `/sd/devlog`, `/sd/backups`) at the start behind the reset,
before the logger, the device log and the backup copies are started. It
is not on any HTTP route.

- it refuses a backend's root (`/sd`, `/data`): the caller names the
  folders, the owner's other files on the card are never in reach
- the walk (`fs_tree_remove()`, `filesystem_tree.c`) is plain POSIX
  (`opendir`, `readdir`, `unlink`, `rmdir`) with ONE path buffer from the
  heap (400 bytes) that grows and shrinks with the walk: nothing on the
  stack per level
- it follows the root and 7 levels of directories below it
  (`FS_TREE_DEPTH_MAX` 8). What lies deeper stays, and the answer is
  `ESP_FAIL`: a card with a tree somebody made by hand cannot run the
  stack out. The device writes two levels at most
- a directory is read again while a pass removed something (removing
  entries while reading a FAT directory can skip one)
- files are deleted, not overwritten: the data blocks stay on the card
  until something reuses them. The page and the manual say so
- **nobody may have a file of the tree open.** A FAT file deleted under an
  open handle is written to afterwards. That is why the reset does not
  call this while the device runs
- for `/data/...` the walk is marshalled to the internal stack like every
  other write (the flash rule); for `/sd/...` it runs on the caller's

Proof: three host tests (a tree with files and folders goes whole and the
count is right; nothing, a file and a bad path are told apart; the eighth
level stays with the answer `ESP_FAIL`), and the firmware's stage
`fullreset` on a real card (the marker files gone, the owner's files there).

## Tests

- **Host (Unity, `host_test/`):** pure path logic (prefix routing, traversal/`//`
  rejection, length caps, temp-name and parent derivation) plus the
  blank-flash predicate (`fs_region_is_blank`: erased, formatted magic,
  single stray byte, empty/NULL) and the superblock probe (`fs_lfs_probe`:
  blank, ours, the factory firmware's 1536 blocks, one erased block of the
  pair, the entry deeper in a block; a FAT boot sector, data blocks, the
  name without a struct, another block size, a version-1 filesystem, a
  struct cut off by the probe's length, bad arguments), the folders the
  HTTP file surface never reaches, and the descriptor set of the card
  streams (`fs_fdset_t`: only what it was told, a closed descriptor and its
  next owner, out of range = never a card stream), and the tree removal
  (`fs_tree_remove`, on the host's own filesystem: a tree goes whole,
  nothing / a file / a bad path, the depth limit from both sides), and
  the folders whose files are recorded data (`filesystem_api_recorded()`,
  2026-12-05). 21 tests.
  `idf.py --preview
  set-target linux && idf.py build` (Linux host required), run the ELF.
- **On-target (`test_apps/`):** mounts the real `storage` partition and exercises
  write/read roundtrip, atomicity (no temp leftover), nested auto-create,
  list/size/delete, bad-path rejection, `/sd` unavailability, and persistence
  across a stop/re-init remount. Builds against the **main firmware's partition
  table** (`wican_pro_partitions_table.csv`) per Coding Standard rev 2.1 §7.

## CLI

`filesystem_register_cli()` (main, CLI builds) registers the `fs` command with cmdline_manager (`filesystem_cli.c`): per-backend usage for /data and /sd.
