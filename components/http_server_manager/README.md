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
- HTTPS (2026-12-05, "HTTPS" below): `http_server_manager_set_tls_names(common_name, alt_names, count)` (the names the unit's own certificate holds, before the start), `http_server_manager_req_is_secure(req)` (this request came over https), `http_server_manager_fd_is_secure(fd)` and `http_server_manager_server_of(fd)` (which server a session's socket belongs to, any task), `http_server_manager_secure_handle()` (the HTTPS server's handle, NULL while it does not run), `http_server_manager_session_write(fd, data, len)` (a write to a TLS session from outside a request, on the HTTPS server's own task only).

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

`http_server_manager`, version 3 (2026-12-05), reboot-to-apply:

| Key | Type | Default | Meaning |
|---|---|---|---|
| `auth_enabled` | bool | `false` | ask for the admin password ("Admin password" below). On without a password stored, the device stays open. Where the product makes the password mandatory the switch has no say ("A mandatory password") |
| `https` | bool | `true` | the HTTPS server on port 443 beside the one in clear ("HTTPS" below). Off: the page and the API are served in clear only |
| `plain_http` | `serve` or `redirect` | `serve` | what a request in clear from the home network, an uplink or the VPN gets: an answer, or `307` with the https address. The unit itself, its own access point and the USB link are answered in clear whatever this says |

Version 1 also held the password itself (`auth_password`, in clear). It is
no setting any more: "Where the password is kept" below has the step from
version 1. Version 3 added `https` and `plain_http`; a stored file of
version 2 takes their defaults, nothing is carried over. (The generic
`/api/settings/*` routes belong to the `api_http` glue component, not to
this server.)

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
| The HTTPS server, up and idle (2026-12-05) | internal heap, PSRAM heap | 1.4 KB internal, 21 KB external (measured: the setting on, off and on again on one build) | its task's 16 KB stack (external, 3.9 KB used under the bench's load), its sessions' table, the TLS library's state; nothing with `https` off |
| One TLS session                 | internal heap, PSRAM heap | 0.74 KB internal, 28 KB external (measured, the mean of four) | the TLS record buffers are external; given back when the session ends. Four at most |
| The certificate's task `hsm_cert` | PSRAM heap    | 12 KB, for about a second at the start | deleted when the pair is read or made (4.4 KB used when it is made, 3.2 KB when it is read) |
| The key and certificate `s_rec`, the fingerprint, the names | PSRAM `.bss` | about 1.6 KB | `EXT_RAM_BSS_ATTR`: the record as it is in NVS (1,288 B), the SHA-256, the subject and four alternative names |
| The request lock, the two socket sets | internal `.bss` | about 100 B | a binary semaphore (`// internal: FreeRTOS object`) with its owner (an atomic; its depth, 4 B, is in external RAM), the atomics of the TLS sessions and of the WebSocket sessions (the compare-and-swap instruction does not work on an address in external RAM) |
| The TLS sessions by socket `s_session` (2026-12-06) | PSRAM `.bss` | 96 B | `EXT_RAM_BSS_ATTR`: one pointer for each socket the stack can have (24), for the read of a session; the HTTPS server's task alone uses it |

Without PSRAM (`CONFIG_SPIRAM` off) `EXT_RAM_BSS_ATTR` is empty and the
registries (~1.6 KB) land in internal `.bss`: correct fallback, not a bug.

Measure: `idf.py size-components`; internal-heap delta around a large file GET.

## Testing

- **Host (linux target):** `host_test/`, Unity suite for the pure logic (62
  cases; the six of 2026-12-05 are HTTPS, `test_tls.c`; the four of
  2026-12-04: the link credential's form, the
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
  wildcard, a WebSocket route after the start); since 2026-12-06 that the
  request lock leaves the server task's priority alone (`PRIO`: a handler
  takes a mutex, a task 10 above waits for it, the handler gives it back
  and is at its own priority again while the request is still served). The
  stage that runs the app compares no marker, so this check withholds
  `TEST DONE` when it fails. No external network or
  instruments required; the markers are in `test_apps/README.md`.
