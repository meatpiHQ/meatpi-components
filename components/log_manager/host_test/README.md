# log_manager: host unit tests

The pure parts: the crash-ring core (`log_manager_ring.c`) and the matcher
behind `log_manager_mute()` (`log_manager_mute.c`). Run via
`.\test.ps1 host log_manager`.

## What is covered (13 tests)

| Case | What it proves |
|---|---|
| garbage header is invalid | power-on PSRAM noise never reads as logs |
| reset then valid | fresh header validates; empty read |
| append + read roundtrip | bytes come back verbatim, chronological |
| wrap keeps newest | oldest bytes fall off, newest survive intact |
| oversized append keeps tail | a write larger than the ring keeps its newest bytes |
| small-buffer read gets newest | readers get the newest window, still chronological |
| header tamper detected | CRC catches a flipped index |
| size mismatch invalid | a Kconfig ring-size change invalidates the old ring safely |
| tuning guard clobber is harmless | bytes written over the guard behind the ring do not reach the ring |
| mute: the named line | a formatted E or W line with the named tag and a part of its text is the one: the four lines a broken TLS handshake leaves, with the colour prefix, with a clock as its time |
| mute: the tag is whole | `httpd` does not name a line of `httpd_txrx`, and a tag that only starts the same is another tag |
| mute: the text after the tag only | the text is looked for behind the tag, not in the time or in the tag itself; another line of the same tag stays; no match past the length the caller gives |
| mute: what is no log line | an empty line, a line without a level or with a broken time, a colour prefix alone, and an empty or missing tag or text match nothing |

## Expected result

```
13 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001.
