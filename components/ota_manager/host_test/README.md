# ota_manager: host unit suite

Compiles ONLY the pure session state machine (`ota_session.c`: flash
operations injected via a recorder backend, no esp_ota) on the IDF
**linux** target. Runs on the bench Pi via `.\test.ps1 host`.

## What is covered (40 tests: 15 here, 25 for the signature below)

`test_session.c`, 15 tests. Happy path with an announced size; write/end before begin rejected;
double-begin rejected while receiving (backend untouched); overrun of the
announced size → FAILED + flash session released; short image at end;
empty image at end; backend write failure latches FAILED + aborts;
validation failure at end does NOT double-abort (esp_ota_end releases the
handle itself); retry from FAILED works and abort resets to IDLE with
exact backend-call accounting. Six more that this page did not name until
2026-12-05: the image head (our project names are taken, a foreign image
is refused, the same with one-byte chunks, an image shorter than its
head), the expected digest (match, mismatch, none given) and a session
without a product name, where everything passes.

## The signature (2026-12-04, 25 more tests)

`test_session_sig.c` holds eight tests of the session with a recorder as
the judge (in `test_session.c` until 2026-12-05, the file size rule; the
recorder backend and the image maker both files use are declared in
`test_session_support.h`). `test_sig.c`, 17 tests, runs `ota_sig.c` with
the real primitives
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
40 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001.
