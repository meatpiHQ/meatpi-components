# http_server_manager

## Summary

Service component that owns the firmware's single HTTP server (`httpd_handle_t`):
port, socket configuration, and lifecycle. It is content-agnostic: it knows
nothing about dashboards or settings. Components register **API routes**
(`httpd_uri_t` handlers) and **static asset tables** (`http_asset_t`) into it;
the manager matches every request against its own route table and serves
assets through a catch-all that stands behind the table, so specific routes
always win. Assets can be embedded blobs (`EMBED_FILES`) or
filesystem files (VFS path: SD or internal), with optional **fetch-on-miss**:
a missing file with a `source_url` is downloaded once via an injected fetcher,
then served locally on every later request. See `ARCHITECTURE.md` §8.

## API

`include/http_server_manager.h`:

- `esp_err_t http_server_manager_init(void)`: prepare config; nothing listens yet.
- `esp_err_t http_server_manager_start(void)`: start the server and listen. The server itself gets the WebSocket routes and one wildcard; everything else is matched in the manager's table ("Routes are matched by the manager" below).
- `esp_err_t http_server_manager_stop(void)`: stop and release.
- `esp_err_t http_server_manager_register_uri(const httpd_uri_t *uri)`: one API route, into the manager's table (the struct is copied; the handler and `user_ctx` must outlive the server). Before the start or after it, the route is served from the next request on; a WebSocket route registers before the start only (`ESP_ERR_INVALID_STATE` after it). A route that could never be reached is refused with `ESP_ERR_HTTPD_HANDLER_EXISTS` (the same path and method again, or a path behind a wildcard registered earlier), a full table with `ESP_ERR_NO_MEM`; each refusal is an E line. One caller at a time (the composition root).
- `esp_err_t http_server_manager_register_handlers(const httpd_uri_t *uris, size_t count)`: batch form.
- `esp_err_t http_server_manager_register_assets(const http_asset_t *table)`, sentinel-terminated asset table. **Pre-start only** (tables are read lock-free by the catch-all). Earlier tables win on conflicts.
- `esp_err_t http_server_manager_set_asset_fetcher(http_asset_fetch_fn_t fn)`: inject the fetch-on-miss downloader (main wires the download component's ensure-present here). NULL disables; misses then 404 with `source_url` logged.
- `esp_err_t http_server_manager_set_request_gate(http_request_gate_fn_t fn)`: a per-request admission gate `bool fn(int sockfd)`. Every registered route (incl. WS pre-handshake) is installed behind a trampoline that consults the gate first; `false` → 403 (WS: refuse before the 101), `true` → chain to the real handler. Content-agnostic: the manager knows nothing about *why*; main wires it to `wifi_manager_http_request_allowed` for the network-trust lockdown. NULL disables. The gate runs in httpd-task context: keep it fast + non-blocking.
- `esp_err_t http_server_manager_set_lock_gate(http_lock_gate_fn_t fn)`: a lock gate `bool fn(int method, const char *uri)` (2026-11-27, the script engine's ECU flash lock). The same trampoline asks it after the admission gate and the password, for every request but WebSocket frames; `false` → `423 Locked` (`{"error":"locked: a script is writing an ECU. Wait for it to end, or ask it to stop (POST /api/scripts/stop)"}`). One gate; the composition root wires it to `script_engine_http_allowed()` (`main_glue.c`, since 2026-11-30; the script engine's init did it before), which passes reads and the run's own controls while a script is past its `flash_commit()` and refuses every other change (reboot, OTA, settings, file writes). A flash that failed, or a restart in the middle of one, refuses nothing here (2026-11-30): the device stays manageable, the bus stays locked. NULL disables. httpd-task context: fast + non-blocking.
- `esp_err_t http_server_manager_register_close_hook(http_session_close_fn_t fn)`: a listener for the end of a session (2026-11-18), called on the server's task with the session's socket BEFORE that socket is closed (it is installed as the server's `close_fn`, which runs the listeners and then closes). For a component that sends on a session's socket from a task of its own (`websocket_manager`): it forgets the socket under its own lock, so it can never send on a socket that is closed or whose number a later connection took. The server frees a session's context only after closing the socket, which is too late for that. At most `HTTP_SERVER_MANAGER_CLOSE_HOOKS` (4, one in use); one more is refused with an E line. A hook must be short and must not call back into the server.
- `void http_server_manager_capacity(size_t *used, size_t *cap)`: occupancy of the route table (2026-10-03): routes registered so far, WebSocket channels included, and the table's size (`HSM_MAX_BUFFERED_URIS`, 176 since 2026-12-04). Main prints it as `WICAN CAPS http_routes=157/176` and latches `registry_headroom` below 2 free; `/api/status` carries it in `health.caps.http_routes`. The table had overflowed three times (80, 96, 112) with the last registration refused each time; the third was found by this getter on its first boot, at 112 of 112.
- `esp_err_t http_server_manager_link_credential(char *out, size_t out_len)`: the credential a component inside the firmware puts on a request it replays over loopback for a client it can vouch for (2026-12-04, `ble_http` for a paired Bluetooth link). `out_len` at least `HTTP_SERVER_MANAGER_LINK_CREDENTIAL_LEN` (37). "The link credential" below says what it opens and who may ask.
- `void http_server_manager_set_password_mandatory(bool mandatory)`: the admin password as a rule of the product (2026-12-04, "A mandatory password" below). Off by default. The composition root calls it once, before the settings' boot apply.
- `esp_err_t http_server_manager_serve_only(const char *prefix)`: the setup window of a device that is not set up (2026-12-04, "The setup window" below): only the page, `GET /api/auth/state` and the routes under `prefix` answer. Called before `http_server_manager_start()`; NULL or `""` lifts it; `ESP_ERR_INVALID_ARG` for a prefix that does not start and end with a slash or is longer than 23 characters.
- `const char *http_server_manager_password_reason(const char *password)`: why a text cannot be an admin password (8 to 64 bytes, no control character), in words for the user, or NULL when it can. The rule the password route applies, for a caller that checks before it stores (`first_setup`).
- `bool http_server_manager_admin_password_set(void)`: true when an admin password is stored.
- `esp_err_t http_server_manager_set_admin_password(const char *password)`: store an admin password without a current one (2026-12-04): for the device's own setup, which sits behind a button on the device, never for a route handler. Every app token is revoked and every login ends, as when the route changes the password. Blocks for one derivation (about a second); while the server runs, the work is done on the server's task and the call waits for it. `ESP_ERR_INVALID_ARG` when `http_server_manager_password_reason()` has a reason, `ESP_FAIL` when the record could not be written.
- `httpd_handle_t http_server_manager_handle(void)`: escape hatch for APIs needing the raw handle (async WebSocket sends). Do not register handlers through it: the server holds a wildcard for every path and method, so it refuses a handler registered behind it, and such a handler would bypass the gates.

`http_asset_t` fields: `uri` (exact, or a prefix entry: a path ending in `/` plus
`*`, which serves a whole directory), `content_type` (inferred from extension if
NULL), `data_start`/`data_end` (embedded), `fs_path` (file, or directory for a
prefix entry), `content_encoding` (e.g. `"gzip"` for pre-compressed), and
`source_url` (fetch-on-miss origin).

Resolution rule: `data_start != NULL` → embedded; else `fs_path` → filesystem.
Registration validates each entry has exactly one usable source.

## Request pipeline

```
GET /api/ping        → route table → gates → component handler
GET /                → no route → catch-all → normalize → "/index.html" → asset lookup
GET /web/icons/x.svg → no route → catch-all → prefix entry → fs_path + remainder
GET /cached.js       → no route → catch-all → fs miss + source_url → fetcher() → serve
GET /a/../b          → no route → catch-all → normalize rejects traversal → 400
GET /nope            → no route → catch-all → no asset entry → 404
POST /api/ping       → no route with this method → 405, the session ended
GET /ws/obd (upgrade)→ the server's own WebSocket route → gates → handshake
```

## Routes are matched by the manager (2026-12-03)

Until 2026-12-03 every route was registered with the web server
(`httpd_register_uri_handler`). The server keeps a 32 B record and a copy of
the path for each one, and with `CONFIG_SPIRAM_MALLOC_ALWAYSINTERNAL=32` both
land in **internal** RAM: 8,564 B for 153 routes, measured. The manager
already held every route in its own table in PSRAM (`s_uris[]`, for the gate
trampoline), so the server's copies bought nothing.

Now the server is given only what it must hold itself:

- **the WebSocket routes**, in registration order, each behind the gate
  trampoline as before. The handshake is the server's own work, so it has
  to find those routes itself;
- **one wildcard for every path and method**, registered last. Its handler
  (`hsm_dispatch`) reads the path of the request line the way the server
  does, walks the manager's table and serves the request through the same
  trampoline as before (the admission gate, the password or an app token,
  the lock gate, the flash audit's row).

The matching rule is the server's own, so no answer changes:

- the routes are tried **in registration order**, the template compared by
  `httpd_uri_match_wildcard()` (a trailing `*` takes any rest, a trailing
  `?` makes the character before it optional), and the first route whose
  template and method fit answers. A specific route registered before the
  wildcard of its family wins (`/api/fs/list` before `/api/fs/*`);
- **behind the table stands the asset catch-all**, a GET on every path. A
  GET no route took is the asset server's, which answers 404 for a file it
  does not have. Any other method no route has is **405**, on a route's
  path and on a path nothing has alike, and the server ends the session
  after it. As before, 405 is answered without asking the gates;
- an absolute target (`GET http://host/api/status`, what a proxy sends)
  reaches the route of its path; the query string is no part of the match.

What changed for a registrant:

- **A route that could never be reached is refused at its registration**
  (`ESP_ERR_HTTPD_HANDLER_EXISTS`, one E line that names the route in its
  way): the same path and method again, or a path that a wildcard
  registered earlier already takes. The server made the same test, but only
  when the manager handed it the routes at the start, and one such route
  kept the whole server down.
- **A route registered after the start is served.** Before, the server
  refused it when its method was GET: the asset catch-all "already
  answered" every GET. Only a WebSocket route still has to register before
  the start (`ESP_ERR_INVALID_STATE` after it): it must stand before the
  wildcard in the server's own list, and that list is not the manager's to
  reorder while the server's task reads it.
- The table may grow while the server runs: a row is written whole before
  the count that makes it visible is stored (`atomic_size_t`), so the
  server's task never reads half a row. Registrations themselves are not
  serialised: one caller at a time, as the composition root does.

Measured on the bench unit (2026-12-03, firmware `dcdeac0` with and without
the change, `heap_probe.py --only found`: two restarts a side, read 156 s
after each boot, Bluetooth off):

| | Internal RAM free at idle | Lowest since boot |
|---|---|---|
| every route registered with the server | 78,699 B, 78,703 B | 41,840 B, 41,772 B |
| routes matched by the manager | 86,911 B, 86,935 B | 46,568 B, 46,592 B |
| difference | **+8.2 KB** | **+4.7 KB** |

A request costs what it cost: the server walked its own list with the same
function. 300 requests through the bench tunnel took 110 and 112 ms each in
two runs with the change and 116 ms in the one run without (no verdict on
speed, only that it is no slower). The image is 880 B larger.

The pure half is `http_server_manager_route.c` (the path of a request
line, the route that answers, the test for a route that could never be
reached), host-tested with 11 cases. Bench, in the firmware repo:
`.\test.ps1 routes` asks for every kind of answer (15 checks) and only
reads, so it also passes on a firmware from before the change: that run
(6.0.0-beta.17, 2026-12-03) is the reference the new matching was compared
with.

Serving details: query strings/fragments are stripped before matching; `/` maps
to `/index.html`; embedded assets (the UI itself) carry `Cache-Control:
no-cache` (cached, asked about on every load) and a weak `ETag` of size plus
the firmware build's ELF hash prefix (`W/"97be-3f0a1c22"`), so a new firmware
shows its page at once and an unchanged one answers `304` (2026-10-08, after
"flashed a new device but the changes did not take effect": the old
`max-age=3600` with a size-only ETag kept a browser on the previous build's
page for an hour at the same address); files on the filesystem keep
`public, max-age=3600` with a size+mtime `ETag`; `If-None-Match` is answered
by `304` either way. Filesystem files stream in 4 KB chunks.

## Security events for a listener (2026-12-04)

The server reports what an owner asks about after the fact to ONE listener,
set by the composition root with `http_server_manager_set_security_sink(fn)`
(`http_security_event_t`): a login, every wrong password, a logout that
ended a login, an app token that is none or was revoked (a wrong link
credential too, detail `link`), a request that another site's page made
(detail: its `Origin`), the admin password set, changed or removed (stored
by the device's own setup: no peer, detail `setup`), an app token made or
revoked (detail: its name). Every call carries the peer's address as text
and never a secret. The firmware's listener files them in `security_log`.
A listener and not a call, because that component registers a route here and
this one cannot depend on it; without a listener nothing is reported and
nothing else changes. The listener runs on the server's task, inside the
request: it must not block (the log's takes a queue slot, or counts a drop).

`http_server_manager_peer_text(req, out, len)` gives any handler the peer's
address the way these events carry it: IPv4 dotted, IPv6 written out, 39
characters at most, `""` when the socket does not say.

## Dependencies

- `esp_http_server`: **public** (`REQUIRES`); the header exposes `httpd_uri_t`
  and `httpd_handle_t`.
- `filesystem`: **private** (`PRIV_REQUIRES`); all file serving goes through
  `filesystem_open()`, so asset `fs_path` values are logical filesystem paths
  (`/data/...` internal flash, `/sd/...` SD once external_storage exists). The
  manager mounts nothing and assumes `filesystem_init()` ran first (Coding
  Standard §3). A missing file AND an unavailable backend both surface as
  open-failure → fetch-on-miss/404.
- **The download component is not a compile-time dependency.** Fetch-on-miss is
  an injected callback (`set_asset_fetcher`), wired by `main` at composition
  time. This keeps the graph shallow and this component buildable/testable
  before `download` exists.

Init order: after the network stack and any filesystems it will serve from;
routes/assets register between `init` and `start`; `start` after everything has
registered (asset tables and WebSocket routes register before the start
only; another route may still come after it).

## Settings

`http_server_manager`, version 2 (2026-12-04), reboot-to-apply:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `auth_enabled` | bool | `false` | ask for the admin password ("Admin password" below). On without a password stored, the device stays open. Where the product makes the password mandatory the switch has no say ("A mandatory password") |

Version 1 also held the password itself (`auth_password`, in clear). It is
no setting any more: "Where the password is kept" below has the step from
version 1. (The generic `/api/settings/*` routes belong to the `api_http`
glue component, not to this server.)

## The server's task runs on core 1 (2026-11-18)

`httpd_start` is given `core_id = 1`. Left without a core, the task ended up
pinned all the same, on core 0 in one boot and on core 1 in the next (the
IDF pins a task that uses the FPU to the core it runs on at that moment,
and a handler formats numbers). Core 0 has WiFi, Bluetooth, the timer task
and the CAN receiver, all above the server's priority 5. With a full CAN
bus streamed to a client that core is 80 to 98 % busy and core 1 has 40 to
55 % to spare. On the bench (`canmax` stage, `/api/status/tasks` sampled
every 2 s beside it): in a boot with the server on core 0 a plain request
took up to 3 s during a tier; on core 1 the slowest was 0.56 s in every
tier, and the task watchdog warnings for the idle task of core 0, seen in
five of nine runs that day, did not appear.

## Constraints & limitations (read before registering)

- **Asset tables register pre-start only** and are read lock-free afterwards;
  the table memory must be `static const` (lives forever).
- **Fetch-on-miss blocks the requesting httpd worker** until the download
  completes (simple block-then-serve). Large first-hit assets tie up one worker
  socket; with `lru_purge_enable` other requests still proceed. If this bites,
  the alternative (redirect-to-source while caching in the background) is a
  serve-path-only change.
- **GET only** on the catch-all. Any other method on an asset URI is answered
  405 (the path is known, the method is not; measured 2026-12-03, this line
  said 404 before); API routes declare their own methods.
- **ETag is identity-weak** (size+mtime for filesystem files, size+build hash
  prefix for embedded ones). Two filesystem files with identical size and
  mtime would collide: acceptable for fetched library assets, not
  cryptographic. Embedded assets no longer collide across builds.
- **`HSM_PATH_MAX` is 192**: URI + resolved FS path must fit; over-long
  requests are rejected with 400, over-long resolved paths don't match.
- **Traversal is rejected** by substring (`..` anywhere in the URI). Encoded
  traversal (`%2e%2e`) arrives decoded from httpd and is caught by the same
  check.

## Memory footprint

Task stack: **12 KB in PSRAM** since 2026-10-31
(`CONFIG_HTTP_SERVER_MANAGER_STACK_PSRAM`, the default; `TASK_httpd_psram.md`).
Every flash access a route handler makes runs through the `flash_jobs`
worker: the settings files (settings_manager), the `/data` operations and
streams (filesystem: `filesystem_open()` plus `filesystem_fread()` /
`filesystem_fstat()` / `filesystem_fclose()` in `serve_file()`), the NVS
records (restart_tracker, dev_status_manager, config_backup) and the OTA
session (ota_manager), so nothing on this task runs with the flash cache
off. 12 KB there because PSRAM is plentiful and a PSRAM stack overflow is
silent (standard, section 2): the 8180 B peak of 2026-07-11 keeps a wide
margin, the watermark is on `system -t`. The TCB stays internal (IDF
allocates it so). With the option off the stack is 8 KB internal, the
2026-09-22 size (`system -t` had shown 9060 B of 12 KB never used through
the BLE tunnel, storage and UDS benches; `TASK_internal_ram.md`).

**The flash audit** (2026-10-31): the gate trampoline reads the SPI flash
counters (`CONFIG_SPI_FLASH_ENABLE_COUNTERS`) before and after every
handler and accounts the deltas to the route's row (the catch-all's row for
the asset server; 161 rows of 16 B in PSRAM). The `http` console command
prints the routes whose requests moved the counters (`http -a`: every route
served): a superset of the routes that touch the flash from this task
(another task's flash work during the request counts too), which is the
list to read when the task's stack placement is in question. Pure half
`http_server_manager_audit_core.c` (host-tested), target half
`http_server_manager_audit.c`.

No task of its own beyond httpd's own workers (owned by esp_http_server). All
numbers **estimated**: replace with **measured** before release.

| Region                          | Where           | Size (est.) | Notes                          |
|---------------------------------|-----------------|-------------|---------------------------------|
| Route table `s_uris[176]`       | PSRAM `.bss`    | ~5.6 KB     | `EXT_RAM_BSS_ATTR` (157 in use, 2026-12-04); the table requests are matched against |
| Routes held by the server       | internal heap   | 192 B (measured) | the WebSocket routes and one wildcard: a 32 B record and the path each. 8,564 B while the server held all 153 routes (until 2026-12-03) |
| Asset table ptrs `s_tables[16]` | PSRAM `.bss`    | 128 B       | `EXT_RAM_BSS_ATTR`             |
| Audit rows `s_rows[177]`        | PSRAM `.bss`    | ~2.8 KB     | `EXT_RAM_BSS_ATTR`, the per-route flash counters |
| App tokens `s_store`, `s_undo`  | PSRAM `.bss`    | 600 B + 576 B | `EXT_RAM_BSS_ATTR`: the record as it is in NVS, and its copy for a save that fails (2026-11-29) |
| App tokens: uses, the lock      | internal `.bss` | about 120 B | the counters and the mutex (`// internal: FreeRTOS object`) |
| Logins `s_sessions[8]`, wrong passwords `s_throttle[8]` | PSRAM `.bss` | 352 B + 224 B | `EXT_RAM_BSS_ATTR` (2026-12-04): 44 B a login, 28 B an address |
| The password's record, its copy for the write, the digest of the right password | PSRAM `.bss` | about 190 B | `EXT_RAM_BSS_ATTR` (in internal RAM until 2026-12-05): `s_cred`, `s_write` (56 B each), the boot's key and the digest (32 B each) |
| The logins' lock                | internal `.bss` | about 90 B  | the mutex (`// internal: FreeRTOS object`) |
| A request's `Cookie` header     | heap            | its own length, transient | read whole for the session's cookie: a browser sends every cookie it holds for the address |
| Chunk buffer (per active file)  | internal heap   | 4 KB transient | `// internal: DMA / cache-off during FS read` |
| httpd stack                     | PSRAM heap (`task_caps`) | 12 KB | 8 KB internal with the option off |
| httpd control, TCB              | internal heap   | about 1 KB  | owned by IDF httpd             |

Without PSRAM (`CONFIG_SPIRAM` off) `EXT_RAM_BSS_ATTR` is empty and the
registries (~1.6 KB) land in internal `.bss`: correct fallback, not a bug.

Measure: `idf.py size-components`; internal-heap delta around a large file GET.

## Testing

- **Host (linux target):** `host_test/`, Unity suite for the pure logic (56
  cases; the four of 2026-12-04: the link credential's form, the
  loopback address, what the device asks of a request with and without
  a mandatory password, and which paths pass in the setup window): the asset match (normalization with query/fragment strip,
  root→index, traversal + overlong rejection; exact/prefix resolution, table
  precedence, remainder joining, MIME inference), the admin password (21
  cases: what a request presents, the rule for a new password, the
  cross-site rule, the logins' table, the delay after wrong passwords,
  SHA-256 and PBKDF2 against published vectors, the settings document from
  version 1 to 2), the flash audit, the app tokens, and the route matching
  (11 cases: the path
  of an origin-form and of an absolute target, a target without a path, the
  exact path and its method, the length that ends the path, first
  registered wins, wildcard and optional character, a route for every
  method, what stands behind the table, an empty table, a route that could
  never be reached).
- **On-target (pytest-embedded):** `test_apps/`, fully self-contained over
  **lwIP loopback** (`CONFIG_LWIP_NETIF_LOOPBACK`): the app starts the server,
  registers an API route + embedded + FS + fetch-on-miss assets with a stub
  fetcher, then asserts against `http://127.0.0.1` using `esp_http_client`.
  Covers route-beats-catch-all, embedded body match, FS prefix serving,
  exactly-one-fetch-then-local, 404, and traversal→400; since 2026-12-03 the
  manager's own route matching: a specific route before its family's
  wildcard, 405 for a method no route has, a route registered after the
  start, and the three refusals (the same route again, a route behind a
  wildcard, a WebSocket route after the start). No external network or
  instruments required; the markers are in `test_apps/README.md`.
- **Bench (the composed firmware, in the firmware repo):** `.\test.ps1
  routes` (every kind of answer, 15 checks, read-only), `.\test.ps1
  httpauth` (the gates, the password's route, the logins, the delay, the
  cross-site rule and the app tokens), `.\test.ps1 firstpw` (a build that
  makes the password mandatory: nothing answers before the first password,
  no removal), `.\test.ps1 factory` (the factory default mode: in its
  setup window nothing but the page and the setup routes answers),
  `.\test.ps1 hapassword` (a real Home Assistant against a
  device that asks for its password).

## Files

| File                              | Responsibility                            | Host-testable |
|-----------------------------------|-------------------------------------------|:-------------:|
| `http_server_manager.c`           | lifecycle, registries, the gate trampoline, the dispatcher |  |
| `http_server_manager_route.c`     | route matching: the request's path, the route that answers, a route that could never be reached | ✓ |
| `http_server_manager_match.c`     | asset URI normalize, table resolve, MIME  |       ✓       |
| `http_server_manager_serve.c`     | embedded/FS serving, fetch-on-miss, ETag  |               |
| `http_server_manager_auth.c`      | the admin password: what a request presents, what the device asks (open, a credential, the first password), the rule for a new password, the cross-site rule | ✓ |
| `http_server_manager_session.c`   | the logins' table, the delay after wrong passwords (the clock is handed in) | ✓ |
| `http_server_manager_crypto.c`    | SHA-256 and PBKDF2-HMAC-SHA256 through PSA |       ✓       |
| `http_server_manager_migrate.c`   | the settings document from version 1 to 2, the rule a document must meet | ✓ |
| `http_server_manager_cred.c`      | the password's record in NVS, the check of a password |  |
| `http_server_manager_gate.c`      | the judge of a request, the gate, its answers (401, 403, 429) |  |
| `http_server_manager_login.c`     | the routes: login, logout, state, a new password |  |
| `http_server_manager_settings.c`  | the settings descriptor (`auth_enabled`), the step from version 1 on the device |  |
| `http_server_manager_token_core.c`| app tokens: form, names, the table        |       ✓       |
| `http_server_manager_token.c`     | app tokens: the NVS record, the routes    |               |
| `http_server_manager_audit_core.c`, `_audit.c` | the flash audit: the rows, the counters | ✓ (core) |
| `http_server_manager_cli.c`       | the `http` console command (`http`, `http -a`, `http tokens`, `http auth`) |  |
| `include/http_server_manager.h`   | public API + `http_asset_t`               |               |
| `http_server_manager_private.h`   | internal shared declarations              |               |

## Admin password (2026-07-19; a salted hash, logins, a delay and a cross-site rule since 2026-12-04)

Off by default: an open device, the historic behavior. With the setting
`auth_enabled` on AND a password stored, every inbound request (all
routes, files served from the filesystem, WebSocket handshakes) must show
that it may pass, at the same trampoline as the network-trust gate (trust
403 first, then this gate). The frames of a WebSocket session that passed
its handshake are not checked again (2026-11-18): a frame has no headers.
A handshake that does not pass is answered like any other request, with
the gate's 401, 403 or 429 as plain HTTP, and the connection is closed
behind the answer (2026-12-04: until then the pre-handshake callback
returned its error and the server closed the connection without a word,
so a client that is no browser could not tell a missing password from a
dead device; found by the bench's check X4 on the unit). Its 401 carries
the `Bearer` challenge, never `Basic`: no browser prompt could answer a
handshake. The network-trust gate still closes a handshake without an
answer.
SAFE MODE's server is separate and never gated: recovery with the device
in hand always works.

`auth_enabled` on with no password stored does nothing: the device is
open, says so in one W line at boot, and the page says it beside the
switch.

The history: a plain password in the settings since 2026-07-19 (Ali: "just
a basic password for now"), app tokens since 2026-11-29. The rebuild of
2026-12-04 is three items of the EU cybersecurity list (RED, EN 18031):
the password is not stored (E1), guessing is slowed down (A3), and a
browser logs in once and another site's page cannot use that login (A4).

### A mandatory password (A2, A5)

The component leaves the password to its owner unless the product says
otherwise: `http_server_manager_set_password_mandatory(true)`, called once
by the composition root before the settings are applied. The pure rule is
`hsm_ask(mandatory, enabled, stored)` (host-tested):

| the product | a password is stored | `auth_enabled` | the device |
|---|---|---|---|
| optional | no | any | is open |
| optional | yes | off | is open |
| optional | yes | on | asks for a credential |
| mandatory | yes | any | asks for a credential |
| mandatory | no | any | waits for the first password |

**Waiting for the first password.** The device shows nothing. Three things
answer: the page (its embedded files), `GET /api/auth/state`, and `POST
/api/auth/password`, which takes a first password without a current one.
Every other request, a WebSocket handshake included, is refused with 401
and the body `{"error":"this WiCAN has no admin password yet: open its page
and set one","password_set":false}`. The challenge is `Bearer`, never
`Basic`: no password a browser's own prompt could collect would be right. A
password or a token that such a request shows is not judged and not
counted. The answer is 401 and not 403 so that a client that knows how to
ask its user for a password does (the Home Assistant integration opens its
dialog); the user sets the password on the page first.

The route that sets the first password is asked by the device's own page:
a request made by another site's page is refused before it ("Requests made
by another site's page"), so a website open in the owner's browser cannot
set the password for him. Whoever reaches the page first on a network the
device answers sets it. The state route says `"mandatory":true`, and
`"required":true` with `"password_set":false` while the device waits.

**With a password stored** the device asks for it whatever `auth_enabled`
says, and `POST /api/auth/password` with an empty `"new"` is refused with
400 (`the admin password is mandatory: it can be changed, not removed`).
A stored `auth_enabled` false is still read and written without complaint:
every unit that never had a password holds it, and so does every backup of
one. The page hides the switch.

A forgotten password is ended by a factory reset (safe mode offers it with
the device in hand); nothing else removes it.

At boot one W line says that the device waits (`no admin password is
stored: the page asks for one, every other request is refused until it is
set`), and `http auth` on the console says `mandatory on this firmware`.

In the WiCAN PRO firmware the rule is behind the build option
`CONFIG_WICAN_SETUP_REQUIRED`, off in a plain build (2026-12-04): a client
that cannot give a password stops working on a unit with the rule, so the
Home Assistant integration with app tokens is released first. Bench:
`.\test.ps1 firstpw`.

### The setup window (A1)

A device that is not set up (the firmware's factory default mode, the
component `first_setup`) starts this server for one purpose: the page that
takes its passwords. `http_server_manager_serve_only("/api/setup/")`,
called before the start, shuts everything else:

| Request | Answer |
|---|---|
| the page (its embedded files) | served |
| `GET /api/auth/state` | served, with `"setup":true` |
| a route under the prefix | served, without a credential (there is none to give yet) |
| anything else, a WebSocket handshake included | 403 `{"error":"this WiCAN is being set up: open its page and set its passwords","setup":true}` |

The refusal comes before the password is looked at: a credential on such a
request is not judged and not counted, so the window is no place to try
passwords on a device that already has one. The answer is 403 and not 401:
no password opens anything in the window. The rule for requests made by
another site's page stands before it, as everywhere ("Requests made by
another site's page"): a website open in the browser of the person at the
device cannot send the passwords for them. The pure rule is
`hsm_only_passes(prefix, path)` (host-tested): the path begins with the
whole prefix, so `/api/setup` and `/api/setups/x` do not pass.

The firmware never lifts the window while the server runs: the mode ends
with a restart. Bench: `.\test.ps1 factory`.

### What a request can show

| | Where | For |
|---|---|---|
| a login | the cookie `wican_session`, handed out by `POST /api/auth/login` | the web page |
| an app token | `Authorization: Bearer wct_...` (or the password part of `Basic`) | an app, "App tokens" below |
| the password itself | `Authorization: Bearer <password>`, or `Basic` with any user name | a tool, a script, a stock browser's own prompt |
| the link credential | `Authorization: Bearer wcl_...`, from the unit itself only | `ble_http`: a request over a paired Bluetooth link, "The link credential" below |

- A request that shows none of them: **401** `{"error":"password
  required"}` with `WWW-Authenticate: Basic realm="WiCAN"`, so a stock
  browser asks with its own prompt and sends the password with every
  request from then on (the WebSocket handshake included). The page marks
  its own requests with the header `X-WiCAN-Page`; those get
  `WWW-Authenticate: Bearer realm="WiCAN"` instead, so no browser prompt
  comes up in front of the page's login form.
- A wrong password: **401**, the same body. An oversized `Authorization`
  header is not read: no secret, 401.
- A password from an address that has to wait ("Wrong passwords" below):
  **429** with `Retry-After` and `{"error":"too many wrong passwords from
  this address: wait N s","retry_after":N}`. The password is not looked at.
- A request another site's page made ("Requests made by another site's
  page" below): **403**, before any of the above.

Without a login the device serves three routes (`POST /api/auth/login`,
`POST /api/auth/logout`, `GET /api/auth/state`) and the page's own files
(the assets embedded in the firmware: the page and its script chunks), so
the page can load and show its login form. A file on the filesystem
(`/cache/*`, a fetched library) is not embedded and asks for the login.
The cookie `wican_auth=<password>` of the first design is not read any
more: it put the password itself into every request and into the
browser's cookie store.

### Where the password is kept (E1)

Until 6.0.0-beta.17 the password was a setting (`auth_password`) and sat
in the settings file in clear. Now the device keeps
**PBKDF2-HMAC-SHA256** of it (PSA crypto, a random salt of 16 bytes,
`HSM_CRED_ITER` rounds) in an NVS record of its own (namespace `hsm_auth`,
key `admin`, 56 B: version, rounds, salt, hash), written through
`flash_jobs_run()`. The password itself is not stored, not logged, and no
route returns anything of the record.

- **Set and changed with `POST /api/auth/password`**, at once and without
  a restart: 8 to 64 bytes, no control character (`hsm_password_rule`).
  While the gate is on, the current password must be sent along, whatever
  the request passed the gate with (a login, the password in a header),
  and an app token cannot change it. Every app token is revoked and every
  other login ends. While the gate is off the device is open: whoever
  reaches it may set a password, as they may change every setting.
  An empty `"new"` removes the password under the same rule: the record
  leaves NVS, every login ends and the device is open whatever the switch
  says. The page does not offer that (its switch opens the device); it is
  there for a tool and for the bench, which has to leave a unit as found.
- **A firmware update keeps the password.** The settings descriptor is
  version 2 (the switch alone). The step from version 1
  (`hsm_settings_migrate`, pure and host-tested, and `on_migrate` around
  it) takes `auth_password` out of the document. In the boot pass it
  first makes the record from it and gives the app tokens' record its new
  tag, so no browser setting and no app is lost. The record is written
  BEFORE the settings manager stores the file without the password; a
  power cut in between repeats the step, which then finds the record
  already right. A password of the old rule (4 characters were enough) is
  kept as it is.
- **A backup does not hold the admin password.** The record is no
  setting, so a backup file has nothing of it, and restoring a backup made
  by an older firmware (version 1) drops its `auth_password`: the device
  keeps the password it has. `on_migrate` also runs for the dry run of a
  restore, so outside the boot pass it does not touch the record.
- **A settings document that brings a password is refused**
  (`hsm_settings_check`: 400, and the reason names the route). An empty
  `auth_password`, which a page of the old firmware still in a browser's
  cache sends with every save, is let through.
- **Going back to a firmware before 6.0.0-beta.18 switches the password
  off**: that firmware does not take the version 2 file and starts this
  component from its defaults (open). The record stays in NVS and holds
  again after the next update.
- **A factory reset** erases NVS, the record with it: no password, open.

The rounds are what a password costs that has to be derived. The right
password costs it once per boot: its SHA-256 under a key made at boot is
kept in RAM, so a client that sends the password with every request (a
stock browser, a script) pays for the first one only. A wrong password
always pays, and the server's one task serves nothing else meanwhile,
which is one reason for the delay below. `http auth` on the console
prints the rounds and how long the last derivation took.

**Measured on a WiCAN PRO, 2026-12-04:** one derivation with
`HSM_CRED_ITER` = 10000 rounds takes 977 to 988 ms (five in a row, each a
`POST /api/auth/password` that answered after 997 to 1029 ms; the boot
that turned an old setting into the record took 1071 ms for its pass).
That is 98 microseconds a round through the PSA interface, on the
server's task. The number of rounds is kept at 10000: a login waits one
second once, and a second of the server's task per wrong password is what
the delay after wrong passwords bounds. It is not a number a standard
asks for. Two things to know before it is raised: the server serves
nothing else during a derivation, and the time grows in step with the
rounds. A record keeps the rounds it was made with, so a later change
applies to passwords set after it.

### Logins (A4)

`POST /api/auth/login {"password":"..."}` answers 200 and sets
`wican_session=<32 hex>; Path=/; HttpOnly; SameSite=Strict`: 128 random
bits (`esp_fill_random`) the page's scripts cannot read and the browser
does not attach to a request another site's page makes. Only the password
logs in, not an app token. The device keeps `HSM_SESSION_MAX` = 8 logins
in RAM, each with the address it was made from (for `http auth`, not as a
rule: an address changes with the network). A ninth takes the place of
the one used longest ago.

A login ends with `POST /api/auth/logout`, after `HSM_SESSION_IDLE_S` =
3600 s without a request, when the password changes (every login but the
one that changed it), and **at every restart**: the table is not stored,
so a device that slept asks again. The cookie has no `Secure` attribute
(the device speaks plain http) and no lifetime (a session cookie: closing
the browser forgets it).

`GET /api/auth/state` tells a client what it needs before it shows
anything: `{"required","password_set","authenticated","how",
"min_length","retry_after"}`, with `how` one of `open`, `session`,
`password`, `token`, `link`, `none`. It is served without a login and says
nothing else.

### Wrong passwords (A3)

Counted per client address (`hsm_throttle_*`, pure and host-tested):

- three tries in a row are judged at once. After the third wrong one the
  address has to wait 1 s before its next password is judged, after the
  fourth 2 s, then 4, 8, 16, 32, and 64 s from then on
  (`HSM_THROTTLE_CAP_S`);
- during the wait no password from that address is judged, a right one
  included (429): a guess must not learn anything while it waits;
- the right password, once judged, clears the count. So does
  `HSM_THROTTLE_FORGET_S` = 900 s without a wrong one;
- logins and app tokens are not held up by the wait, so a page that is
  logged in and the Home Assistant integration keep working while
  somebody guesses from the same address;
- the table has `HSM_THROTTLE_MAX` = 8 addresses. An address it does not
  know takes over the row that failed longest ago **with its count**, so
  changing the address does not start at zero. With nine or more
  addresses guessing in turns the rate is about eight times that of one;
- a secret in a token's form that is no token (a revoked app that keeps
  asking) is refused with 401 and a W line, and is NOT counted: 128
  random bits are not guessed, and the app's owner types the password
  from that very address to give it a new token.

One address at the cap gets about 1,350 tries a day. Against a password
of 8 random characters that is nothing; against "12345678" no delay
helps, which is why the rule asks for length and the manual for a
password that is not on a list. The W lines: the 1st to 5th wrong
password of an address, then every power of two, each with the address,
the count and the wait. Behind a reverse proxy every client has the
proxy's address and they share one count.

### Requests made by another site's page (A4)

A browser sends a login's cookie, and a password it was given at its own
prompt, with requests to the device whoever made them. So before any
credential is looked at (`hsm_site_allowed`, pure and host-tested):

- a route asked for with `Sec-Fetch-Site: cross-site` or `same-site` is
  refused, whatever its method;
- `Sec-Fetch-Site: same-origin` or `none` passes: the browser's own word
  that the page of this very address, or the user, made the request. A
  script cannot set that header;
- without that word (a browser sends it over https only, so a device
  reached directly never sees it), a request that changes something (any
  method but GET, HEAD, OPTIONS) and a WebSocket handshake that carry an
  `Origin` pass only when it names the host the request was sent to:
  `Host`, or the first `X-Forwarded-Host` behind a reverse proxy;
- a request with neither header is no browser's and goes on to the
  password. So does a read with a foreign `Origin`: it changes nothing,
  and without a CORS header its answer does not reach the other site.

The answer is 403 `{"error":"a request made by another site's page is
refused"}` and a W line (the 1st to 5th, then every power of two). The
page itself (the asset server) may be opened from a link anywhere. The
firmware sends no CORS header on any route, so another site's script
cannot read an answer either.

What this asks of a reverse proxy in front of the device: speak https to
the browser (then the browser's word decides), or hand on the browser's
`Host`, or set `X-Forwarded-Host`. A plain http proxy that rewrites the
`Host` and sets no `X-Forwarded-Host` gets 403 for every change made from
the page.

### The link credential (A7)

`ble_http` replays a request from a paired Bluetooth link against this
server over loopback (`http://127.0.0.1:<port>`). Such a request has no
login and cannot carry one, so with a password asked for every one of
them was answered 401. The approved rule (item A7): a request over a
paired link counts as logged in. The server cannot see a Bluetooth link,
so the component that can vouches for it with a credential only the unit
itself can show:

- `http_server_manager_link_credential(out, len)` hands a caller inside
  the firmware `wcl_` and 32 lowercase hex digits
  (`HTTP_SERVER_MANAGER_LINK_CREDENTIAL_LEN` = 37 with the end): 128
  random bits (`esp_fill_random`) made at every boot in `hsm_login_boot()`,
  kept in RAM only, never stored, never logged, in no route's answer.
  `ESP_ERR_INVALID_STATE` before the boot apply made it.
- The gate takes it in `Authorization: Bearer wcl_...` **only on a
  connection whose two ends are the loopback address** (`getpeername` and
  `getsockname`, `hsm_addr_is_loopback`: `127.x.y.z` or `::1`). Both ends
  are asked because lwIP takes a packet for any of the unit's addresses on
  any interface: "it came from 127.0.0.1" alone is a claim, while an
  answer to that claim never leaves the unit. The comparison runs in
  constant time and in any case, so the place alone gives no early answer.
- A secret in that form that is not valid, or not from the unit itself, is
  refused with 401 and a W line (the 1st to 5th, then every power of two).
  It is not counted against the address: 128 random bits that change at
  every boot are not guessed.
- **What it opens**: what a login opens, with three exceptions. It cannot
  create an app token (403: an app that pairs would turn a Bluetooth
  pairing into a credential for the network), it cannot revoke one (403,
  "the admin password is needed to revoke a token"), and
  `POST /api/auth/password` asks for the current password as from
  everybody. `GET /api/auth/state` says `"how":"link"`.
- Who may ask for the credential is a matter of the firmware's own code:
  today `ble_http` alone, and only for a link that is paired with a
  passkey that is not the factory one (`ble_http/README.md`, "Who a
  request is"). A component that hands it to a request it cannot vouch
  for opens the device.

The pure parts (`hsm_link_format_ok`, `hsm_link_format`,
`hsm_addr_is_loopback`) are host-tested (2 cases).

### What it does not do

- It does not protect the link: the device speaks plain http, so the
  password, a login's cookie and an app token cross the network in clear.
  On the device's own access point WPA2/WPA3 covers them; on a shared
  network they are readable by whoever can listen.
- The page inside another site's frame does not stay logged in
  (`SameSite=Strict`).
- The random numbers are the chip's (`esp_fill_random`). With every radio
  off (a client on USB or Ethernet alone) the IDF promises the chip's
  second noise source only.
- SAFE MODE has no password: it needs the device in hand.
- While a mandatory password has not been set, whoever reaches the page
  first sets it. The device does not ask for a hand on it (a button) for
  that, and it does not limit the first password to its own access point.

Console: `http auth` (read-only) prints whether a password is asked for
and stored (and whether it is mandatory), the rounds and the last derivation's time, the logins (the
address, since when, the last request) and the addresses with wrong
passwords (the count, the wait). Never a session's value.

Bench, in the firmware repo: `.\test.ps1 httpauth`. Bench-verified first
on 2026-07-19 (the gate with a plain password); the legs for the record,
the logins, the delay and the cross-site rule are of 2026-12-04.

## App tokens (2026-11-29, GitHub issue #1106)

With the admin password on, an app that talks to the device (the Home
Assistant integration first) had two choices: keep the user's password, or
not reach the device at all. An app token is the third: the app is given
the password once, asks the device for a secret of its own and keeps that.
The password never has to be stored outside the device, an app can be
signed out without changing the password, and a new password signs every
app out.

- **A token** is `wct_` and 32 lowercase hex digits (128 random bits from
  `esp_fill_random`). It is accepted where the password is: in the
  `Authorization` header (`Bearer`, or the password part of `Basic`), on
  a WebSocket handshake too. It opens what the password opens, with these
  exceptions: it cannot create tokens, it cannot log in or change the
  password, and it can revoke only itself.
- **The device keeps the SHA-256 of a token, never the token**, under the
  name the app gave it: `HSM_TOKEN_MAX` = 8 names of 31 printable
  characters. A token is checked with one SHA-256, not with the
  password's derivation: 128 random bits need no slowing down, and the
  delay after wrong passwords does not hold a token up.
- **The record is in NVS** (namespace `hsm_auth`, key `tokens`, 600 B),
  not in the settings: a token is made at run time and must hold at once,
  and a settings group is replaced whole by the page's Submit. It is read
  at the boot apply and written only when a token is made or revoked, both
  through `flash_jobs_run()`.
- **A new admin password revokes every token**, at once (`POST
  /api/auth/password`, since 2026-12-04). The record also carries a tag of
  the password's record (16 bytes of a SHA-256 over its salt and hash); a
  boot that finds another one, which is what a token write that failed
  during a password change leaves, drops them all and says so in one W
  line. Switching `auth_enabled` off and on again keeps them. The update
  from a firmware that kept the password in the settings gives the record
  its new tag in the same step that makes the password's record, so the
  update signs no app out.

Routes (the component's own, registered at init; `components/HTTP_API.md`
has the rows):

| Route | Who may | Answer |
|---|---|---|
| `POST /api/auth/token` `{"name":"..."}` | the admin password itself, or a login | 200 `{"name","token"}`, the only time the token is shown; the same name again replaces its token. 400 a name that is none, 403 asked with a token, 409 the admin password is off, 507 eight other names hold the table |
| `GET /api/auth/tokens` | any request that passes the gate | `{"auth_enabled","cap":8,"tokens":[{"name","created","uses"}]}`: `created` in epoch seconds by the device's clock, `uses` the requests the gate let pass on that token since boot. No secret |
| `DELETE /api/auth/token?name=<name>` | the admin password, a login, or the token of that name | 200 `{"ok":true}`, 404 no such name, 403 a token asking for another name |

Console: `http tokens` lists the names (read-only, like the rest of the
`http` command). The web page lists them under All Settings > Web server,
each with a Revoke button (`web_ui_v2`'s README, "App tokens under the
admin password").

The pure part (`http_server_manager_token_core.c`: the token's form, the
name rule, the table by name and by hash, the query value's decoding) is
host-tested (5 cases). Bench, in the firmware repo: the T legs of
`.\test.ps1 httpauth` (the routes), and `.\test.ps1 hapassword` (a real
Home Assistant with the integration: the password asked once, the token
kept, the history catch-up, a revoked token, the removal).

What a token does not do: it does not narrow what its holder may do (the
integration updates the firmware, and whoever may do that may do
anything), and it does not protect the link (the device speaks plain
http, as the password does).
