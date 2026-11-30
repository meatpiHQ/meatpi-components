# can_core host tests

Unity suite for `can_core_filter.c`: the pure CAN frame filter/mask
match, id parse (11/29-bit), byte/byte-string parse, and hex-id formatting.
These have no FreeRTOS/TWAI dependencies, so they run on the IDF `linux`
target.

This is the RX-dispatch logic `can_manager` and the ELM327 CAN path use
(`can_core.c: can_subscription_matches_frame → can_core_filter_match`);
the surrounding TWAI driver + queue glue is hardware and is covered on the
bench, not here.

Run:
```
idf.py --preview set-target linux && idf.py build
./build/can_core_host_test.elf
```
or via the repo runner: `./test.ps1 host` (syncs + runs on rpi001).

## What is covered (61 tests)

The suite has grown beyond the filter of the first paragraph; one file per
pure module, each named in `main/CMakeLists.txt`:

- `test_main.c`: the filter / mask match, the id and byte parsers, the hex
  formatting, and the bus-off recovery policy (`can_core_recovery.c`).
- `test_autobaud.c`: the listen-before-talk policy (`can_autobaud_core.c`).
- `test_timing.c`: the bit timing (`can_timing_core.c`).
- `test_tx_slots.c`: the driver's transmit slots and a bus-off
  (`can_tx_slots.c`).
- `test_id_list.c` (8 tests, 2026-11-30): a list of CAN IDs as text, what a
  connection row's `can_ids` holds (`can_id_list.c`): an empty text is no
  list, single IDs of both kinds, the kind from the value and the digits
  (`7E8` is 11-bit, `000007E8` and `800` are 29-bit), the two kinds never
  mixing, ranges, every refused text with the sentence the user gets, the
  limits (32 entries, 600 characters), and a check without a list to fill.

## Expected result

```
61 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-11-30 on rpi001 (`.\test.ps1 host can_manager`;
53 tests before the list of CAN IDs).
