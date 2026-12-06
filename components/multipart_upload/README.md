# multipart_upload: streaming multipart/form-data for httpd (utility)

Field-proven **legacy code, adopted verbatim** (2026-07-04): the WiCAN v3/v4
upload path (`multipart_upload.c`, callback-driven streaming parse with
chunked-transfer decoding) wrapping the vendored
[iafonov/multipart-parser-c](https://github.com/iafonov/multipart-parser-c)
(MIT, `multipart_parser.{c,h}`, restored from the legacy tree, byte-
identical API). Style is grandfathered like other adopted legacy code
(`ble.c` reference, ELM fixtures); NEW code in this repo follows the
Coding Standard.

## What it does

`multipart_upload_handle(req, handlers, user_ctx, cfg)` streams a
`multipart/form-data` POST through your callbacks with **no full-body
buffering** (default 1 KB rx buffer): `on_part_begin` (name / filename /
content-type, return `true` to receive the part), `on_part_data` (each
chunk; a non-OK return aborts), `on_part_end`, `on_finished`. Handles
`Transfer-Encoding: chunked` bodies and boundary-from-body fallback.

## A client that stops sending (2026-12-06)

A read of the body that times out (5 s, the server's read timeout) is asked
again while the client is only slow: `MP_SILENT_READS` = 6 in a row, 30 s
of silence. Then the upload is given up like one whose connection broke:
`multipart_upload_handle()` returns `ESP_FAIL` and the caller answers. One
helper, `mp_recv()`, for the four reads (the boundary, the body with a
length, the body without one, the chunked body); the same limit as
`api_http`'s own body reads. The adopted code repeated a timed-out read
without a limit, and one request holds the web server: a client that
stopped in the middle held the unit's page and API for as long as its
connection lived.

Bench (the composed firmware, in the firmware repo): `.\test.ps1 https`, T2
(a form whose sender stops is given up after 30 s) and T5 (a form whose
sender pauses for 12 s arrives whole, over https and in clear).

An upload that ends early is the client's doing and is written at W ("the
upload ended (..) with N bytes of its body missing"); it was an E line, and
the unit's E count is the net for its own faults.

## Consumers

- `api_http` → `POST /api/ota/upload` (firmware image into `ota_manager`)
  and `POST /api/fs/upload` (a file as a form).
- `cert_manager` → the certificate upload.
- Future: web-UI file uploads (vehicle profiles, certificates), same
  handler set, different sink.

## Memory (per request, heap, request-scoped)

rx buffer (1 KB, 2 KB when chunked) + parser state (~boundary length). No
statics; concurrent uploads are bounded by httpd's worker count.
