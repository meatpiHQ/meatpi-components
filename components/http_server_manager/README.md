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
- `void http_server_manager_capacity(size_t *used, size_t *cap)`: occupancy of the route table (2026-10-03): routes registered so far, WebSocket channels included, and the table's size (`HSM_MAX_BUFFERED_URIS`, 144). Main prints it as `WICAN CAPS http_routes=113/144` and latches `registry_headroom` below 2 free; `/api/status` carries it in `health.caps.http_routes`. The table had overflowed three times (80, 96, 112) with the last registration refused each time; the third was found by this getter on its first boot, at 112 of 112.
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

None. (The generic `/settings/*` routes belong to the `settings_http` glue
component, not to this server, see ARCHITECTURE.md §9.)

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
| Route table `s_uris[160]`       | PSRAM `.bss`    | ~5 KB       | `EXT_RAM_BSS_ATTR` (153 in use, 2026-12-03); the table requests are matched against |
| Routes held by the server       | internal heap   | 192 B (measured) | the WebSocket routes and one wildcard: a 32 B record and the path each. 8,564 B while the server held all 153 routes (until 2026-12-03) |
| Asset table ptrs `s_tables[16]` | PSRAM `.bss`    | 128 B       | `EXT_RAM_BSS_ATTR`             |
| Audit rows `s_rows[161]`        | PSRAM `.bss`    | ~2.6 KB     | `EXT_RAM_BSS_ATTR`, the per-route flash counters |
| App tokens `s_store`, `s_undo`  | PSRAM `.bss`    | 600 B + 576 B | `EXT_RAM_BSS_ATTR`: the record as it is in NVS, and its copy for a save that fails (2026-11-29) |
| App tokens: uses, the lock      | internal `.bss` | about 120 B | the counters and the mutex (`// internal: FreeRTOS object`) |
| Chunk buffer (per active file)  | internal heap   | 4 KB transient | `// internal: DMA / cache-off during FS read` |
| httpd stack                     | PSRAM heap (`task_caps`) | 12 KB | 8 KB internal with the option off |
| httpd control, TCB              | internal heap   | about 1 KB  | owned by IDF httpd             |

Without PSRAM (`CONFIG_SPIRAM` off) `EXT_RAM_BSS_ATTR` is empty and the
registries (~1.6 KB) land in internal `.bss`: correct fallback, not a bug.

Measure: `idf.py size-components`; internal-heap delta around a large file GET.

## Testing

