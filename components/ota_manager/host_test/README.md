# ota_manager: host unit suite

Compiles ONLY the pure session state machine (`ota_session.c`: flash
operations injected via a recorder backend, no esp_ota) on the IDF
**linux** target. Runs on the bench Pi via `.\test.ps1 host`.

## What is covered (9 tests)

Happy path with an announced size; write/end before begin rejected;
double-begin rejected while receiving (backend untouched); overrun of the
announced size → FAILED + flash session released; short image at end;
empty image at end; backend write failure latches FAILED + aborts;
validation failure at end does NOT double-abort (esp_ota_end releases the
handle itself); retry from FAILED works and abort resets to IDLE with
exact backend-call accounting.

## The signature (2026-12-04, 25 more tests)

`test_session.c` gained eight tests of the session with a recorder as the
judge. `test_sig.c` runs `ota_sig.c` with the real primitives
(`ota_sig_psa.c`, PSA from the linux target's mbedtls) on `sig_fixtures.h`:
signature blocks the standard tool made.

`python make_sig_fixtures.py` writes that header again: two RSA-3072 keys
in a temporary folder, a 288-byte image signed with each and once with
both, the keys' digests, and the folder removed. No private key outlives
the run and the header holds public material alone. The script checks every
layout fact the firmware's check rests on and stops when the tool wrote
something else. The tests do not depend on the bytes: make the fixtures
again and every test must still hold.

## Expected result

```
9 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-07-04 on rpi001.
