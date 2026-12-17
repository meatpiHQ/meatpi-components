# ha_webhooks

## Summary

The Home Assistant integration (v6 port of the legacy `ha_webhooks` +
autopid webhook poster). Owns the HA telemetry link in both directions:

- **inbound** `/api/webhook`: the HA HACS integration auto-registers its
  webhook URL (discovery push), applied live;
- **outbound** a poster task that, every `interval_s` while enabled +
  network up, POSTs `{status, autopid_data, config, gps}` to the URL(s)
  with failover. autopid may be OFF: `autopid_data` is then simply omitted
  (a status-only push is a valid contract push).

Feature component. Consumes `http_server_manager` (the route),
`http_client_manager` (outbound POST + TLS), `cert_manager` (private-CA
sets), `autopid` (`autopid_snapshot` + `autopid_config_json_dup`),
`dev_status_manager` (the status section + `device_id`),
`battery_monitor` (`batt_voltage`), `wifi_manager` (`sta_ip`),
`sleep_manager` (`sleep_mode`),
`vpn_manager` (`vpn_status`/`vpn_ip`) and `mdns_manager` (the `mdns`
configuration URL). Config lives in
`settings_manager` (`"ha_webhooks"`); the URL push is a documented live
exception to reboot-to-apply.

**This is the cross-product MeatPi↔HA contract** (device-contract v2,
see `device-contract/` and the payload reference in `HTTP_API.md`):
identical on every product built from the V6 core.

## Design notes

- **PSRAM-safe poster (§2 corollary).** The poster runs on a PSRAM stack,
  so every payload source must be RAM: `autopid_snapshot` (RAM cache),
  `autopid_config_json_dup` (a NEW PSRAM cache of `config.json`, the
  poster must NOT read flash), `dev_status_manager` getters. Stats are a
  cache-only write (no flash) via a mutex-guarded status struct.
