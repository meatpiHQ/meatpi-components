# log_manager (Debug Log Manager, Coding Standard §9)

## Summary

Core component owning the log pipeline. It installs itself with
`esp_log_set_vprintf()`, so every component and IDF internals keep using plain
`ESP_LOGx`: no wrapper macros, no call-site migration. Lines flow through a
fixed-depth PSRAM queue into a dedicated log task, which fans them out to
**sinks**. The producer path is wait-free: a full queue drops the *oldest*
line and counts it (`dropped N messages` is emitted when pressure clears);
a slow sink can never stall a CAN task. No logging from ISRs (ISR calls are
detected and dropped).

**Routing is fully pluggable.** A sink is `{name, write(line,len)}`; its
`write` runs in the log task only. Built in:

| Sink | What it does |
|---|---|
| `console` | UART stdout, live from `init()` (§9.3) |
| `ring` | PSRAM `.noinit` ring (default 16 KiB) that **survives warm resets**, same magic/version/CRC + `esp_cache_msync` pattern as `restart_tracker`. After a crash/reboot, `log_manager_ring_read()` returns the last lines *including pre-reset output*, with **zero flash wear**. A `---- boot ----` separator is written every boot. |

TCP / UDP / WebSocket / file sinks are **external registrants**: the manager
deliberately has no network or filesystem dependency (Architecture §3). The
recipe:

```c
static esp_err_t udp_write(const char *line, size_t len) { /* sendto(...) */ }
static const log_sink_t UDP_SINK = { "udp", udp_write };
log_manager_add_sink(&UDP_SINK);   // from the owning feature component
```

**They exist now (2026-07-26): the `log_sinks` component** registers all
four (`tcp` tail server, `udp` collector push, `ws` = the ws_log channel,
`file` = rotated SD files), every gate default-false, see
`components/log_sinks/README.md`. The sink registry is sized 12
(`LM_MAX_SINKS`) and exposes `log_manager_sinks_capacity()` for the
`WICAN CAPS` boot line (§12).

**Flash-wear rule for a file sink:** never write per-line. Accumulate
into a RAM buffer and flush on a coarse period (≥ 60 s) or on buffer-full,
through an internal-stack writer task (§2 corollary: the log task itself
runs on a PSRAM stack and performs no flash writes). For crash forensics the
PSRAM ring already covers the common case without touching flash at all.
(log_sinks' file sink implements exactly this recipe, SD-only.)

## API

| Function | One-liner |
|---|---|
| `log_manager_init()` | Hook + console + ring adopt. **First init in main** (§9.6); synchronous routing until start. |
| `log_manager_start()` / `_stop()` | Spawn/stop the log task (queued routing). |
| `log_manager_flush(timeout_ms)` | (2026-12-10) wait, for a bounded time, until every line logged before the call is written to the sinks. `restart_tracker_restart()` calls it before `esp_restart()` (The log before a restart). |
| `log_manager_register_settings()` | Register the `"log_manager"` settings descriptor: call after `settings_manager_init()`. |
| `log_manager_register(desc)` | Per-component `{TAG, default_level}` (§9.2). A descriptor below INFO quiets a wrapped stack's tag (Levels and quiet tags). |
| `log_manager_set_level(name, level)` | Runtime, **ephemeral** level knob (§9.4). `"*"` sets every tag, then puts the quiet tags back. |
| `log_manager_levels_capacity(*used, *cap)` | Level-table occupancy (§12; `WICAN CAPS log_levels=…`). |
| `log_manager_add_sink(sink)` / `log_manager_sink_set_enabled(name, on)` | Pluggable routing. |
| `log_manager_sink_get(index, *name, *enabled)` | Enumerate sinks (for `/api/logs/status`); `ESP_ERR_NOT_FOUND` past the end. |
| `log_manager_sinks_capacity(*used, *cap)` | Sink-registry occupancy (§12; `WICAN CAPS log_sinks=…`). |
| `log_manager_dropped_count()` | Backpressure drops since boot. |
| `log_manager_ring_read(buf, len, *n)` / `log_manager_ring_clear()` | Crash-ring access (chronological, spans reboots). |
| `log_manager_mute(tag, text, task)` | Name an E or W line of a wrapped stack that reports what the OTHER side of a connection did (Lines that are the other side's doing). `ESP_ERR_NO_MEM` and an E line when the table of 12 is full. |
| `log_manager_muted_count()` | The lines left out for it since boot. |

## Lines that are the other side's doing (2026-12-05)

The E count of the status (`health.log_errors`) is the net for this unit's
own faults: every bench asks for it to stay where it was. A stack this
firmware wraps writes an E line for some things a peer does: a browser that
does not know the unit's certificate yet breaks the TLS handshake off, a tab
closed in the middle of a page resets its connection. A level cannot quiet
those: the same tag reports this unit's own failures at the same level.

So the component that owns such connections names the line:
`log_manager_mute(tag, text, task)` with the stack's tag (matched whole:
`httpd` is not `httpd_txrx`), a part of the line's text (looked for behind
the tag only), and the task that serves those peers (a `TaskHandle_t`; NULL
means whichever task writes it). From then on an E or W line that matches,
written by that task, is neither written to any sink nor counted as an
error or a warning. It is counted on its own (`log_manager_muted_count()`,
`health.log_muted` of `GET /api/status`), and the component that named it
counts the event itself and says what there is to say in its own words.

