# translator_slcan

The Lawicel **slcan** ASCII CAN framing codec, as a `bridge_manager`
translator (`"slcan"`). Bridges the internal `can` endpoint to a byte stream
(TCP/USB/WS), e.g. for `python-can`'s `slcan` interface.

- `decode` (can→client): CAN-wire chunk → `tIIIL DD..\r` / `TIIIIIIIIL..\r`
  (`t/T`=data 11/29-bit, `r/R`=RTR).
- `encode` (client→can): `t/T/r/R` lines (reassembled across chunks in the
  ctx) → CAN frames. Channel commands (`O/C/S/Z/V/N/F`) are **absorbed**:
  the bus is owned by `can_manager` settings; `python-can` needs no replies.
  The acceptance filter commands `M`, `m` and `W` are **honoured** since
  2026-11-30 (below).
  A line is 47 characters at the most (the longest frame line has 26).

## A client's acceptance filter: `M`, `m`, `W` (2026-11-30)

The Lawicel adapters (CAN232, CANUSB) hand `Mxxxxxxxx` and `mxxxxxxxx` to
the acceptance code and mask registers of their SJA1000 controller, and
`W0` / `W1` choose its dual or single filter mode. Until 2026-11-30 this
codec absorbed them with the other channel commands, so a client that set
a filter still received every frame. (The 4.x firmware of the WiCAN OBD
and USB wired `M` / `m` to the CAN controller from 4.13 on; the PRO's 4.x
firmware read the commands and accepted every frame.)

They now set a filter in software (`translator_slcan_accept.c`, pure and
host-tested) on what THIS connection is sent. The bus, the CAN monitor,
MQTT and every other connection are not touched, and what the client
sends to the bus is not filtered.

| Command | Meaning |
|---|---|
| `Mxxxxxxxx` | acceptance code, eight hex digits: AC0 AC1 AC2 AC3, AC0 first. Power-on `M00000000` |
| `mxxxxxxxx` | acceptance mask: AM0 .. AM3. A 1 bit is not compared. Power-on `mFFFFFFFF`: every frame passes |
| `W0` | dual filter mode, the default as on the adapters: a frame passes when one of two filters takes it |
| `W1` | single filter mode: one long filter (the mode the WiCAN 4.13 firmware set) |

The bit layout is the controller's (the header of
`translator_slcan_accept.h` has it in full):

- Dual, 11-bit: filter 1 = AC0, AC1 and the low half of AC3 (the ID, RTR,
  the first data byte); filter 2 = AC2 and the high half of AC3 (the ID,
  RTR). Dual, 29-bit: filter 1 = AC0 AC1, filter 2 = AC2 AC3, each the
  upper 16 bits of the ID.
- Single, 11-bit: AC0 and AC1 bits 7..4 = the ID and RTR, AC2 AC3 = the
  first two data bytes. Single, 29-bit: AC0 .. AC3 bits 7..2 = the ID and
  RTR.
- A data byte a frame does not have is not compared. The controller does
  not compare the kind of a frame: a filter written for an 11-bit ID also
  takes the 29-bit IDs whose upper bits read the same.

Examples: the manuals' own, `M00006000` `m00001FF0` (dual), passes the
11-bit IDs 300 to 3FF. One 11-bit ID in single mode is the ID shifted
left by 21: `W1` `M6AA00000` `m001FFFFF` passes 355 alone. One 29-bit ID
in single mode is the ID shifted left by 3: `W1` `MC6D78880` `m00000007`
passes 18DAF110 alone.

Where this device differs from the adapters:

- The commands take effect at once, in any order. The adapters take them
  only while the channel is closed; this device has no closed channel.
- No reply is sent (no CR, no BEL), as for every other command.
- The filter belongs to the connection row, so two clients of one TCP
  server share it. It ends when the last client of that server goes away
  (`peers_gone`): the next one starts with the power-on state, and with a
  first line of its own (a line the old client left half written is
  dropped too). An end that cannot count its clients (USB serial, UDP)
  keeps the filter until a command changes it or the device restarts,
  as an adapter does.