- **Bench (the composed firmware, in the firmware repo):** `.\test.ps1
  routes` (every kind of answer, 15 checks, read-only), `.\test.ps1
  httpauth` (the gates, the password's route, the logins, the delay, the
  cross-site rule and the app tokens), `.\test.ps1 firstpw` (a build that
  makes the password mandatory: nothing answers before the first password,
  no removal), `.\test.ps1 factory` (the factory default mode: in its
  setup window nothing but the page and the setup routes answers),
  `.\test.ps1 hapassword` (a real Home Assistant against a
  device that asks for its password), `.\test.ps1 https` (the HTTPS
  server: "HTTPS" below).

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
| `http_server_manager_settings.c`  | the settings descriptor (`auth_enabled`, `https`, `plain_http`), the step from version 1 on the device |  |
| `http_server_manager_tls_core.c`  | HTTPS, the pure part: when a request in clear is sent on, the https address from a `Host` header, the fingerprint's text, the names a certificate may hold | ✓ |
| `http_server_manager_tls.c`       | the HTTPS server: its start, its sessions, the read of a session, the redirect, the write from outside a request, the lines left out of the log |  |
| `http_server_manager_cert.c`      | the unit's own key and certificate: made, stored in NVS, read |  |
| `http_server_manager_lock.c`      | one request at a time across both servers, which sessions are WebSockets, the end of a session (the close listeners) |  |
| `http_server_manager_tls.h`       | what those four share |  |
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
`CONFIG_WICAN_SETUP_REQUIRED`. Every release has it since 6.0.0-beta.19
(`.\build.ps1 -Release`); a plain build has not, because a client that
cannot give a password stops working on a unit with the rule, and that is
most of the benches. The Home Assistant integration logs in since its
version with app tokens. Bench: `.\test.ps1 firstpw`.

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
anything), and it does not protect the link by itself: over plain http it
can be read on the way, as the password can. Over https ("HTTPS" below) it
cannot.

## HTTPS (2026-12-05, the EU cybersecurity list's items C2 to C4)

A second server on port 443 (`HTTP_SERVER_MANAGER_TLS_PORT`) beside the one
on port 80: the same route table, the same gates, the same WebSocket
channels, the same asset server. On by default (the setting `https`). A
handler does not have to know which server called it;
`http_server_manager_req_is_secure(req)` tells one that wants to know.

**The certificate is the unit's own.** An ECDSA P-256 key made on the unit
and a certificate the unit signs itself (`http_server_manager_cert.c`). No
two units share a key and none leaves the factory with one.

- Made once, at the first start of the HTTPS server, on a short-lived task
  (`hsm_cert`, a 12 KB stack in external RAM: making the pair used 4.4 KB of
  it, reading the stored one 3.2 KB, both measured 2026-12-05; `http auth`
  shows the figure of the last start). Making it takes about a second.
- Kept in ONE NVS blob (namespace `hsm_tls`, key `identity`: the key and
  the certificate together, so a power cut during the write leaves the old
  pair or the new one). Read and written by the `flash_jobs` worker. **The
  key is stored in clear,** like every other secret in this NVS: the
  encryption of the stored data is a step of its own on the plan.
- **A factory reset makes a new one.** Both resets erase the NVS, so the
  start behind a reset makes a new pair and the fingerprint changes. Who
  pinned the old certificate (an integration) is told by the mismatch and
  has to pair again, as it has to for its app token. Checked by the
  `fullreset` stage (C6). There is no button that makes a new certificate
  without a reset.
- Its names come from the product
  (`http_server_manager_set_tls_names()`, before the start): the subject is
  the unit's name, the alternative names are up to four DNS names or IPv4
  addresses. WiCAN gives `wican_<id>`, `wican_<id>.local` and the access
  point's address as stored at that moment. A later change of that address
  shows only in the next certificate.
- Its dates are fixed: 2025-01-01 to 2049-12-31. The unit's clock is not
  known to be right at its first start, and a client that refuses a
  certificate "not valid yet" would lock its owner out. The dates say
  nothing about when the unit was made.
- No CA flag, key usage "digital signature" and extended key usage "server
  authentication", both marked critical. No key identifiers.