- **Payload contract.** Byte-verified against the live HACS integration
  (`coordinator.py handle_webhook_data`); contract-v2 shape 2026-07-11:
  `{schema:1, status, autopid_data, config}` with
  `status.device_id/fw_version/hw_version` GUARANTEED every push (diff
  mode overlays them back after the diff: HA's identity check + update
  entity read them). `status` also carries `device_type`, `mdns`,
  `wifi_mode`, `ble_status`, `batt_voltage`, (while the station holds an
  address) **`sta_ip`** (2026-10-11, issue #977: the integration's station
  IP diagnostic sensor and the device card's `configuration_url` read it;
  the legacy `/check_status` had it for the polling integration, no
  webhook push ever did), `vpn_status` (always: `disabled | waiting |
  paused | connecting | connected`, vpn_manager's own words since issue
  #985) and, while the tunnel is up, `vpn_ip` (HA's away-from-home
  backup endpoint). Since 2026-11-15 it carries the four keys of the
  integration catalog's diagnostic sensors, which no firmware had sent:
  `sleep_mode` (`on`/`off`), `can_protocol` (the vehicle protocol in
  effect in words, `Automatic` while the chip's search picks),
  `ecu_pids_num` (PID rows loaded) and `loop_status` (`Running` |
  `Paused` | `Stopped`); the stage `pushreply` (leg a8) compares them
  with the device's own routes. Since 2026-12-01 (Ali: Home Assistant
  should know that the device is going to sleep) it carries five keys
  about sleep, always all five: `sleep_state` (`awake` | `sleeping`),
  `sleep_cause` (`none`, `delay`, `critical`, `request`, `guard`,
  `test`), `sleep_in_s`, `keep_awake_s` and `wake_after_s`, read from
  `sleep_manager_status()`. Since 2026-12-10 five more from the same call,
  always all five (sleep_manager's README, "The short wake and the battery
  alerts"): `short_wake` (the unit is up only to send and sleeps again
  within seconds: an integration does not treat this push as "the car is
  back"; in every push, like `sleep_state`, so that a lost push cannot
  leave Home Assistant with the old word), `battery_low` (the low-battery warning stands), `battery_protect`
  (the battery protection acted and the battery has not been back at the
  wake voltage), `battery_protect_v` and `battery_protect_time` (the reading
  and the epoch time of the last time it acted, 0 = never). Two more ride
  with them: `battery_low_last_v` and `battery_low_last_time` (the reading
  and the epoch time of the last low-battery warning, 0 = never; they stay
  after the battery is back, so a warning that reaches Home Assistant late,
  with `battery_low` false again, is still seen there). Three calls for
  the firmware's alert hook came with them: `ha_webhooks_active()`
  (pushes are enabled and a URL is set), `ha_webhooks_push_soon()` (the
  poster's next pass pushes whatever the interval says, without waiting
  for it; the default interval of 60 s is longer than a short wake; it
  returns a ticket) and `ha_webhooks_pushed(ticket)` (true once Home
  Assistant took a push whose body was built AFTER that request: a push
  that was in flight when the caller asked, with the old values in it,
  does not count). Three atomic counters in `ha_webhooks_flush.c` (asked,
  built, taken), any task. And **`ha_webhooks_flush(timeout_ms)`** asks
  the poster for one push now, whatever the interval says, and waits for
  it (two semaphores, no task notification: the poster waits on other
  things in the middle of a push; `ha_webhooks_flush.c`). The firmware's
  sleep preparation calls it first with `HA_WEBHOOKS_FLUSH_MS` (7 s), so
  the last push says `sleep_state: sleeping` with the cause and the wake
  time. A Home Assistant that answers takes tens of ms of that wait. One
  that answers late or not at all is nothing unusual (the car is away from
  home, the address a LAN one), and a request the radios go down under
  ends in IDF's own E line (`transport_base: tcp_read error`). So the push
  that was asked for gets what is left of the caller's wait, 6 s at most,
  and ends by itself with the W line of any push that gets no answer; an
  address is not tried with less than 300 ms left, and the 7 s outlast one
  push that was already on its way. Nothing is waited for with no webhook
  set, and nothing with no network. The stage `sleepapi` reads that push
  on a receiver, and plays the late answer (leg H).
  Sections are diffed in `changed` mode and omitted when empty; a fresh
  registration forces a full **resync** so a new HA sees the complete
  state (since 2026-10-11 that full push also primes the diff caches,
  so the next push is a real diff; it used to go out whole once more,
  the sta_ip bench caught it). A push that Home Assistant did not take is
  followed by a whole one (2026-12-10): the diff caches are updated when a
  body is built, so until that day a value that changed in a push nobody
  took was not sent again before it changed once more. The diff compares a
  section's members
  with `settings_manager_json_equal()`, never with `cJSON_Compare()`
  (2026-12-03): the `config` section is the Automate config file as it
  is stored, a client's text with any key it likes, and the library's
  compare doubles its time with every level of nested objects
  (CVE-2026-67216; measured: a member of 18 levels cost the push task
  643 ms of CPU at every push where 42 ms is usual). The walk used now visits a
  member once; a member nested deeper than 12 levels counts as changed
  and goes out with every push. The firmware repo's stage `nesting`
  (legs H0 to H9) holds that on the unit. The builders live in
  `ha_webhooks_payload.c` (`hw_payload_build()`), the poster task,
  gzip and the failover in `ha_webhooks_post.c`. **`gps`** (2026-09-09): the contract §5.4 block
  `{latitude, longitude, accuracy, altitude, speed, heading, satellites}`
  from `usb_acm_cli_gps_get()` while a live fix exists: what HA's
  Location device_tracker reads (it never updated for WiCAN Pro before);
  sent whole on change, omitted without a fix.
- **No autopid gate (2026-09-08).** The poster used to skip every lap
  while `autopid.enabled` was false. A fresh device ships autopid OFF,
  so HA's discovery push got `201 Created` and then not one telemetry
  push ever left the device (`GET /api/webhook` stayed
  `status:"disabled"`, success/fail 0/0) - every entity in HA stayed
  "unavailable" with no error anywhere. The HA contract
  (`DEVICE_COMPATIBILITY_GUIDE.md` §4: "a push with only `status` is
  fine") and the integration's fixed sensors (battery voltage, WiFi
  mode, uptime, ECU online) need no vehicle data, so the poster now
  gates on enabled + network only; `autopid_data` is omitted until
  autopid produces values. Regression bench:
  `tools/testbench/ha/ha_webhook_gate_bench.py`.
