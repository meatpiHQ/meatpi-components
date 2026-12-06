# api_http: the device HTTP API glue (Phase 7)

Implements the core components' `/api` routes on top of `http_server_manager`
per **`components/HTTP_API.md`** (conventions + route map) and the
per-component endpoint references. Core components never touch HTTP; this
glue depends **down** on them (Architecture §10). Feature components
(`wifi_manager`, …) register their own routes, not here.

## API

| Call | Behavior |
|---|---|
| `api_http_init()` | Registers all routes with http_server_manager (buffered until the server starts) + the log descriptor. Call after `http_server_manager_init()`. |
| `api_http_start()` / `api_http_stop()` | Lifecycle uniformity (§3); passive after init. `start()` refuses with `ESP_ERR_INVALID_STATE` if init never ran. |

## Routes implemented (authoritative detail lives next to each component)

- **`/api/settings*`** (`settings_manager/HTTP_API.md`): list, GET with
  the secrets hidden + `degraded` flag, full-replace PUT (a secret sent
  back as it was served = keep stored; validated; `changed` dedup), schema
  GET,
  `POST /api/settings/submit` → `{"reboot":bool}` then a ~1 s-deferred
  `restart_tracker_restart(CONFIG_APPLY, CONFIG_SERVER)` iff anything changed.
- **`/api/status`** (`dev_status_manager/HTTP_API.md`): every named bit,
  `network_connected`, uptime, version/partition, boot counters.
- **`/api/info`** (`dev_status_manager/HTTP_API.md`): device identity for
  the HA integration's control-API check (device-contract v2 ask #1),
  `device_type`/`model`/`hw_version`/`fw_version`/`device_id`/`mac`/
  `api_level`.
- **`/api/ota/upload` + `/api/ota/status`** (`ota_manager/HTTP_API.md`):
  multipart (`firmware`/`ota_file`) or raw-body upload → deferred reboot;
  plus the legacy alias `POST /upload/ota.bin` (the HA-integration
  migration bridge, same handler).