- **Nobody vouches for it, so a browser warns about it once.** Who trusts
  it does so by its SHA-256 fingerprint, which `GET /api/auth/state`
  (`https.fingerprint`, 32 pairs of hex digits with colons), the console
  (`http auth`) and the page (All Settings > Web server, with a Copy
  button) show. The fingerprint is no secret and is readable without a
  login: it is what a client compares BEFORE it sends a password.

**Two servers, two tasks, one request at a time**
(`http_server_manager_lock.c`). Every handler of every component was
written for one server task and many keep their working memory in a static
buffer; the logins, the tokens and the flash audit were that task's alone
too. So a request is served under one recursive lock from the first gate to
the handler's return, and so is the end of a session. What one server does
for long (a firmware upload, a client that takes its answer slowly) holds
the other up, as it held every other request up when there was one server.
A TLS handshake runs outside the lock: a client that is slow to shake hands
holds up the HTTPS server only (measured: the server in clear answered in
0.1 to 0.2 s while a silent client sat on port 443).

The lock is a binary semaphore with its owner and its depth kept beside it,
not a mutex (2026-12-06). The kernel lends a task that holds a mutex the
priority of a higher task that waits for it, and takes the lent priority
back only when the task holds no mutex at all. A handler takes other
components' mutexes all the time (a flash write, a setting), and the Wi-Fi
task waits for some of them. With a mutex as the request lock (2026-12-05)
the server's task therefore kept priority 23 (its own is 5) from the first
such moment to the end of the request: seen on the unit in a firmware
upload (`system -t`: `httpd` at 23 for the rest of it), above every task of
the application. Only the two servers' tasks take the lock, and both run at
one priority, so no task needs a priority passed on through it. The
on-target app holds a handler to it (`PRIO`): red with the mutex
(`lent=+10 after=+10`), green since.

How long one request may hold the lock is the handler's business. The
upload handlers of `api_http` and `multipart_upload` wait for a silent
client for 30 s and then give the request up (their READMEs); until
2026-12-06 they waited for as long as the connection lived.

**A read that timed out means the same on both servers** (2026-12-06,
`tls_recv()`). The IDF's HTTPS server hands the TLS library's code through,
and the library says "want read" where the server in clear says
`HTTPD_SOCK_ERR_TIMEOUT`. Whatever asks "did nothing come, or did the
connection break?" therefore took a pause of 5 s over https for a broken
connection: the server's own reading of a request's head (a 408 in clear,
over https the connection just closed), the upload handlers, and the two
handlers that ask a slow client again (`config_backup`, `first_setup`).
Seen on the bench: a file sent over https whose client paused was ended
after 5 s with "interrupted body", where the same pause in clear was waited
for. The manager puts its own read in place of the IDF's for every TLS
session (the session's event names the session, the read turns the
library's "want read" into the server's "timed out"; every other result
goes through as it is). One rule on both servers since: a client that is
slow is waited for, one that is silent in an upload for 30 s. The IDF's
read also posted an event for every read to the default event loop
(`HTTPS_SERVER_EVENT_ON_DATA`), which nothing in this firmware listens to;
the manager's read posts none. Bench: `.\test.ps1 https`, T1 and T3 (30 s
of silence over https), T5 (a pause of 12 s in the middle of a file
arrives whole on both servers) and T6 (a request whose head stops in the
middle is answered 408 after 5 s on both). T6 was not seen red on the
unit: it was written after the fix, and what it replaces (the connection
closed without an answer) is read from the IDF's code.

The HTTPS server's task is named `httpd_tls` (the IDF names both `httpd`; a
task list, a stack report and a crash note must tell them apart), runs on
core 1 like the other, on a 16 KB stack in external RAM. Measured
2026-12-05 after the bench's load, with the handlers that go deepest asked
over https: 3.9 KB used.

**Limits.** 4 TLS sessions at once (`TLS_SESSIONS`); a fifth is taken in
and the session used longest ago ends (a browser opens up to six and copes
with it). A client that connects and says nothing is closed after the
handshake limit (`TLS_HANDSHAKE_MS`, 8 s), and for that long no other
client gets a handshake on port 443. The bench measures 10.0 s to the
close: the IDF looks at the clock only when a read of the socket comes
back, and a read on a silent socket comes back after the server's receive
timeout of 5 s, so the limit is met at the second one. TLS
1.3 and 1.2 as the build's crypto library offers them (TLS 1.3 with
`TLS_AES_256_GCM_SHA384` seen on the bench).

