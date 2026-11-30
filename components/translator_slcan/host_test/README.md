# translator_slcan: host unit suite

Compiles the pure halves of the codec, `translator_slcan_codec.c` and
`translator_slcan_accept.c`, with the IDF **linux** target: no FreeRTOS
runtime, no bus. The one target-only file, `translator_slcan.c` (the
registration and the two hooks that reach `can_manager` and the log), is
not in it. Runs via `.\test.ps1 host translator_slcan` (syncs the
components tree it prints as `components: <path>` and runs on rpi001).

## What is covered (36 tests)

`test_main.c` (18 tests): encode (slcan ASCII to CAN frames) and decode (CAN
frames to slcan ASCII) round trips for 11-bit and 29-bit IDs, RTR and every
dlc; input cut at every byte; one chunk with several frames; malformed
lines refused with a clean context; channel commands absorbed; `S<n>`
reaching the bitrate hook; what the codec refuses reported to the caller
(the bridge's `codec_errors`); a line longer than a line can be dropped up
to its CR, whole and byte by byte.

`test_accept.c` (18 tests, 2026-11-30): a client's acceptance filter.
The filter itself (`slcan_acc_pass`): power-on passes everything; the
example of the Lawicel CAN232 / CANUSB manuals (`M00006000` `m00001FF0`,
dual filter mode: the 11-bit IDs 300 to 3FF, RTR in or out by the last
mask byte); what its filter 1 takes; filter 1 with its data byte; dual mode
on 29-bit IDs; single filter mode as the WiCAN 4.13 firmware set it (one
11-bit ID, data bytes, one 29-bit ID, RTR). The codec around it: no command
sends everything; `M` and `m` set the filter in the manuals' order and at
any time; lower-case digits and a command cut at every byte; `W0` / `W1`;
a chunk nothing passes sends nothing; what the client sends is not
filtered; every other shape of an `M`, `m` or `W` line stays absorbed with
no refusal; an encode context nobody paired absorbs as before; the hook
hears of every change once, with whether every frame passed until then;
the filter and a half-written line end with the client.

A context of the codec holds numbers and a pointer since 2026-11-30: the
tests take it as `uint64_t[32]` (`SLCAN_CTX`), for the size and the
alignment. The pump's slot is 4 KB and aligned.

## Expected result

```
36 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-11-30 on rpi001 (18 tests before the acceptance
filter).
