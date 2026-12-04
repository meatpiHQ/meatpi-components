# ota_manager: the firmware update manager (core service)

Owns the device's OWN firmware update: one byte-stream session
(`begin` → `write`× → `end`/`abort`) over the `ota_0`/`ota_1` partitions
(esp_ota). **Transport-agnostic by design**: transports feed the session,
HTTP multipart upload from the web UI today (`api_http`,
`POST /api/ota/upload`), raw HTTP body for tooling, and TCP/MQTT/anything
later through the same four calls, with no changes here.

Naming: "OTA" = this device's application image. The OBD chip's firmware
update is a different mechanism (`obd_chip_firmware_update`).

## API

| Call | Behavior |
|---|---|
| `ota_manager_init()` | Log descriptor, PSA init; no flash access. |
| `ota_manager_start()` | Logs the running partition and whether the image check is on. (The confirm of a pending image moved to fw_update's verify milestone on 2026-10-18: a run must earn it, or a rollback-enabled bootloader could never fall back.) |
| `ota_manager_set_product(name, prefixes, n)` | 2026-10-18: names the product. An image whose descriptor's project name starts with none of the prefixes, or that is not an ESP32-S3 application image, is refused at its first 288 bytes with `not a <name> image: <project>` and never reaches the flash. Without this call every image passes (the old contract). main sets "WiCAN PRO" with `wican-fw_obd_pro` and `wican-pro`. |
| `ota_manager_expect_sha256(sha)` | 2026-10-18: arms a digest for the NEXT begin (the upload route's `?sha256=`): `end()` fails `sha256 mismatch` and activates nothing when the bytes differ. |
| `ota_manager_confirm_running()` | 2026-10-18: `esp_ota_mark_app_valid_cancel_rollback` when the running image is `NEW` or `PENDING_VERIFY` (fw_update's milestone, the pre-restart hook, every begin). One otadata read and write, run through `flash_jobs_run()` since 2026-10-31 (in line for an internal-stack caller, on the flash worker for the HTTP server task), like every esp_ota call of the direct session. |
| `ota_manager_begin(total_or_0)` | Opens THE session against the next OTA partition (`0` = size unknown, e.g. multipart) after confirming a pending running image. `ESP_ERR_INVALID_STATE` while another session is receiving; begin from FAILED = retry, from READY = re-upload. Since 2026-10-21 the flash is erased sector by sector as the bytes arrive (`OTA_WITH_SEQUENTIAL_WRITES`): an up-front erase of the whole image size took 4 to 5 s with the cache off and tripped the task watchdog on IDLE0 during an upload (found by the release test). The announced size is still enforced on overrun. |
| `ota_manager_write(data,len)` | Stream image bytes, any chunking. The first 288 bytes are held back and checked (the image magic, the chip id, the descriptor magic, the project name), then everything flows to the flash and the SHA-256 (PSA). Overrun of an announced size / a refused head / backend failure → FAILED + flash session released. |
| `ota_manager_end()` | Compares the digest when one was expected, validates (esp_ota magic + digest), sets the boot partition → READY. The TRANSPORT then reboots via `restart_tracker_restart(OTA_APPLY, <source>)`. |
| `ota_manager_abort()` | Drop the session; the running firmware is untouched. |
| `ota_manager_status(*out)` | state / received / total / error / target partition / the image's `project_name` and `version` once its head is in / `piped` (feeds `GET /api/ota/status`). |
| `ota_manager_busy()` | (2026-11-21) true while a session receives an image or has ended well with its restart due (`RECEIVING`, `READY`); one word read, no lock. `sleep_manager` asks once a second and stays awake meanwhile: a sleep entry in the middle of an upload aborted the session and left the device asleep on the old image (bench, issue #1075). |
| `ota_manager_pipe_begin/write/end/abort` | 2026-10-18 (`ota_pipe.c`): the session for a producer on a PSRAM stack (fw_update's download task). Begin, every write, end and abort run on a 5 KB internal-stack writer created for the session (its stack goes back to the heap at end or abort); the producer copies into two 4 KB PSRAM slots and blocks while both are full. One session at a time with the direct API: an upload while the pipe receives (or the other way round) is `ESP_ERR_INVALID_STATE`. |
| `ota_manager_img_state_str(st)` | `new` / `pending_verify` / `valid` / `invalid` / `aborted` / `undefined`. |
| `ota_manager_set_signing(cfg)` | 2026-12-04: names the keys whose signature an update must carry, and the owner's developer mode (a callback). See "The image's signature" below. Without this call, or with no key, nothing is checked (the contract before). |
| `ota_manager_signing()`, `ota_manager_unsigned_ok()` | true when this build names a key; true when an upload is taken without a trusted signature (no key, or developer mode). |

A failed or aborted session can never hurt the running firmware: the
inactive partition is scratch space until `end()` flips the boot pointer,
and `esp_ota_end` rejects images that don't validate; since 2026-10-18 a
foreign image (an ESPNetLink's on a WiCAN PRO) or one whose digest differs
from the manifest's never gets that far.

## The image's signature (2026-12-04)

A release is signed, and the firmware takes an update only when the file
carries a signature of a key it knows, unless the owner allows an own build
(item D1 of the EU cybersecurity list, EN 18031; Ali, 2026-12-02: "Developer
mode switch").

- **The format is ESP-IDF's Secure Boot v2 signature sector**, so the
  standard tool signs (`espsecure sign_data --version 2`, RSA-3072, RSA-PSS
  over the SHA-256 of the image) and hardware Secure Boot stays possible for
  later units: the image padded with 0xFF to a 4 KB boundary, then one
  sector of 4096 bytes with up to three blocks. The layout is in
  `include/ota_sig.h`.
- **The check is this component's, not ESP-IDF's.** ESP-IDF's
  (`CONFIG_SECURE_SIGNED_APPS_NO_SECURE_BOOT`) is compiled in, trusts the
  one key of the running image and cannot be told that the owner allows an
  own build. That option stays off.
- **A key is trusted by its digest**: the SHA-256 of a block's bytes 36 to
  811 (the modulus, the exponent and two values the ROM's verifier wants),
  which is what `espsecure digest_sbv2_public_key` prints. main hands over a
  table of digests (`ota_manager_set_signing()`); public values, the key
  file never comes near a repository.
- **What `end()` does.** The signature covers every byte but the last
  sector, and a multipart upload does not say how long it is. So the
  session's SHA-256 runs one sector behind the stream: the newest 4096
  bytes wait in a buffer (external RAM), and at the end the judge gets that
  sector and the digest of everything before it (`psa_hash_clone`); then the
  sector joins the digest, which is the whole file's again for the expected
  SHA-256 of a manifest. Every byte still goes to the flash as it arrives;
  nothing is activated before the verdict.
- **The verdict** (`ota_sig_check()`, pure, the two crypto primitives
  injected): a block counts when its magic and version are right; it holds
  when its CRC is right, its digest is the image's, its key is in the table
  and the RSA-PSS signature verifies under that key (PSA). The first block
  that holds decides: `trusted`. Otherwise `unknown_key` (a block with the
  right digest whose key is not ours; its signature is not computed),
  `damaged` (a block that does not hold) or `none` (no sector; also a file
  that is not a whole number of sectors or shorter than two).
- **Who is asked.**

  | Session | No key in the build | A key, developer mode off | A key, developer mode on |
  |---|---|---|---|
  | an upload (`ota_manager_begin`) | not looked at | `trusted` or refused | looked at, taken whatever it says, a W line names an image that is not ours |
  | the pipe (the manifest's download) | not looked at | `trusted` or refused | `trusted` or refused |

  A refusal fails the session with one of `this firmware is not signed`,
  `this firmware is not signed by MeatPi`, `this firmware's signature is
  not valid` (`ESP_ERR_NOT_ALLOWED`); the slot is scratch again. A check
  that cannot run (no SHA-256, no memory) refuses: nothing passes for want
  of a primitive.
- **Developer mode** is not this component's setting: the composition root
  gives a callback (`fw_update`'s setting `developer_mode` in the WiCAN PRO
  firmware). It is asked at the begin of an upload.
- **A caller without a session** (safe mode writes the flash by itself)
  feeds `ota_sig_stream_begin/feed/end()` and gets the same verdict
  (`begin` brings PSA up by itself: such a caller started nothing here).

The log: I `image signature valid (key 1 of 1, block 0, 140 ms)` (the time
is what the check took, the RSA verification for the most part); W `update
refused: ... (signature none)`; W `developer mode: an image is installed
that MeatPi did not sign (signature unknown_key)`; at start one line says
whether a signature is checked, a W line when developer mode is on.

## Who sent the image (2026-12-04)

`ota_manager_begin_from(total_size, who)` is `ota_manager_begin()` that
also remembers who sends the image: the uploader's address as text, 39
characters at most. `ota_manager_status()` gives it back as `origin` until
the next session begins (`""` for a session that named nobody, as the
updater's own download does). It is not in `GET /api/ota/status`. For the
security log's record of an upload, which the composition root files from
the session's event.

## Dependencies

`app_update` (esp_ota), `log_manager`, `mbedtls` (SHA-256 through the PSA
API: mbedtls 4.1 has no `mbedtls_sha256` API): private. No transport
dependencies (the whole point). The reboot is the transport's job through
`restart_tracker`: this component never restarts anything.

## Memory footprint

Static: the session struct (about 470 B with the 288-byte head and the
expected digest) + mutex, the PSA hash operation (about 300 B), the pipe's
two 4 KB PSRAM slots and their queue control blocks, and since 2026-12-04
the signature's 4 KB sector buffer in external RAM. The check itself takes
about 800 B from the heap for the moment of the RSA verification, plus
what the PSA key import and the RSA operation allocate. esp_ota's own write
buffering is IDF-internal; the HTTP transport's 4 KB rx buffer is
request-scoped heap (§12b). The pipe's writer stack (5 KB) is internal heap
for the session only; it logs its headroom before it ends. No steady-state
allocations.

## Tests

- **Host, the signature (2026-12-04, 25 more tests; 40 in all)**: the
  session with a recorder as the judge (the judge gets the last sector and
  the digest of the rest for eight chunk sizes, a required signature refuses
  `none`, `damaged` and `unknown_key` with their texts and activates
  nothing, a file that is not whole sectors is never shown to the judge,
  developer mode takes the image and names what it found, the expected
  SHA-256 still decides, no judge means no update, a dropped session leaves
  no bytes behind); and `ota_sig.c` with the real PSA primitives on blocks
  the standard tool signed (`host_test/make_sig_fixtures.py`: two throwaway
  keys, removed with their folder; the header holds public material alone):
  a trusted key, an unknown key, one byte changed in the image, in the
  signature (with the CRC wrong and with the CRC made right), a wrong CRC,
  no sector, a block of another version, the second and the third block,
  the tool's own appended block, a trusted key under another key's
  signature, another key's modulus under a trusted name, nothing passes
  without the primitives and an unknown key's signature is never computed;
  the window for eight chunk sizes; a whole signed file through a session
  and through the stream judge.
- **Host (`host_test/`, 15 tests)**: the pure session state machine against
  a recorder backend, happy path, write-before-begin, double-begin,
  announced-size overrun, short image, empty image, backend-failure
  latching (+ no double-abort after validation failure), retry-from-FAILED,
  abort-resets; 2026-10-18: the head check (our names accepted incl. the
  v4.5x and the constant one, the ESPNetLink's refused with the text, a bad
  image magic, no descriptor, another chip, one-byte chunking, an image
  shorter than the head), the digest (match, mismatch with the slot aborted,
  none, the expectation gone with its session), the old contract without a
  product. `.\test.ps1 host ota_manager`, or `bash
  tools/testbench/host_gcc_wsl.sh ota_manager` under WSL.
- **Bench**: `tools/testbench/system/fw_update_bench.py` legs f3 (the pipe),
  f4, f5 (the digest and the product refusals on both transports), f12 (the
  mutual exclusion).
- **Live (2026-07-04, the real thing)**: 1,510,992-byte image uploaded over
  Wi-Fi to the composed firmware via BOTH transports, multipart
  (`curl -F firmware=@wican-fw.bin`, the HTML-UI path) and raw body
  (`curl --data-binary`), **~8.3 s each (~180 KB/s incl. flash writes)**;
  partition flipped ota_0→ota_1→ota_0, device self-rebooted via
  restart_tracker, history records `planned ota_apply web_ui`, memory
  healthy after. Serial-flash recovery is safe: `flash_args` includes
  `ota_data_initial.bin`, resetting boot to `ota_0`.