- **A client that stops in the middle of an upload** (2026-12-06): the body
  of `/api/ota/upload` and of `/api/fs/upload` is read in pieces, and a
  read that times out (5 s, the server's read timeout) is asked again while
  the client is only slow: six in a row, 30 s of silence, then the request
  is given up (400, the update session aborted, the file not kept) and the
  server closes the connection. One helper, `api_recv_body()`
  (`API_BODY_SILENT_READS`); `multipart_upload` has the same limit for a
  form. Until then a timed-out read was repeated without a limit, and one
  request holds the web server (both servers since HTTPS): a phone that
  left the Wi-Fi in the middle of a firmware upload held the unit's page
  and API for as long as its connection lived, 17 minutes on the bench of
  2026-12-05. Bench: `.\test.ps1 https`, legs T1 to T6.
  The same rule over https and in clear: the HTTPS server reports a
  timed-out read the way the server in clear does
  (`http_server_manager`'s README, "A read that timed out"; without that
  an upload over https was ended by a pause of 5 s). T5 holds it: a file
  whose sender pauses for 12 s arrives whole on both.
- **`/api/restart/history` + `POST /api/restart`**
  (`restart_tracker/HTTP_API.md`): forensics ring newest-first with
  `*_to_str` names; reboot responds `{"ok":true}` first, then
  `restart_tracker_restart(USER_REQUEST, WEB_UI, flags)`: never raw
  `esp_restart()`. The history also carries each record's crash note,
  `mode` and `settled`, the crash-loop `brake` and the stored crash
  `report` (2026-10-05).
- **`GET` / `DELETE /api/restart/report`** (same document, 2026-10-05):
  the crash report the tracker keeps in NVS, as `text/plain` for a user
  to send on (404 when there is none); DELETE forgets it. The one NVS
  erase runs on the httpd worker, whose stack is internal.
- **`/api/logs/*`** (`log_manager/HTTP_API.md`): chunked `text/plain` ring
  dump (PSRAM snapshot → internal-RAM chunk buffer per §9.4), ring clear,
  dropped/sink status, ephemeral level + sink toggles.
- **`/api/fs/*`** (`filesystem/HTTP_API.md`): read-only list/info; path
  validation is the component's own (400/404/503 mapping).

Registration order matters once: exact URIs (`/api/settings/submit`,
`/api/settings`) register before the `/api/settings/*` wildcards: the
wildcard matcher takes the first hit.

`GET /api/bridges` (2026-11-18): a running bridge carries `losses`, what
the endpoints at its two ends lost, by the names each endpoint reports
through bridge_manager (`bridge_manager_losses()`): `{"a":{"rx_drops":0},
"b":{"rx_drops":0,"tx_drops":0}}`. The handler knows no endpoint: a new
jack's counters appear without a change here. Since 2026-11-30 a row
also shows its `can_ids`, and a running bridge `held`, in the same shape:
what an end held back on purpose (`bridge_manager_held()`; the CAN bus end
of a row with a list reports `not_listed`). Reference:
`components/HTTP_API.md` §6e3 in the firmware repo.

## The factory reset route and its `full` (2026-12-04)

`POST /api/settings/factory_reset` with `{"confirm":"factory-reset"}` calls
the reset the composition root supplied (`api_http_set_factory_reset()`,
an `esp_err_t (*)(bool full)`), or wipes the settings partition when none
was supplied. The body's optional `full` is handed through as it is:

- absent or `false`: the plain reset, the answer `{"reboot":true,"full":false}`
- `true`: the full reset (the firmware's `main_factory_reset_full()`: the
  backup key goes too, and the next start removes the SD card's logs and
  backup copies), the answer `{"reboot":true,"full":true}`
- anything else (a number, a text, `null`): 400 `full is true or false`,
  nothing wiped. A wrong type is not read as "no": the owner who asked for
  the card to be erased must not get a reset that kept it
- `true` with no supplied reset: 400 `this firmware has no full reset`,
  nothing wiped (the component alone knows nothing of a card or a key)

What the full reset removes and when is the supplier's business, not this
component's; the route's row in the firmware's `components/HTTP_API.md`
says it for the WiCAN PRO. Proof: the firmware's stage `fullreset`.

## What goes to the security log (2026-12-04)

- `PUT /api/settings/<name>` that changed something: `settings` with the
  document's name and the sender's address. Never a value.
- `GET /api/settings/backup`: `backup_export` with `settings` (every stored
  secret leaves the device with that document). `POST /api/settings/backup`
  that was applied: `backup_restore` with `settings`.
- An upload (`/api/ota/upload`, `/upload/ota.bin`) hands the sender's
  address to the update session (`ota_manager_begin_from()`); the
  composition root files `firmware_installed` or `firmware_refused` with it
  when the session ends.
- The file routes, for a file in a folder of recorded data
  (`filesystem_api_recorded()`: `/sd/logs`), since 2026-12-05:
  `GET /api/fs/download` files `data_read` before the first byte goes out
  (a download that breaks off half way still handed data out),
  `DELETE /api/fs/file` that removed the file files `data_deleted`, and so
  does `POST /api/fs/upload` when it replaced a file that was there. The
  detail is the file's name without its folder. An upload of a new file, a
  listing and a file in any other folder file nothing.

## Reboot semantics

One shared deferred-reboot path (`api_schedule_reboot`): respond → ~1 s
flush delay (dedicated internal-stack task) → `restart_tracker_restart`.
First scheduled reboot wins; later requests are no-ops (the device is going
down anyway).

## Dependencies

`http_server_manager`, `settings_manager`, `dev_status_manager`,
`restart_tracker`, `log_manager`, `filesystem`: all private;
`espressif/cjson` (managed, private: the public header exposes only
`esp_err_t`). Init order: after `http_server_manager_init()`, before
`http_server_manager_start()` (later also works, routes install live).

## Memory footprint (estimated: measure before release)

| Where | What | ~Size |
|---|---|---|
| PSRAM `.bss` | ring-dump snapshot buffer | 20 KB |
| Internal `.bss` | fs wire chunk buffer (1 KB, the source of flash writes) + mutex/TCB | ~1 KB |
| PSRAM `.bss` | diag ring chunk (1 KB, lwIP copies into its own pbufs) and the `/api/faults` snapshot table (1.3 KB), both moved 2026-09-22 (`TASK_internal_ram.md`) | ~2.3 KB |
| Heap (transient) | PUT bodies (PSRAM, ≤8 KB), cJSON trees, reboot task stack (3 KB internal, one-shot) | request-scoped |

## Tests

- **Host (`host_test/`, 18 tests)**: the pure utility layer. The secrets
  of a settings answer and their way back on a PUT (`""` keeps stored, in
  rows by name or by index); since 2026-12-03 the keys hidden by component
  and name (`ble_manager.passkey`, `espnetlink.sim_pin`, `ha_webhooks.url`
  and `url2`: hidden in their own component only, the passkey as `null`,
  `null` back keeps the stored number while `0` is a new passkey, a key
  left out is not put back, a read followed by an untouched save gives the
  stored document); settings route parsing (name/schema/rejects),
  log-level mapping, the bridge of a jack.
- **Target (`test_apps/`)**: full composed stack on the lwIP loopback,
  TWO-PHASE (reboots once through the real submit path), see
  `test_apps/README.md`. **Green on hardware 2026-07-03.**