- Only the exact shapes above set the filter. Any other line that begins
  with `M`, `m` or `W` is another dialect's command (CANable: `M0` / `M1`
  are the bus mode) and is absorbed as before, with no refusal counted.

The log says it once, at I, when a client's filter comes into force (`a
client set its acceptance filter: code ..., mask ..., dual filter mode`),
so a client that receives less than the bus carries can be told why. Every
later change of that filter, and its end, is a D line: a client may write
these commands as often as it likes (standard §10). A connection
row's `can_ids` list (`bridge_endpoints/README.md`) works in front of this
filter: a frame has to pass both.

The command arrives on `encode` and applies on `decode`, two contexts: the
pump hands the encode context the decode context once (`ctx_pair`). A
context is 68 bytes on the target (computed from the struct; it was 50),
in the 4 KB slot the bridge keeps per direction: no new memory.

## What the codec refuses (2026-11-18)

A chunk that carried input the codec dropped makes `decode` / `encode`
return `ESP_ERR_INVALID_ARG`, and the pump counts that call in the bridge's
`codec_errors` (`GET /api/bridges`, one count per chunk, however many lines
of it were refused). Until that day every refusal returned `ESP_OK` and the
counter stayed 0 whatever arrived. Only the refused part is dropped: the
lines in front of it and behind it in the same chunk still reach the bus.

| Refused | Example |
|---|---|
| a frame line that does not parse (too short, id or data not hex, dlc above 8, data shorter than its dlc) | `t10`, `tZZ01AA`, `t1009AA`, `t1002AA` |
| a line that does not begin with a letter (no Lawicel command does) | bytes of another protocol |
| a line longer than 47 characters: dropped whole, up to its CR | 48 characters, then `t1001AA`, then CR |
| `decode`: bytes that are no wire frame (side `a` is not the `can` jack) | a tail cut short, a dlc above 8 |

Not refused: every line that begins with a letter other than `t/T/r/R` is
a channel command and is absorbed, whatever the letter (the dialects
differ), and so is an empty line.

**The over-long line.** Until 2026-11-18 the codec forgot a line at its
48th character and read what followed as a line of its own: 48 characters
and then `t1001AA` before the CR put frame 0x100 on the bus though the
client never wrote that line. The whole line is now dropped up to its CR,
every chunk that carried a dropped byte of it is counted, and the line
behind the CR is a line again.

Wire format shared with the `can` endpoint: `can_manager/include/can_frame_wire.h`.
Design: `bridge_manager/DESIGN_translators.md §4`. Registered by
`translator_slcan_init()` (main's init pass).

## Use
Configure a bridge + socket (web UI / API), then any slcan client connects:
```
socket_manager.servers += {name:"slcan0", proto:"tcp", port:3333}
bridge_manager.bridges += {name:"br_slcan", a:"can", b:"slcan0", translator:"slcan"}
```
`a` MUST be the CAN endpoint (a→b = decode). Enable the CAN bus first.

## Tests
- Host (36 tests): `./test.ps1 host translator_slcan`, the acceptance
  filter (`test_accept.c`, 18 tests, 2026-11-30: the example of the
  Lawicel manuals bit by bit, both modes on 11-bit and 29-bit IDs, data
  bytes, RTR; `M` / `m` / `W` read on encode and applied on decode, the
  shapes that stay absorbed, the hook, the client that goes away), and
  encode/decode
  round-trips (11/29/RTR/dlc), byte-fragmentation, multi-frame, malformed,
  control absorb, the refusals reported (a bad line among good ones, a
  malformed wire chunk), the over-long line whole and byte by byte.
- Bench: `.\test.ps1 slcan` (= `tools/testbench/can/slcan_bridge_test.py`,
  python-can + PCAN both directions, the /ws/can monitor beside the TCP
  client, the Linux clients on rpi001, and first the trap: a server with
  no connection row; legs M and F since 2026-11-30: a client's own
  filter, and a row's list of CAN IDs) → **SLCAN BRIDGE PASS**. Throughput:
  `slcan_perf_test.py`.
