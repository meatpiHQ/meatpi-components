# can_isotp_esp: the public build's native ISO-TP provider

`can_manager` owns the TWAI bus and offers an ISO-TP (ISO 15765-2) **provider
slot** (`can_isotp.h`): whoever registers a `can_isotp_ops_t` there serves
`uds_manager`'s "isotp" transport and the J2534 ISO15765 channel. Until
2026-09-16 only the internal add-on pack registered one, so the public
firmware ran UDS through the OBD chip's AT commands and could not bind a
J2534 ISO15765 channel at all (`TASK_isotp_public.md` §0).

This component is the public provider: the vendored `esp_isotp` stack in its
**externally-managed mode** over `can_manager`'s shared bus.

## API (`include/can_isotp_esp.h`)

- `esp_err_t can_isotp_esp_init(void)` - init-only lifecycle: registers the
  `can_isotp_ops_t` iff the slot is empty (main, right after `ext_manager_init`);
  nothing to start (task + queue come up at the first `open()`), nothing to
  stop (sessions are the consumers', the ops table lives forever).
- `bool can_isotp_esp_active(void)` - true when THIS component is the provider.
- `void can_isotp_esp_get_stats(can_isotp_esp_stats_t *out)` - sessions open/peak,
  opens/open_fails, frames_fed/orphan, pdus_tx/rx, tx_timeouts, rx_dropped,
  rx_oversize (surfaced by `GET /api/uds` as `provider_stats`).
- The provider itself is reached through `can_isotp()` (can_manager's slot):
  open / close / send / recv / set_flow / rx_idle_ms / rx_dropped per
  `can_isotp.h`. `rx_dropped(session)` (2026-11-30) = the received messages
  the session let go unread since it was opened (see "Mailbox" below); a
  consumer that passes messages on reads it to tell its client that some
  are missing. `can_isotp_cfg_t.rx_unread` (the same day) = how many
  messages the session keeps unread: 0 is this provider's own four, a
  consumer that owes its client every message asks for more
  (`UINT16_MAX`: as many as fit the mailbox).
  `can_isotp_cfg_t.for_tester` (2026-12-15) = the session belongs to a
  tester and may open on a node that is up for a tester only, the CAN
  interface off in the settings (can_manager's README); without it `open()`
  fails there as with the bus down.
  `rx_idle_ms(session)` (2026-11-26) = the milliseconds since the task fed
  the last frame on the session's rx id to the stack, `UINT32_MAX` before the
  first. `recv()` hands over whole messages only, so a caller whose wait ran
  out reads it to tell a long message that is still arriving from a silent
  ECU: uds_manager's native transport gave an answer P2 (250 ms) to be
  complete and timed out on one of 1024 bytes, which takes 291 ms.

## Dependencies

`PRIV_REQUIRES can_manager esp_isotp log_manager esp_timer`. Init order: after
`can_manager_init` and `ext_manager_init` (a pack's provider wins the slot),
before `uds_manager`/`j2534_server` start; `open()` needs the bus up
(`can_manager_start`, or `can_manager_tester_up` for a tester's session).
No settings (the consumers carry the knobs).

## Memory footprint

- Static: task stack 4096 B PSRAM (`EXT_RAM_BSS_ATTR`; measured high-water
  3296 B free after a J2534 reflash leg), frame queue 4096 B PSRAM (256 frames since 2026-11-17, static
  storage), TCB + queue control ~250 B internal, table/stats ~100 B internal.
- Per session (heap, freed on close): esp_isotp tx+rx buffers 2 x 4128 B PSRAM
  + its handle ~200 B internal + TX frame pool 16 x ~40 B internal, mailbox
  16520 B PSRAM (one ring of bytes since 2026-11-30, the same size as the
  four slots of 4130 B it replaced), three semaphores ~300 B internal -
  about 25 KB PSRAM +
  288 B internal per open session (measured 2026-11-20: ten sessions
  opened through the J2534 server took 2880 B of the internal heap and
  gave them back when closed; 1.2 KB was an estimate from the allocation
  sizes), 12 sessions max (1 UDS + up to 11 J2534 flow control sessions
  since 2026-11-19, 9 before; bench PSRAM min_free stayed 3.89 MB with a
  session open). Each rx id with a session holds one of can_manager's 16
  subscriber slots (extended-addressing sessions on one rx id share
  theirs): twelve sessions on twelve ids beside four J2534 channel queues
  would take all sixteen, and an open that finds none left fails with an
  E line. Ten sessions on one channel left three free on the bench
  (`.\test.ps1 j2534ext`, leg L).

## Design

```
 consumer task            can_core_rx task              "isotp" task (prio 9, PSRAM stack)
 (uds / j2534)                 |                                |
  open()  ---- subscribe rx_id -> can_isotp_esp_frame_q <------ xQueueReceive
  send()  -> esp_isotp_send ----> FF/SF out via can_manager_send |
             (under s->lock)                                      feed_frame(): esp_isotp_feed_can_frame
  recv()  <- s->rx_sem + mailbox <---------------- on_rx_pdu() <-  + esp_isotp_poll (CFs, FC, N_Bs/N_Cr)
  close() -> unsubscribe, delete transport
```

- **One frame queue, one subscription per session** on the session's exact
  rx id (`can_manager_subscribe_queue(filter=rx_id, mask=0x7FF|0x1FFFFFFF)`).
  Every other bus client keeps getting its own copy of every frame: the CAN
  monitor, bridges and autopid (on the MIC chip) do not change while a
  session is open.
- **The task owns the stack** (`can_isotp_esp_task.c`). `esp_isotp` has no locking, so every
  `esp_isotp_*` call on a session runs under the session mutex; the task
  feeds + polls under it, the consumer's `send()` takes it for the
  `esp_isotp_send` call only. Sessions are looked up under the table mutex,
  which the task holds while feeding, so `close()` cannot free a session
  the task is inside.
- **Polling cadence:** idle = a wake every 100 ms; after any activity a
  session is polled every tick for 300 ms (longer than the stack's N_Bs/N_Cr
  of 100 ms), and for as long as a multi-frame send is in flight. This is
  what guarantees the stack always gets to flag a stalled transfer, so a
  link is never left "in progress" after a timeout.
- **Mailbox** (`can_isotp_esp_mbox.c`, pure, host-tested): per session a
  ring of 16520 bytes in PSRAM that holds the unread PDUs, each behind two
  length bytes: four of the largest, or as many smaller ones as fit. The
  consumer's `recv()` waits on a counting semaphore that holds one token
  per unread PDU. A session keeps at most the number of PDUs its consumer
  named at `open()` (`rx_unread`; four when it named none) and at most
  what the bytes hold. Beyond either the oldest goes for the newest (the
  newest reply wins), is counted for the session (`rx_dropped()`) and in
  the stats. `recv()` into a buffer too small returns `ESP_ERR_NO_MEM` and
  has CONSUMED the PDU: the `can_isotp.h` contract the UDS transport
  drains stale traffic on. Until 2026-11-30 the mailbox was four slots of
  the largest PDU for every session. That is right for a requester (the
  UDS transport drains up to eight stale replies before it asks, and keeps
  its four), and it was wrong for the J2534 server, which owes its tool
  every message: five single-frame answers on one id within about a
  millisecond pushed the first out before the server's RX pump had taken
  one, and nobody told the tool (the firmware's `.\test.ps1 j2534ext`,
  legs O1 and NO1: 25 of 40 rounds lost an answer on 6.0.0-beta.16, 12 of
  40 on 6.0.0-beta.15, none with the ring). The J2534 server asks for
  `UINT16_MAX`: about 2360 messages of five bytes.
- **Memory:** nothing until the first `open()`: then the task (4 KB PSRAM
  stack, static) and the frame queue (4 KB PSRAM, static); per session
  ~8.3 KB (esp_isotp tx/rx buffers, PSRAM) + 16.5 KB mailbox (PSRAM, the
  same before and after 2026-11-30) + a
  few hundred bytes internal for the semaphores.
- **Registration:** `can_isotp_esp_init()` is called by main right
  after `ext_manager_init` and registers ONLY when `can_isotp()` is still
  NULL, a build carrying the add-on pack keeps the pack's provider (the
  slot is single-writer). It also registers the `esp_isotp` log tag at WARN
  (the stack logs every send at INFO).

## Bus sharing with the OBD chip (autopid)

The WiCAN Pro has two requesters on one bus: the MIC chip (autopid, apps)
and the ESP side (these sessions). `obd_gate` serializes the conversations:
the chip already holds the gate around every command; the two consumers of
this provider hold it around theirs: the UDS isotp transport per
request→final response, the J2534 ISO15765 channel from `WRITE_MSGS` until
`READ_MSGS` delivers the reply (or the 2 s hold self-expires). The gate is
fail-open (3 s wait, then take), so a wedged side can never brick the other.

## Limits (esp_isotp 0.1.1)

- As a SENDER this side follows the ECU's flow control. When that asks for
  no gap (`30 00 00`) the stack hands its consecutive frames over in a
  loop, faster than the bus takes them, and the CAN driver holds 16 frames
  in flight. Until 2026-11-18 the driver's refusal of the 17th came back
  to the stack as an error and the transfer was abandoned: a request above
  118 bytes stopped after 16 or 17 consecutive frames and `send()` timed
  out (bench: 125 bytes and more; with `30 00 01` up to 4000 bytes went
  through). `on_can_tx` now answers `ESP_ERR_TIMEOUT` ("not now") while
  `can_manager_tx_room()` is false and the stack sends that frame at its
  next poll: 4000 bytes leave in 0.14 s. Bench: `j2534_flow_control_bench.py`
  leg Q.
- The flow control THIS side sends as a receiver is the session's own
  (2026-11-17, Elias Kotlyar's pull request 3): `can_isotp_cfg_t`
  `block_size` and `stmin_ms` (or `stmin_us`, which wins when it is not 0:
  ISO 15765-2 knows 100..900 us), and what `set_flow()` puts in their
  place on an open session, from the next first frame or block end on.
  0 and 0 mean BS 0 / STmin 0, the ECU streams the whole message; a BS of
  0 sends one flow control however long the message is (the block counter
  no longer wraps at 255 frames). The Kconfig values
  (`CONFIG_ISO_TP_DEFAULT_BLOCK_SIZE`, `CONFIG_ISO_TP_DEFAULT_ST_MIN_US`)
  no longer reach a session of this provider. Until that day they were
  what every session sent (8 and 1000) and the two fields were ignored.
  The consumers state theirs: `uds_manager` 8 / 1 ms as before, a J2534
  channel 0 / 0 (SAE J2534-1's defaults) until its tool sets
  `ISO15765_BS` / `ISO15765_STMIN`.
- BS 0 at the line rate and a flash write on the unit: an erase holds
  every task about 23 ms, and the frames of that time wait in the CAN
  node's receive queue. At 64 frames it lost 28 and 30 of them
  (`rx_missed`) and with them the 4095-byte PDU that was arriving
  (2026-11-17, the configuration backup written during it). The queue
  holds 256 since that day, and so does this provider's frame queue, which
  takes what the node releases at once: 4095-byte PDUs in a row with
  three 32 KB files written to the flash meanwhile arrive whole
  (`.\test.ps1 j2534fc`, leg W; leg N is the same with the flash at
  rest). An erase longer than the queue lasts (64 ms at 500 kbit/s) would
  still cost a PDU.
- N_Bs / N_Cr = `CONFIG_ISO_TP_DEFAULT_RESPONSE_TIMEOUT_US` (1000 ms since
  2026-10-19, ISO 15765-2's value; 100 ms before). The task polls a session
  at tick cadence for 1.2 s after any activity so the stack's timeout is
  always observed.
- One PDU ≤ `CAN_ISOTP_ESP_MAX_PDU` (4128 B, SAE J2534's cap); 12 sessions
  (1 UDS + up to 11 J2534 flow-control sessions, up to 10 per J2534
  channel); a rx id can have one session at a time in normal addressing.
- 29-bit ids through `ext_id`; padding per session (`use_padding`,
  `padding_byte`).
- ISO 15765-2 extended addressing through `addr_ext`, `tx_ae`, `rx_ae`
  (2026-11-19, contributed by bachajon; not the 29-bit id): the session's
  frames are led by an address extension in both directions (`tx_ae` on
  what it sends, flow control included; a received frame is taken only
  when it starts with `rx_ae`) and carry one byte less. Sessions with
  different `rx_ae` share one rx id and ONE subscription of the CAN node
  (a second subscription on the id would queue every frame twice): the
  first to open holds it and hands it on when it closes. A frame on the
  id led by an address extension no session names is dropped without
  counting as an orphan. A normal session and an extended one cannot
  share a rx id (`ESP_ERR_INVALID_STATE`). The link's own change is
  host tested (`esp_isotp/host_test`); two sessions with their frames in
  turn on one id are the firmware's `.\test.ps1 j2534ext`, leg T.

## Stats

`can_isotp_esp_get_stats()`: sessions open/peak, opens/open_fails,
frames_fed/orphan, pdus_tx/rx, tx_timeouts, rx_dropped (PDUs a mailbox let
go unread, all sessions; one session's count is `rx_dropped()` of the ops),
rx_oversize (`recv()` cap too small).

## Bench results (2026-09-16, public build)

- `j2534_transport_probe.py`: raw CAN PASS, ISO15765 bind PASS.
- `j2534_bench.py --reflash --tx 7E2 --rx 7EA` vs `pcan_reflash_ecu.py --scenario
  happy --req 7E2 --resp 7EA`: J2534 REFLASH PASS (10 02, seed/key, the multi-frame 34 -> 74, the 31 01 erase routine).
- `uds_route_bench.py --expect-backend isotp`, autopid running: 20/20 on 7E0
  (median 22 ms) and 20/20 on the same ECU autopid floods (7E4, 28 ms), 0
  corrupt; autopid kept ~11 polls/s; `/api/can` counters unaffected.
- `isotp` task high-water 3296 B free of 4096 after the reflash leg; PSRAM
  min_free 3.89 MB with a session open.

## Testing

- Host: `host_test/` (the mailbox: 11 tests since 2026-11-30, the limit in
  PDUs and the limit in bytes, a PDU that wraps at the ring's end, a large
  PDU that takes the room of several), `run_host_tests.sh can_isotp_esp`.
- A session that runs over, and what its consumer is told: the firmware's
  `.\test.ps1 j2534session`, leg I (3400 single-frame messages into a
  J2534 channel's session while its tester does not read).
- Bench (public build, DUT + ECU simulator; `TESTING.md`):
  `tools/testbench/obd/uds_route_bench.py --expect-backend isotp`,
  `tools/testbench/usb/j2534_transport_probe.py` (raw CAN + ISO15765 bind),
  `tools/testbench/usb/j2534_bench.py --reflash` against
  `actors/pcan_reflash_ecu.py`, and `autopid_matrix_bench.py` for
  coexistence.
