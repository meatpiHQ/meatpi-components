# mqtt_manager: the MQTT client owner (feature)

Owns THE one MQTT client (esp-mqtt): broker connection, reconnect, TLS,
and the device's status contract. Components don't create clients: they
publish through this one and register topic-filter HANDLERS into it
(ownership inversion). `autopid`, CAN↔MQTT bridging, and event alerts
(battery/IMU → MQTT) all build on this surface later.

**IDF v6 note**: esp-mqtt was un-bundled (like cJSON), it comes from the
registry as the `espressif/mqtt` managed component (`idf_component.yml`).

## Preserved legacy on-wire contract (live-verified 2026-07-04)

- Status topic `<prefix>/status`: retained `{"status": "online"}` on
  connect, retained LWT `{"status": "offline"}`, byte-identical payloads
  (existing dashboards keep working; the host suite pins the bytes). Full
  cycle verified against mosquitto on rpi001: online → device reboot →
  broker publishes offline (LWT) → online.
- Since 2026-11-30 the device says `offline` itself, retained, before it
  ends a session on purpose (the sleep entry, a planned restart): the
  will alone never came there ("The status topic when the device ends
  the session itself" below).
- Default prefix `wican/<device_id>`, default client id
  `wican_<device_id>`; keepalive 30 s; auto-reconnect 5 s.

## API

| Call | Behavior |
|---|---|
| `mqtt_manager_init()` | Settings + log descriptors. No network. |
| `mqtt_manager_start()` | Builds the client; the link task (`mqtt_link`, the former starter's PSRAM stack) starts it when the uplink named by `connect_on` is up and stops it when that uplink goes, driven by `dev_status_manager_subscribe_changes()` (esp-mqtt owns the reconnects in between). No-op when disabled. |
| `mqtt_manager_stop()` | With a session up: a retained `offline` on the status topic first (QoS 1, up to 2 s for the broker's acknowledgement, since 2026-11-30), then disconnect + clear the bit. What the sleep entry runs (main's prepare callback), and the pre-restart hook while a session is up (2026-10-27, below). Blocks its caller for that long; never from the MQTT task. |
| `mqtt_manager_connected()` | Broker session up (mirrors `DEV_STATUS_BIT_MQTT_CONNECTED`). |
| `mqtt_manager_enabled()` | 2026-12-10: MQTT is switched on in the settings, connected or not. The firmware's battery alert asks it before it wakes a sleeping unit to send. |
| `mqtt_manager_topic_prefix()` | The resolved prefix: consumers build topics on it. |
| `mqtt_manager_publish(topic, data, len, qos, retain)` | DIRECT path: thread-safe, but the socket write runs in YOUR context. Occasional messages only. |
| `mqtt_manager_publish_async(topic, data, len, qos, retain)` | HOT path: one copy into a bounded 32 KB PSRAM ring, returns immediately, **never blocks, never touches the network in your context**; the publisher task drains it. Full/offline → drop-and-count. |
| `mqtt_manager_stats(*out)` | published / dropped_full / dropped_offline. |
| `mqtt_manager_register_handler(filter, cb, arg)` | Topic-FILTER subscription (`+`/`#`, MQTT-spec matching incl. the `$`-topic rule: pure matcher, host-tested). Subscribed on every (re)connect; immediate when already connected. ≤8, lifetime registrations. |

Handler context: the esp-mqtt event task, keep callbacks SHORT, copy out
(queue to your own task). Payloads over the 4 KB RX buffer arrive
fragmented and are dropped+counted in v1.

## High-rate producers (the CAN→MQTT design)

The division of labor, learned from the legacy firmware:

1. **Batch upstream.** The per-PUBLISH cost (topic + TCP write + broker
   round-trip), not bytes, limits message rate: a CAN stream must
   coalesce many frames into ONE payload (the legacy JSON-array format:
   `{"bus","type","ts","frame":[…]}`) before publishing. That's the
   producer's/translator's job; this component moves opaque payloads.
2. **Use `publish_async`.** The ring absorbs broker/TCP hiccups (32 KB ≈
   dozens of batched messages); the producer never stalls: a CAN RX
   task keeps its deadline no matter what the network does.
3. **Watch `mqtt_manager_stats`.** Rising `dropped_full` means the link
   can't carry the offered rate: batch bigger or send less, don't grow
   the ring.

Live-verified end to end (2026-07-04): imu/battery events → main's
events glue → `publish_async` → mosquitto
(`{"event":"battery_below","voltage":11.51,"ts":"…"}` on
`<prefix>/events`).

## Settings (`"mqtt_manager"`, version 2, field table)

`enabled` (false) · `url` (`mqtt://host[:port]` or `mqtts://…`, validated)
· `username` · `broker_password` (the `_password` suffix auto-redacts it
in settings GETs) · `client_id` ("" = derived) · `topic_prefix` ("" =
derived) · `cert_set` ("" = none; a cert_manager set name: its CA
verifies the broker, and client cert+key when present = **mutual TLS**;
live-verified against the bench TLS broker) · `ca_file` ("" = built-in
certificate bundle; a raw PEM path: `cert_set` wins over it) ·
`keepalive_s` (5..600, 30) · `connect_on` (v2, 2026-10-01: `wifi` |
`any`, fresh default `wifi`). TLS priority: `cert_set` > `ca_file` >
bundle. The next one in the row is used when a set is missing or holds no
CA, or when the CA file does not load. A set's CA or a CA file that is
there and does not parse as a certificate refuses the broker (2026-12-08:
`W cert_manager: ... refused until it can be read`, then `W the broker's
certificate is not signed by a CA the unit trusts for the broker`); the
bundle never takes its place. The broker's refusal is named under the
built-in bundle as well (a broker under a root the bundle does not hold
ends the handshake with `-0x3000`, not `-0x2700`).

### The client follows the uplink (v2, 2026-10-01)

The v1 starter waited once for `DEV_STATUS_NETWORK_CONNECTED` and then
left esp-mqtt to its own reconnects, so a device whose station had left
the network (or parked on the dongle's AP, where a LAN broker is
unreachable) printed one library E line per retry for as long as it
stayed away (Quick Setup bench, 2026-10-01). Now a link task starts the
client when the uplink named by `connect_on` is up and STOPS it when the
uplink goes: `wifi` follows `DEV_STATUS_BIT_STA_CONNECTED` only (a broker
on the home network, Ali's default for new devices), `any` follows the
STA or USB-Ethernet bit (the v1 behaviour; `on_migrate` writes it into
documents older than v2 so nothing changes for existing devices). The
task is woken by `dev_status_manager_subscribe_changes()` and polls every
5 s as a safety net; the policy itself is the pure `mm_link_wanted()` in
the private header (host test `test_link_wanted_policy`). While the
uplink is up but the broker refuses, the manager logs ONE W per outage
(`broker unreachable (<url>, errno N)`) and esp-mqtt retries every 5 s.
When it is the broker's CERTIFICATE that was refused, that line says which
"no" it was (2026-12-08): `the broker's certificate has expired (<url>):
retrying every 5 s while the uplink is up`, or `is not valid yet by the
unit's clock`, `is for another name than the one in the address`, `is not
signed by a CA the unit trusts for the broker`, `was not accepted`.
The library still prints its own `mqtt_client` E line per failed attempt
(an ERROR cannot be demoted by tag level); benches whitelist those the
way they whitelist esp-tls / HTTP_CLIENT connect failures.

### Quiet planned restarts (2026-10-27)

A planned restart (`restart_tracker_restart()`: a settings submit, the
Quick Setup's Finish, `/api/restart`, an OTA apply) ends in `esp_restart()`,
whose shutdown handlers stop the WiFi stack while the broker socket is
still open: esp-mqtt's task then reads an aborted socket and prints two E
lines (`transport_read() error: errno=113`, `mqtt_message_receive()
returned -2`) that every bench had to whitelist, and the broker saw a
session drop instead of an end. The manager now registers a pre-restart
hook (`restart_tracker_add_pre_restart_hook()`, one of the table's four
slots) that runs `mqtt_manager_stop()` while a session is up: the
DISCONNECT packet goes out, the socket closes, the task ends (under half a
second: it sits in a 500 ms poll read), then the restart proceeds, with one
I line `stopped before the restart`. The hook skips an outage (a stop
there would wait on the library's reconnect timer) and a restart asked
from the client's own task (the library refuses that with an E line of its
own). Proof: `tools/testbench/system/restart_mqtt_quiet_bench.py`.

### The status topic when the device ends the session itself (2026-11-30)

GitHub issue 1111 (6.0.0-beta.16): "The mqtt status is always online, even
when the device goes to sleep". A broker publishes a last will only for a
session that DIED. A session the client ends with a DISCONNECT packet has
its will thrown away (MQTT 3.1.1, 3.14.4), and `esp_mqtt_client_stop()`
sends that packet. `mqtt_manager_stop()` runs in the sleep entry's
teardown (main's prepare callback), so the retained `online` stood for as
long as the device slept; the pre-restart hook above did the same to every
planned restart since 2026-10-27. The 4.x firmware never said DISCONNECT:
WiFi went down under its client and the broker published the will 1.5
keepalives later.

On the bench with the released 6.0.0-beta.16 image: the unit asleep at
4.5 mA, the topic still `online` 75 s after the entry (the will's time is
45 s), and mosquitto's own log line for the entry `Client wican_<id>
disconnected.`, its word for a DISCONNECT packet.

Now `mqtt_manager_stop()` says the will's own words itself before it stops
a connected client (`mm_status_offline()`, `mqtt_manager_status.c`): a
retained `{"status": "offline"}` at QoS 1, then a wait of at most 2 s for
the broker's PUBACK of that message, then the stop as before. The wait is
what proves the broker has it: the DISCONNECT and the socket's close follow
at once, and at a planned restart WiFi goes down a moment later. The
MQTT task hands every PUBACK's message id to the waiter through an
8-entry queue (so the waiter needs no id before the publish has returned
one); the rule for one such word is the pure `mm_bye_step()` (host test
`test_bye_waits_for_its_own_ack`). Four ends, one line each:

- acknowledged: I `status offline (acknowledged by the broker in N ms)`
  (5 to 25 ms against the bench's broker, median 5, 2026-11-30).
- the session went away while the manager waited (a DISCONNECTED event):
  W, and nothing is lost, because a session that dies without DISCONNECT
  gets its will from the broker.
- no acknowledgement in 2 s: W `the broker did not acknowledge "offline"`,
  the stop goes on, and the topic may keep `online` (bench leg E: a frozen
  broker).
- the library took no message (no memory, or the socket write failed): W
  `"offline" could not be sent`, the stop goes on. Not provoked on the
  bench.

A client the link task stops because its uplink went away says nothing:
there is no path to the broker, and the broker publishes the will when the
keepalive runs out. So does a restart nobody planned (a crash, a power
cut). Proof: `tools/testbench/sleep/mqtt_status_bench.py`
(`.\test.ps1 mqttstatus`).

## Files

- `mqtt_manager.c`: lifecycle, settings, client glue, handler registry,
  the async ring + publisher task, the link-following task (starts and
  stops the client with the uplink named by `connect_on`), the
  pre-restart hook (stops a connected client before a planned restart).
- `mqtt_manager_status.c`: the status topic: its name, the retained
  `online` of every connect, the session's last will, and the `offline`
  said before a stop on purpose, with its wait for the broker's
  acknowledgement.
- `mqtt_manager_tls.c`: the mqtts:// verification material (a
  cert_manager set, a raw `ca_file` into one 8 KB PSRAM buffer, or the
  built-in bundle); split out 2026-10-27 when mqtt_manager.c passed 700
  lines with the hook. Since 2026-12-08 the broker's certificate is
  judged by cert_manager's check (its README, "The certificate check of
  the TLS clients"): the CA is parsed once at start and given to the
  check at every connect (`attach_trust()`, on esp-mqtt's task), a
  certificate's dates are checked with that component's rule for a unit
  without a clock, and `mm_tls_refusal()` reads why a certificate was
  refused for the outage line. Bench: `.\test.ps1 tlsout`, legs m1 and
  n5.
- `mqtt_manager_match.c`: PURE topic-filter matcher + URL validation
  (host-tested).
- `mqtt_manager_item.c`: PURE ring-item codec (host-tested).
- `mqtt_manager_policy.c`: PURE settings policy: the `connect_on` parse
  and the v1 -> v2 migration rule (host-tested).

Host suite (`.\test.ps1 host mqtt_manager`): 15 tests, the pure files
above plus the two inline rules of the private header (`mm_link_wanted()`,
`mm_bye_step()`) and the status payloads' bytes.

## Memory

32 KB PSRAM async ring + 4 KB PSRAM publisher stack; the link task 4 KB
PSRAM (3 KB until 2026-12-08, when the stack audit read 1,020 bytes of
headroom on it); esp-mqtt task + 4 KB in/out buffers (its own
allocs); optional 8 KB PSRAM CA buffer. (estimated) The status topic's
goodbye adds a static 8-entry queue: 32 B of PSRAM `.bss` for its storage
and one FreeRTOS queue object in internal RAM (about 80 B), no task and
no heap; the topic's 80-byte name moved from internal RAM to PSRAM with
it. (estimated)

## Status `mqtt` (2026-12-15)

The status provider `mqtt` ("MQTT broker connected"; `${status.mqtt}`, event `status.changed {id:mqtt}`, event_manager README). `mqtt_manager.c` was at 693 lines: its four writes of the connection flag (connected, disconnected, uplink down, stop) now go through `mm_events_connection()` in `mqtt_manager_events.c`, which sets the flag and announces an edge, so no line was added there. Host tests unchanged (15).