- **Host (linux target):** `host_test/`, Unity suite for the pure logic (38
  cases): the asset match (normalization with query/fragment strip,
  root→index, traversal + overlong rejection; exact/prefix resolution, table
  precedence, remainder joining, MIME inference), the admin password, the
  flash audit, the app tokens, and the route matching (11 cases: the path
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
  httpauth` (the gates and the app tokens).

## Files

| File                              | Responsibility                            | Host-testable |
|-----------------------------------|-------------------------------------------|:-------------:|
| `http_server_manager.c`           | lifecycle, registries, the gate trampoline, the dispatcher |  |
| `http_server_manager_route.c`     | route matching: the request's path, the route that answers, a route that could never be reached | ✓ |
| `http_server_manager_match.c`     | asset URI normalize, table resolve, MIME  |       ✓       |
| `http_server_manager_serve.c`     | embedded/FS serving, fetch-on-miss, ETag  |               |
| `http_server_manager_auth.c`      | the admin password: the secrets a request presents | ✓      |
| `http_server_manager_token_core.c`| app tokens: form, names, the table        |       ✓       |
| `http_server_manager_token.c`     | app tokens: the NVS record, the gate's judge, the routes |  |
| `include/http_server_manager.h`   | public API + `http_asset_t`               |               |
| `http_server_manager_private.h`   | internal shared declarations              |               |

## Admin password (2026-07-19)

The basic-password successor to the parked pairing-token design (Ali:
"just a basic password for now"). Settings `http_server_manager` v1:
`auth_enabled` (default **false**, open device, the historic behavior)
+ `auth_password` (4..64 chars required to enable; `_password` suffix →
api_http redaction: GET returns `""`, `""` on PUT keeps the stored
secret). Reboot-to-apply.

When enabled, EVERY inbound request (all routes, the UI catch-all, and
WS pre-handshakes) must present the password at the same trampoline
choke point as the network-trust gate (trust 403 wins first, then
password 401). The frames of a WebSocket session that passed its
handshake are not checked again (2026-11-18): a frame has no headers, and
until then every data frame of an open session was answered with an HTTP
401 written into the WebSocket stream, so no WebSocket channel worked
with the password on. Bench: `.\test.ps1 httpauth` in the firmware repo.

- `Authorization: Basic base64(any:password)`, any username; a stock
  browser needs ZERO UI code (401 + `WWW-Authenticate: Basic
  realm="WiCAN"` → native prompt, credentials cached for every request
  incl. the WS upgrade GET);
- `Authorization: Bearer <password>`, tools/integrations;
- Cookie `wican_auth=<password>`: fallback for clients that can't set
  headers.

The check (`hsm_auth_check`, `http_server_manager_auth.c`) is PURE and
host-tested (6 cases: Basic any-user, Bearer, cookie incl. substring
names, garbage base64, fail-closed, open-when-unset); the comparison is
flat (no early-out). Oversized Authorization/Cookie headers fail closed.
SAFE MODE's server is separate and never gated: physical-presence
recovery always works. Bench-verified live 2026-07-19: 401+challenge
bare, 200 via all three carriers, 401 wrong password, UI gated,
redaction intact, disable restores open.

## App tokens (2026-11-29, GitHub issue #1106)

With the admin password on, an app that talks to the device (the Home
Assistant integration first) had two choices: keep the user's password, or
not reach the device at all. An app token is the third: the app is given
the password once, asks the device for a secret of its own and keeps that.
The password never has to be stored outside the device, an app can be
signed out without changing the password, and a new password signs every
app out.

- **A token** is `wct_` and 32 lowercase hex digits (128 random bits from
  `esp_fill_random`). It is accepted wherever the password is: `Bearer`,
  the password part of `Basic`, the `wican_auth` cookie, a WebSocket
  handshake. It opens what the password opens, with one exception: it
  cannot create tokens, and it can revoke only itself.
- **The device keeps the SHA-256 of a token, never the token**, under the
  name the app gave it: `HSM_TOKEN_MAX` = 8 names of 31 printable
  characters. A secret that does not look like a token is not hashed, so
  a wrong password costs what it cost before.
- **The record is in NVS** (namespace `hsm_auth`, key `tokens`, 600 B),
  not in the settings: a token is made at run time and must hold at once,
  and a settings group is replaced whole by the page's Submit. It is read
  at the boot apply and written only when a token is made or revoked, both
  through `flash_jobs_run()`.
- **A change of the admin password revokes every token.** The record
  carries a tag of the password its tokens were made under; a boot that
  finds another password (a changed one, or none after a factory reset)
  drops them all and says so in one W line. Switching the password off and
  on again with the same password keeps them.

Routes (the component's own, registered at init; `components/HTTP_API.md`
has the rows):

| Route | Who may | Answer |
|---|---|---|
| `POST /api/auth/token` `{"name":"..."}` | the admin password itself | 200 `{"name","token"}`, the only time the token is shown; the same name again replaces its token. 400 a name that is none, 403 asked with a token, 409 the admin password is off, 507 eight other names hold the table |
| `GET /api/auth/tokens` | any request that passes the gate | `{"auth_enabled","cap":8,"tokens":[{"name","created","uses"}]}`: `created` in epoch seconds by the device's clock, `uses` the requests the gate let pass on that token since boot. No secret |
| `DELETE /api/auth/token?name=<name>` | the admin password, or the token of that name | 200 `{"ok":true}`, 404 no such name, 403 a token asking for another name |

Console: `http tokens` lists the names (read-only, like the rest of the
`http` command). The web page lists them under All Settings > Web server,
each with a Revoke button (`web_ui_v2`'s README, "App tokens under the
admin password").

The pure part (`http_server_manager_token_core.c`: the token's form, the
name rule, the table by name and by hash, the query value's decoding) and
the scan that hands every presented secret to a judge (`hsm_auth_scan`)
are host-tested (6 cases). Bench, in the firmware repo: the T legs of
`.\test.ps1 httpauth` (the routes), and `.\test.ps1 hapassword` (a real
Home Assistant with the integration: the password asked once, the token
kept, the history catch-up, a revoked token, the removal).

What a token does not do: it does not narrow what its holder may do (the
integration updates the firmware, and whoever may do that may do
anything), and it does not protect the link (the device speaks plain
http, as the password does).