- **Failover** across `url` + `url2` (PRO); first 2xx wins. An HTTP 403
  from HA (identity rejection) skips failover; 3 consecutive rejected
  cycles pause the poster (`status: "rejected"`) until the next
  registration, the contract's "stop; needs user attention" action.
- **Removed in Home Assistant** (2026-11-15): a `410 Gone` with
  `{"webhook": {"removed": true}}` clears the webhook, as `DELETE
  /api/webhook` does (`gone_process()` in `ha_webhooks_post.c`, the rule
  in `hw_gone_decide()`, pure). Home Assistant cannot call a car that is
  asleep or away when its entry is removed, and it answers a push to a
  webhook it does not know with 200: that car pushed for good and counted
  every push as delivered. The integration keeps the removed webhook
  answering 410 (the way Home Assistant's own mobile_app tells its apps).
  Only the marker counts (a bare 410 is some other server's: a failed
  push), only from a server the settings in a reply would be taken from,
  and never while the webhook is pinned on the device.
- **gzip** (setting, default off; either data mode): the push body is
  compressed via the **ROM miniz** deflate (`tdefl_*` are mask-ROM
  symbols: zero flash cost) with hand-rolled gzip framing (10 B header
  + raw deflate + CRC32/ISIZE; CRC = `mz_crc32` → `esp_rom_crc32_le`).
  The ~166 KB compressor state is a lazy one-time PSRAM alloc reused
  across posts (poster is the single caller). Compression failure falls
  back to the plain body: delivery beats savings. Off by default:
  HA integrations older than 2026-07-10 can't inflate. STACK LESSON
  (bench, 2026-07-11): ROM tdefl keeps several KB of Huffman/blocking
  locals on the CALLER's stack, the poster's stack overflowed on the first
  gzip push (clean canary panic) and was enlarged. The sizes written down
  then ("24 KB", "now 32 KB") were in words; `StackType_t` is one byte on
  xtensa, so they were 6 KB and 8 KB. Measured 2026-11-14 on that 8 KB
  stack, headroom left: a plain push 3.3 KB, an https push 3.1 KB, a push
  whose reply's settings are stored 2.6 KB. The stack is 16 KB since
  (PSRAM, cheap). Bench-measured ratio ~2.3-2.4× on small (0.6-1.6 KB)
  payloads; bigger autopid sets compress better.
- **TLS**: built-in bundle by default; `cert_set` for a private-cert HA;
  raw-IP HTTPS auto-skips CN (the chain is still verified;
  http_client_manager says so once a boot, in place of esp-tls's warning
  on every push: its README, TLS). The integration registers such a URL
  for a Home Assistant whose own web server has SSL on and no Local
  network URL (2026-11-14).
- **Active on (2026-11-08, Ali).** `networks` names the station networks
  the pushes go out on (`""` = every network, else names separated by
  commas); the poster asks `wifi_manager_sta_on_network()` before every
  attempt and waits while the station is on another network or on no WiFi
  at all, nothing counted as a failure, one I line per transition (`not on
  a selected network: pushes wait` / `on a selected network again`).
  `GET /api/webhook` and the `webhook` command show the list and whether
  the station is on one of its networks now; the UI's card has the
  dropdown with check boxes beside the other settings and its stats line
  reads `Waiting for <names>` while the pushes wait. The registration push
  keeps the stored list.
- **Settings in the reply to a push (2026-11-14).** Home Assistant can
  only register its webhook settings (the addresses, the post interval) by
  calling the device, and a car that is asleep at that moment, or on LTE
  without a VPN, cannot be called, although it reaches Home Assistant with
  every push. So the settings may come back in the reply: a `200` with
  `{"webhook": {...}}`, the registration's body plus a short revision
  (`rev`). The device stores the revision with the settings and reports it
  in every push (`status.webhook_rev`); Home Assistant repeats its settings
  until the device reports the revision it wants. No acknowledgement, no
  queue, a lost reply is made good by a later push. The rules, the wire
  format and the verdict words: `HTTP_API.md`, "Settings in the reply to a
  push". What matters in the code:
  - **One reader for both ways in.** `hw_reg_parse()` reads the body of
    `POST /api/webhook` and the reply's `webhook` object
    (`ha_webhooks_reg.c`, pure, host tested). With a `rev` every field has
    to be right; without one the older, forgiving rules hold and the device
    is left with no revision.
  - **From whom.** `hw_reply_trusted()`: https to a host name (chain and
    name verified), or a private address not reached through the station
    address of a network marked untrusted. https to an address by IP is
    NOT "verified": the name is not compared there, so it falls under the
    address rule. The two ends of the connection come from the socket
    (`http_client_manager`), the station's side from
    `wifi_manager_addr_on_untrusted_sta()`.
  - **The revision cannot lie.** It is stored beside a fingerprint of the
    four settings it names (`rev_sum`, FNV-1a over `enabled`, `url`, `url2`,
    `interval_s`); `hw_rev_reported()` gives `""` as soon as they differ.
    So a change through the web interface, a restored backup or a factory
    reset needs no hook: Home Assistant sees `""` and sends its settings
    again. Both keys live in the settings document, so settings and
    revision are one atomic write.
  - **The poster writes settings.** It runs on a PSRAM stack; the Settings
    Manager's storage goes through `flash_jobs`, which is what makes
    `hw_config_apply_live()` legal there. The reply path does not force a
    full snapshot (the same Home Assistant, the diff goes on), and it leaves
    a reply alone when the settings changed while the push was under way.
  - **Pinned means deaf.** With `manual_override` the pushes carry no
    `webhook_rev` (Home Assistant then sends nothing) and a reply's settings
    are refused, as a registration is.
- **Why a push failed (2026-11-22).** A unit whose pushes all failed said
  `status: failed` and `last_error: esp_err=ESP_ERR_HTTP_CONNECT`, whatever
  the cause; a field report of that day (a reverse proxy at home, Nabu Casa
  outside, the far end closing the TLS handshake: `-0x7280` in the device
  log only) took the log and two rounds of questions to read. The poster
  now keeps, per address that did not take the last push, a reason word, a
  code for support and the time (`hw_fail_note()`, `ha_webhooks_fail.c`):
  the transport's reason from `http_client_manager_fail_reason()`, `http`
  with the status for an answer that was not a 2xx, `no_reply` for a
  connection that gave no status line. They are the `failures` of
  `GET /api/webhook` (`HTTP_API.md` has the words), the `failed <n>:` lines
  of the `webhook` command, and the tail of the cycle's W line:
  `webhook POST failed: esp_err=ESP_ERR_HTTP_CONNECT (1 no_answer [esp-tls
  0x8004 errno 104], 2 tls_closed [tls -0x7280])`. No address in any of
  them: it carries the webhook id. `last_error` keeps its text (benches and
  people compare it). The list is the last cycle's: empty when the first
  address took the push, one entry with `status` `ok` when the failover
  delivered. The web interface's card says an entry in plain words, one
  line per address, while the status is `failed`, and keeps the
  explanation in a bubble (`PUSH_FAIL` in `web_ui_v2/web/index.html`).
- **Keep connection open (2026-12-16, GitHub issue 1042).** A webhook set to
  one second arrived every 2.9 s over https: every push opened a connection
  (about 1.9 s with the handshake), and the poster waited a whole second
  after it. With `keep_open` (a setting, ON by default) the connection stays
  open between two pushes while the interval is 60 s or less: measured on the
  bench unit a push every second now arrives every 1.000 s over https as over
  http. Whether the connection is still good, and the second try when it is
  not, is `http_client_manager`'s (its README, "A connection that stays
  open"). What is the poster's:
  - **One open at a time.** Each address has a slot (`ha_webhooks_conn.c`);
    after a push only the one that delivered stays open. With the first
    address not answering, every push still tries it first, as before.
  - **It closes when the pushes stop**: the webhook switched off, removed or
    paused, the network gone, the station on a network the pushes are not for,
    a push that failed, the sleep entry (after its last push, while the radios
    are still up).
  - **The period counts in milliseconds** from when a push was due
    (`ha_webhooks_pace.c`, pure), so what a push takes does not add up. Only
    after a push that went out on a connection already open (`info.lasting`):
    with the switch off, at a server that closes it before the next push, and
    after a failure or a push that had to open one it is as it was, whole
    seconds and a second's pause after the push. A push that comes late by
    half an interval or more starts a new count, so that no two go out on
    each other's heels. The wait and the question "is it due" share one
    interval, the one set now (`pace.interval_s`, every lap): with the last
    push's in the wait the task ran a lap every 20 ms for as long as a
    longer one lasted.
  - **A push may arrive twice** in one case: the server took it and closed
    without an answer. The integration takes the same values again.
  - A registration from Home Assistant leaves the switch as the user set it.
  `GET /api/webhook` carries `keep_open` and `connection`, the `webhook`
  command prints them. Bench: `.\test.ps1 keepopen`.
- **Not the generic path.** For routing individual PIDs to arbitrary
  endpoints, use `event_manager` rules (`autopid.param → http.post`). This
  component is the fixed, always-on HA telemetry channel: different shape,
  which is why it's a dedicated poster (isolated blocking I/O) rather than
  an event_manager action on the shared dispatcher.

## Testing

- `host_test/` (`.\test.ps1 host ha_webhooks`, 17 tests; the two of
  2026-11-15: what a 410 means, with and without the marker, pinned,
  untrusted, and what clearing the webhook leaves; the six of 2026-12-16 in
  `test_pace.c`: when the next push goes out, with and without a connection
  that stays open, and when the interval changes while one runs): the pure rules of
  `ha_webhooks_reg.c`. The revision's alphabet and length, the fingerprint
  (each of the four settings breaks it, the user's own settings do not),
  the registration object without a revision (the older rules and their
  400 texts) and with one (every field held), the trust rule's truth
  table, and the decision on a reply body: delivered, applied, same,
  pinned, untrusted, too long, not JSON, invalid.
- `tools/testbench/ha/push_reply_bench.py` (`.\test.ps1 pushreply`, prints
  `PUSH REPLY PASS`): settings in the reply to a push, on the device. A
  stand-in for Home Assistant on the Pi (plain http and https, a public
  address and an mDNS name for the run) answers the pushes the way each
  leg asks and notes the revision every push reports. Taken, the same
  again without a flash write, a 204, an empty 200, `{}`, not JSON, over
  2048 bytes, a bad field, a 503; the settings and their revision across a
  restart; a registration with a revision, with a bad field, without one;
  pinned; the interval changed through the settings route; and from whom:
  plain http to a private and to a public address, https by IP to both,
  https by name. `-Untrusted` adds the station's network marked untrusted
  (the DUT's USB-C on the PC). The record: `testing/pushreply.md` in the
  firmware repo.
- `tools/testbench/ha/push_fail_reason_bench.py` (`.\test.ps1 pushfail`,
  prints `PUSH FAIL REASON PASS`): why a push failed, on the device. One
  far end on the Pi per way a push can be turned away (a name that does not
  exist, a port nothing listens on, an address nobody has, a close after
  the hello, an alert, plain http behind an https address, a certificate
  under an unknown root, one for another name, a server that never answers,
  a 400, a 404, a 502); the reason word and the code of each on
  `GET /api/webhook`, in the cycle's W line; the failover delivering (one
  entry, status `ok`), both addresses failing (two entries, in order), and
  the unit's own page in Chrome saying both in plain words
  (`push_fail_page.mjs`). The record: `testing/pushfail.md` in the firmware
  repo. The words themselves over the mock: `probe_push_reason.mjs`
  (`testing/probe_push_reason.md`).
- `tools/testbench/ha/keep_open_bench.py` (`.\test.ps1 keepopen`, prints
  `KEEP OPEN PASS`): the connection that stays open, on the device. One far
  end on the Pi per way a server or the network can treat it: kept, chunked
  replies, closed when idle, `Connection: close`, a push taken and not
  answered, late answers, a connection the network forgets (`tc` drops its
  packets), nothing for 12 s, the failover, another address, a replaced CA, a
  network as slow as LTE (`tc` holds every packet for a second);
  two data destinations beside it with the internal memory; switched off as
  before. The record: `testing/keepopen.md` in the firmware repo.
- `tools/testbench/ha_webhook_bench.py` (live-suite stage `ha_webhook`): a
  mock HA receiver on the Pi → register via `POST /api/webhook` → assert
  `{status+device_id, autopid_data?, config}` telemetry, failover to
  `url2`, GET stats, DELETE.
- `tools/testbench/ha/ha_webhook_gate_bench.py` (`HA WEBHOOK GATE
  PASS`): the fresh-device regression - autopid DISABLED (settings
  PUT + submit), register a receiver, expect status-only pushes
  (`status.device_id` present, no `autopid_data`) and `status:"ok"`
  stats; restores autopid and clears the webhook. Receiver on any
  host both sides reach (`--serve` on the PC, or `--pi rpi001`).
- `tools/testbench/ha/ha_webhook_sta_ip_bench.py` (`HA WEBHOOK STA IP
  PASS`, issue #977): the station address in the push. Registers a
  receiver; the first push (the resync) must carry `status.sta_ip` equal
  to the address of `/api/wifi/status`, a later push in `changed` mode
  must not repeat it unchanged (in `full` mode it is there every time),
  no ha_webhooks E line in the log ring; puts the registration it found
  back (or DELETEs when there was none) and the interval through
  settings. Same receiver options as the gate bench.
- `tools/testbench/ha/ha_lte_push_bench.py` (`HA LTE PUSH PASS`, runs ON
  rpi001): the car-on-the-road leg - the DUT roams to the paired
  ESPNetLink AP (LTE + GPS), `--capture` asserts the `gps` block + the
  `gps_*` sensors in the pushes; the HA mode registers the PRO dual URLs
  and proves the HTTPS failover carries the pushes over LTE; `--dut-vpn`
  is the REAL test against a bench HA reached through the WiCAN's own
  WireGuard tunnel (`tools/testbench/vpn/wg_ha_route.sh`). 2026-09-09:
  capture PASS; VPN mode PASS - HA registered its tunnel URL, the DUT
  roamed to LTE and kept pushing through the tunnel, HA's Location
  tracker took the `gps` block (`Updated GPS location ... accuracy 3m`).
  The HTTPS leg reached an HA over LTE but the dev HA's Nabu Casa remote
  domain belongs to another instance (TESTING.md).
  Real HA end-to-end available on `rpi002` (`~/workspace/ha-wican`).

## Open items

- **URL ordering on the road (2026-09-09).** `post_failover` always
  tries `url` (HA's local http URL) first; over LTE that address is
  unroutable, so EVERY cycle spends ~6 s in a connect timeout and logs
  the IDF connect-failure E triplet (`esp-tls select() timeout` /
  `Failed to open a new connection` / `Connection failed, sock < 0`)
  before `url2` delivers. A car parked on LTE does this forever. Worth
  a small policy: after N consecutive connect failures on `url`, try
  `url2` first and re-probe `url` every few minutes (never drop it -
  driving home must switch back).

## Memory footprint

- **Task stack**: one, the poster (`ha_webhook`), 16 KB static in PSRAM
  (8 KB until 2026-11-14). Measured headroom on the 8 KB stack: 3.3 KB
  after plain pushes, 3.1 KB after https pushes, 2.6 KB after a push whose
  reply's settings were stored (the deepest path).
- **Static, PSRAM**: the live config and the stats (about 1.2 KB together;
  the stats hold the last push's two failure entries since 2026-11-22,
  100 bytes each, and a copy of them rides the poster's stack).
- **Heap, PSRAM**: the diff caches (the previous status, autopid, config
  and gps sections as text), the ROM deflate's state when gzip is on
  (about 166 KB, once), a push's body and its reply (at most 2 KB) while
  it is under way.
- **Internal RAM**: the task's TCB and the mutex; while a connection is kept
  open between two pushes 1.2 KB for https and 0.85 KB for http (measured
  2026-12-16; 36 KB of PSRAM with https), one at most.
- **Flash**: a registration or a reply that changes the settings writes
  the `ha_webhooks` settings document once; the same settings again are
  not written (the Settings Manager's dedup; the bench asserts it).

## HTTP API

See `HTTP_API.md` in this directory. Routes: `GET/POST/DELETE
/api/webhook`. Settings: `/api/settings/ha_webhooks` (version 2: `enabled`,
`url`, `url2`, `interval_s`, `data_mode`, `gzip`, `manual_override`,
`cert_set`, `networks`, `keep_open`, `rev`, `rev_sum`, `cli`). The two
addresses carry
the webhook id and are served as `""` by the settings route since
2026-12-03 (`HTTP_API.md`, "Settings"); `GET /api/webhook` still returns
them.