- Lines at I and below are never looked at, and neither is any line while
  the table is empty.
- Both strings must stay valid forever (literals). The same entry twice is
  one entry. The table holds 12 (`LM_MAX_MUTES`; 8 until 2026-12-06); one
  more is refused with an E line.
- The task matters: `esp-tls` writes the same "read error" for one of the
  unit's own outgoing connections (MQTT, a destination), on another task,
  and that line stays.
- In use: `http_server_manager` names nine lines for the task of its HTTPS
  server (its README, "HTTPS"): six that a client causes, and three that
  the network causes when it takes a connection away under a session, the
  unit's own planned restart included.

The matcher (`log_manager_mute.c`: is this formatted line the one named?)
is pure and host-tested: with and without the colour prefix, the tag whole,
the text behind the tag only, and what is no log line at all.

## The log before a restart (2026-12-10)

The hook only queues a line; the log task (priority 3) writes the queue to
the sinks. A restart that comes at once takes the queue with it: the ring
the next boot reads, and the console, end before the lines that say why.
Found on the bench: after a wake from a sleep neither the sleep manager's
`waking by reboot (...)` nor the tracker's `restarting:
timer_wake/sleep_mode` was in the ring (a wake's `esp_restart()` is through
in no time: WiFi is down already). A restart from the web UI kept its line
only because WiFi's shutdown handler takes tens of milliseconds.

`log_manager_flush(timeout_ms)` waits until every line logged before the
call is written, and returns as soon as that is so:

- The lines are numbered as they are queued. The flush takes the newest
  number and asks every tick whether the oldest line not written yet is
  behind it (`lm_flushed()`, pure, in `log_manager_private.h`). That oldest
  line is the one the log task holds while it writes it, or else the
  queue's tail. Lines logged after the call are not waited for, so a task
  that logs without end cannot hold a restart.
- A line the queue dropped for want of room counts as gone.
- `ESP_OK` at once while routing is synchronous (before `start()`, after a
  `stop()` whose task has ended); `ESP_ERR_TIMEOUT` when the log task did
  not get that far in the time, or ended under the wait;
  `ESP_ERR_INVALID_STATE` from an ISR, from a sink's `write` (the log task
  would wait for itself) and while the scheduler is not running.
- The console and the ring have the lines when the flush returns. A sink
  that buffers on its own (`log_sinks`: the file, the sockets) has been
  handed them; what it has not sent or written yet is that sink's matter.
- Who calls it: `restart_tracker_restart()`, behind its `restarting:
  <reason>/<source>` line, with `RESTART_TRACKER_LOG_FLUSH_MS` (250 ms).
  Every planned restart goes through that function, so no other component
  calls the flush. It is not an `esp_register_shutdown_handler()`: IDF has
  five slots and this firmware has five registrants (esp_timer, WiFi,
  can_manager, data_logger, usb_host_manager).
- What it does not cover: a line that one of `esp_restart()`'s shutdown
  handlers logs after the flush (WiFi going down) is written if the log
  task gets to it and lost otherwise, and a crash waits for nothing (the
  ring holds what was written until then).

## Levels and quiet tags

Every component registers `{TAG, default_level}` (`log_manager_levels.c`
since 2026-12-10, moved out of `log_manager.c` as it was, for the 700-line
limit). The table holds 96
(`LM_MAX_LEVELS`; 32 until 2026-11-14, when it was full with 56 registrants
in the tree and said nothing: a registrant past the end lost its level
without a line). An overflow now logs E, and the occupancy is on the
`WICAN CAPS log_levels=` boot line.

IDF drops every per-tag level when a level is set for `*`, and the `level`
setting does exactly that at boot, after every `_init()` has registered.
A descriptor at INFO loses nothing by it. A descriptor **below INFO** is a
deliberate quieting of a tag that logs per operation:

| Tag | Level | Registered by | Why |
|---|---|---|---|
| `esp_isotp` | WARN | can_isotp_esp | the vendored stack logs every send at INFO |
| `esp-tls-mbedtls` | ERROR | http_client_manager | esp-tls warns on every connection that skips the name check (https to an address by IP) |

The manager puts those back after each wildcard set
(`log_manager_set_level("*", …)`: the settings at boot and
`PUT /api/logs/level` both go through it), unless the wildcard itself is
quieter. Raising such a tag by name
(`PUT /api/logs/level {"tag":"esp-tls-mbedtls","level":"warn"}`) works as
for any tag and lasts until the next wildcard set or the restart. Until
2026-11-14 the quieting held only until `settings_manager_start()`.

## Dependencies

- `log` (public: header exposes `esp_log_level_t`); `settings_manager` +
  `esp_mm` private.
- Requires `CONFIG_SPIRAM_ALLOW_NOINIT_SEG_EXTERNAL_MEMORY=y` and
  `CONFIG_SPIRAM_ALLOW_STACK_EXTERNAL_MEMORY=y` (main sdkconfig has both).
- Boot order: `log_manager_init()` first; `log_manager_register_settings()`
  in the registration phase; `log_manager_start()` after
  `settings_manager_start()`.

## Settings (`"log_manager"`, version 1)

| Key | Type | Default | Notes |
|---|---|---|---|
| `level` | enum `none/error/warn/info/debug/verbose` | `info` | global boot level (`esp_log_level_set("*", …)`); capped by `CONFIG_LOG_MAXIMUM_LEVEL` |
| `console_enabled` | bool | `true` | boot state of the console sink |
| `ring_enabled` | bool | `true` | boot state of the PSRAM ring sink |

Runtime changes via `set_level`/`sink_set_enabled` reset to these on reboot.

## HTTP API (requirement: full endpoint reference: `HTTP_API.md` in this directory; conventions: `components/HTTP_API.md`)

Via the `api_http` glue (never a direct dependency on the HTTP server):
`GET/DELETE /api/logs/ring` (crash-ring dump as text/plain, chunked / clear),
`GET /api/logs/status` (drop counter + sink states), `PUT /api/logs/level`
and `PUT /api/logs/sink` (the ephemeral runtime knobs, §9.4). Persisted
defaults stay on `/api/settings/log_manager`.

## Kconfig

`LOG_MANAGER_LINE_MAX` (256), `LOG_MANAGER_QUEUE_DEPTH` (64),
`LOG_MANAGER_RING_SIZE` (16384).

## Memory footprint (measured 2026-07-26, `idf.py size-components`)

| Where | What | Size |
|---|---|---|
| Flash | code + rodata | 2.6 KiB |
| PSRAM `.bss` | queue (64×258 B) + registries + log-task stack (4 KiB: `StackType_t` is bytes on xtensa, not words) | **24,160 B** (21,856 B measured, plus 2,304 B computed for the 64 level slots added 2026-11-14, 36 B each) |
| PSRAM `.noinit` | crash ring + header + tuning guard | **16,472 B** |
| Internal | spinlock, TCB, flags | **670 B** |
| PSRAM `.bss` | the table of `log_manager_mute()`, 12 entries of 12 B (2026-12-06, computed; 8 entries and 96 B a day earlier) | 144 B |
| Internal | its two counters (changed with atomic instructions, which do not work on an address in external RAM) | 8 B |
| Internal | the flush's two line numbers and the flag of the line being written (2026-12-10, computed) | 9 B |
| Producer cost | one 256 B line buffer on the caller's stack | per call |

## Tests

- **Host (`host_test/`, 18 tests):** the pure ring core, garbage detection,
  reset, roundtrip, wrap-keeps-newest, oversized append, newest-window reads,
  header tamper, size mismatch, tuning-guard clobber harmless; since
  2026-12-05 the matcher of `log_manager_mute()` (4 tests, `test_mute.c`);
  since 2026-12-10 the flush's question (5 tests, `test_flush.c`): an empty
  queue, the caller's line in the queue and in the log task's hand, lines
  that came later, lines the queue dropped while one was being written, the
  numbers' wrap.
- **Bench (the composed firmware, in the firmware repo):** the legs C3 to
  C5, W1 and W4 of `.\test.ps1 https` provoke the lines `http_server_manager`
  named and check that the E count stays and `health.log_muted` rises.
- **Bench, the log before a restart** (firmware repo,
  `.\test.ps1 logrestart`): restarts by request and wakes from a sleep; the
  ring of the boot before holds `restarting: <reason>/<source>` and the line
  that says why in front of it. Red at every wake before the change.
- **On-target (`test_apps/`):** ESP_LOGx → custom sink capture, runtime level
  gate, the flush (a priority-5 task logs 21 lines and flushes: all 21 on the
  capture sink and the last one in the ring when it returns; the sink is slow
  for these lines, so a flush that does nothing fails), sink disable,
  drop-oldest under a priority-5 burst, and ring survival across a **real
  esp_restart()** (two-phase). Main partition table per rev 2.1.