**What a request in clear gets** (the setting `plain_http`):

| Where it comes from | `serve` (the default) | `redirect` |
|---|---|---|
| the unit itself, its own access point, the USB link (`net_origin`) | answered | answered |
| anywhere else: the home network, an uplink, the VPN | answered | `307 Temporary Redirect` with `Location: https://<the request's Host><its path and query>` |

- The redirect is decided BEFORE anything of the request is judged: no
  password prompt, no count of a wrong password, no body read as a request.
- `307` keeps the method and the body, and a browser does not remember it:
  `serve` works again the moment the owner sets it.
- The address comes from the request's `Host` header with its port dropped
  (and `:<port>` added if HTTPS is ever moved off 443). Without a `Host`
  header, or with one that is no host, the answer is `403` with
  `{"error":"this network is served over https only"}`.
- A WebSocket handshake in clear is sent on the same way and is no
  WebSocket.
- **The unit's own access point is always answered in clear.** It is the
  way back in when a certificate went wrong, and a phone in a setup never
  meets a certificate warning there. HTTPS answers on the access point too
  (its address is a name of the certificate).
- With `https` off, or when the HTTPS server did not start, nothing is
  redirected.

**Logins.** A login over https sets the cookie `wican_session_tls` with
`Secure` (beside `HttpOnly` and `SameSite=Strict`); a login in clear sets
`wican_session` as before. The two names keep a page in clear from holding,
or replacing, the cookie of the encrypted page.

**The state** is part of `GET /api/auth/state` (readable without a login):
`"https":{"enabled","running","port","secure","plain_http","fingerprint","not_after"}`.
`secure` says how this very request arrived. The console command `http
auth` prints the same, with the sessions opened and ended and the
handshakes that did not end since the start.

**WebSocket sessions over https.** A frame for a WebSocket client is
written by `websocket_manager` from a task of its own. A TLS session is not
made for two tasks, so for a client of the HTTPS server that write happens
on the HTTPS server's own task: `http_server_manager_session_write(fd,
data, len)` (ONLY there, through `httpd_queue_work` with
`http_server_manager_secure_handle()`). It never waits: it writes one TLS
record of at most 2,048 bytes when the socket has room for the whole of it,
and says "not now" (0) otherwise, so a record is never left half sent.
`http_server_manager_fd_is_secure(fd)` and
`http_server_manager_server_of(fd)` tell any task which server a session
belongs to.

**Which sessions are WebSockets** is kept by this component since
2026-12-05 (`hsm_ws_session_note()` when a handshake's gates pass,
forgotten when the session ends). The gates do not judge a frame: it has no
HTTP headers. Until that day they asked the IDF's server whether a session
is a WebSocket, and the IDF says "no" from the moment a close frame arrives
or a read fails, BEFORE the handler is called for it. So with a password
set, a session's last frame was taken for a request without a password and
the unit wrote `HTTP/1.1 401` into the stream where the client waits for
the answer to its close frame. Present since the fix of 2026-11-18, in
clear and over https alike; found by the `https` bench (an E line of the
TLS write behind the IDF's "Failed to read header byte"), checked by the
`httpauth` stage (W3) and the `https` stage (W2).

**Lines of the IDF that are a client's doing are left out of the log.** A
browser that shows its certificate warning breaks the handshake off, and so
does every scanner; a tab closed in the middle of a page resets its
connection. The IDF's stacks write E lines for both, and the unit's E count
is the net for its own faults. Nine texts are named to `log_manager_mute()`
for the `httpd_tls` task ONLY (the same line of `esp-tls` on another task
is one of the unit's own connections and stays):

| Tag | Text | When |
|---|---|---|
| `esp-tls-mbedtls` | `mbedtls_ssl_handshake returned` | a handshake broken off |
| `esp_https_server` | `esp_tls_create_server_session failed` | the same |
| `httpd` | `session creation failed` | the same |
| `httpd` | `error accepting new connection` | the same (a W line) |
| `esp-tls-mbedtls` | `read error :-0x0050` | the client reset the connection (`MBEDTLS_ERR_NET_CONN_RESET`: the socket said "reset by peer" or "broken pipe"; the server in clear reports the same event at W) |
| `esp-tls-mbedtls` | `write error :-0x0050` | the same, met by a write |
| `esp-tls-mbedtls` | `read error :-0x004C` | the network took the connection away under a session (`MBEDTLS_ERR_NET_RECV_FAILED`: the socket said "connection aborted"): the unit's own planned restart while a browser or Home Assistant still holds sessions, a link that dropped, a client that left without a word; the server in clear reports the same read at W (`httpd_txrx`, `error in recv : 113`) |
| `esp-tls-mbedtls` | `write error :-0x004E` | the same, met by a write (`MBEDTLS_ERR_NET_SEND_FAILED`) |
| `httpd` | `error in accept (128)` | a client that waited to be taken in was gone before the server took it (not connected); the W line that follows it is the fourth row |

What is left out is counted: `health.log_muted` of `GET /api/status`. The
component says in its own words, once in a boot, that a client broke a
handshake off (an I line), and counts them (`http auth`). All nine were seen
on the bench before they were named. The last three since 2026-12-06: a
unit that restarts as planned takes its Wi-Fi down under whatever sessions
are open, and wrote one E line for each (found by the Home Assistant
stages, whose integration keeps sessions open: three or four lines at every
restart). They are written in the unit's last 50 ms, so the unit's own
count never showed them and its log ring does not outlive the restart: the
`https` stage (X1, Z3) and the `hatls` stage (p8) read the capture of the
serial console for them. Only the exact error numbers are named: a read or
a write that fails for another reason stays an E line.

**Build options** the product sets for it (`sdkconfig.defaults`):
`CONFIG_MBEDTLS_X509_CREATE_C` and `CONFIG_MBEDTLS_X509_CRT_WRITE_C` (the
unit writes a certificate), `CONFIG_LWIP_MAX_SOCKETS` 24 (the listener, the
control socket and four sessions on top of what every server had), and
`CONFIG_MBEDTLS_THREADING_C` with `CONFIG_MBEDTLS_THREADING_PTHREAD`: with
ESP-IDF 6 the crypto library keeps one table of keys for every task and
guards it with locks that exist only with this option, so without it the
HTTPS server's handshake and an outgoing one (MQTT, a Home Assistant push,
the update check) at the same moment write that table unguarded. The IDF's
own default is on; this product had it off.

**What it costs** (measured 2026-12-05 on the WiCAN PRO): the server up
and idle 1.4 KB of internal RAM and 21 KB of external RAM (one build, 75 s
after the start, with the setting on, off and on again); one TLS session
0.74 KB internal and 28 KB external, given back when it ends; a handshake
0.42 s (median of 30); a request on an open session 70 ms (median of 60);
the firmware image (4.5 MB) through TLS in 48 s, against 46 s in clear.
Against the build before HTTPS the lowest free RAM of the `stackaudit`
stage moved by 2 KB (internal) and 284 KB (external). Most of the external
part is not this component's: `websocket_manager` keeps a pool for clients
over https, 256 KB of external `.bss`, which is there with `https` off too
(its README, "Clients over https").

**What it does not do.** It does not make the certificate one a browser
trusts by itself (that needs a name on the public internet and a
certificate authority). It does not record a new certificate in the
security log. It does not encrypt the key at rest. The servers without a
password (`socket_manager`, the log tail) are not its subject: they are
limited to the local links by `net_origin`.

Tests: host, `test_tls.c` (6 cases: when a request in clear is sent on, the
address from the `Host` header and what is no host, the fingerprint as
people compare it, an address among the names, the names a certificate may
hold). Bench, in the firmware repo: `.\test.ps1 https` (76 checks: the
handshake and the certificate as OpenSSL reads it, the routes and the page
over https, sessions and load, broken handshakes and resets, WebSocket over
wss, RAM and stacks, the firmware image refused and installed through TLS,
the redirect, the own access point, the login cookie,
the log's lines over wss and a client that stops reading) and the page's
side without a unit (`node tools\webui_preview\probe_https.mjs`).
