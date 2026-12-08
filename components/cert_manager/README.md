# cert_manager: TLS certificate sets (service)

Rewrite of the legacy cert_manager: named certificate SETS on the
filesystem, `/data/certs/<set>/` holding up to three PEM parts,
`ca.pem` (server verification), `client.crt` + `client.key` (mutual
TLS). Consumers borrow NUL-terminated PSRAM-cached contents by set name
and never touch files: `mqtt_manager`'s `cert_set` setting today, VPN /
HTTPS clients later.

Since 2026-12-08 it also holds **the certificate check of this firmware's
TLS clients** (below): one place where a server's certificate is judged,
for the built-in bundle and for a set's CA.

## API

| Call | Behavior |
|---|---|
| `cert_manager_init()` | Log descriptor only. |
| `cert_manager_start()` | Ensure `/data/certs`, scan sets (≤10). |
| `cert_manager_get(set, part, *pem, *len)` | Borrow a part: NUL-terminated PEM in PSRAM, loaded on first use, cached; `len` = strlen+1 (the length TLS configs want). Pointer valid until the set changes. |
| `cert_manager_list(out, *n)` | Set names + which parts are present. |
| `cert_manager_set_usable(set)` | Exists with at least a CA. |
| `cert_manager_register_http()` | `/api/certs` routes (main wires it). |
| `cert_manager_ca_chain(set)` | The set's CA as a parsed chain, parsed at the first call and kept (PSRAM). NULL when there is no such set or it holds no CA (the caller decides what verifies then). A CA that is there and cannot be read gives the chain that trusts NO server (one `W` per set change; tried again at every call). |
| `cert_manager_parse_ca(pem, len)` | A CA of the caller's own (not a set's), parsed; kept for the life of the firmware. Never NULL: a text that cannot be read gives the chain that trusts no server (one `W`). |
| `cert_manager_trust(chain)` | Names the CA for THIS task's next connection (NULL = the built-in bundle) and clears what the last check on this task found. |
| `cert_manager_attach(conf)` | The function a client gives esp-tls as `crt_bundle_attach`: puts the check on the connection, with the CA named by `cert_manager_trust()`. |
| `cert_manager_attach_chain(conf, chain)` | The same with the CA given in the call, for a client whose connections are opened on a task of its own (esp-mqtt). |
| `cert_manager_check_flags()` | What the last check on this task found: the TLS library's `MBEDTLS_X509_BADCERT_*` flags of every certificate of the chain, 0 = nothing. |
| `cert_manager_dates(out)` | Whether a certificate's dates are judged right now, and the firmware's floor day as `YYYY-MM-DD`. |

## HTTP (HTTP_API.md §6g): NO read-back by design

| Route | Method | Behavior |
|---|---|---|
| `/api/certs` | GET | `{"sets":[{"name":"bench","ca":true,"cert":false,"key":false}],"dates":{"judged":true,"floor":"2026-12-07"}}`. `dates` (2026-12-08): `judged` = the clock is set, so a server certificate's dates are checked; `false` = they are not, except against `floor`, the day before this firmware was built (a certificate that ran out before it is refused either way). |
| `/api/certs/upload?set=X` | POST (multipart) | the legacy HTML-form path: fields `ca` / `client_cert` / `client_key`, any subset, one request; each part PEM-validated |
| `/api/certs/upload?set=X&type=ca\|cert\|key` | POST (raw) | one PEM body ≤8 KB per request |
| `/api/certs?set=X` | DELETE | whole set |

Multipart parts are STAGED in PSRAM during the parse and stored only
after the request body is fully consumed (the proven api_http_fs
pattern): flash writes from inside the parse loop crashed the device
(heap fault during a concurrent littlefs read; found on the bench,
2026-07-04).

Key material never leaves the device through this surface. v1 trust
note: the generic `/api/fs` browser can still reach `/data/certs`,
same AP-trust model as the rest of the API; revisit with the auth story.

## Decided semantics

- Set names `[a-z0-9_-]{1,24}` (pure validator: traversal-proof by
  construction, host-tested 6/6).
- Files written via `filesystem_write` (atomic temp+rename); every
  upload/delete rescans and **orphans** (never frees) the affected PSRAM
  cache, borrowed pointers (esp-mqtt's TLS config does not copy) must
  stay valid until reboot; freeing would be a use-after-free at the next
  handshake. Bounded leak per config operation: the legacy-proven trade.
- **Eager cache (2026-09-19).** Every present part of every set is read
  into PSRAM by the rescan, at `cert_manager_start()` (main task) and
  after each upload/delete (httpd task), both internal-stack contexts,
  so a consumer's first `cert_manager_get()` is never a flash read on
  ITS stack. Found on the bench: the data_destinations poster (PSRAM
  stack, like the ha_webhooks poster) hit `assert failed:
  spi_flash_disable_interrupts_caches_and_other_cpu cache_utils.c:126` on
  its first HTTPS delivery with a cert set (§2: littlefs reads disable
  the cache). The lazy path still exists for a part that appears without
  a rescan, but refuses (`ESP_ERR_INVALID_STATE` + a `W`) when the
  caller's stack is in external RAM (`esp_ptr_external_ram`). Worst case
  10 × 3 × 8 KB PSRAM; typically one 2 KB CA.
- Legacy on-disk layout AND multipart field names preserved
  (`ca.pem`/`client.crt`/`client.key`; form fields
  `ca`/`client_cert`/`client_key`), so migrated devices keep their sets
  and existing UI form posts keep working.

## The certificate check of the TLS clients (2026-12-08)

The EU cybersecurity list's item C6. Every TLS client of this firmware that
verifies its server goes through one callback here
(`cert_manager_verify.c`), put on the connection through esp-tls's
`crt_bundle_attach` hook (the hook wins over an explicit CA in esp-tls,
esp_http_client and esp-mqtt): `http_client_manager` (the pushes to Home
Assistant, the data destinations, the update server) and `mqtt_manager`
(the broker). With the built-in bundle it stands in front of the bundle's
own callback and calls it; with a CA it gives the library the parsed chain.
It does three things the TLS library alone does not.

**The dates, and a unit without a clock.** A certificate's dates are checked
(`CONFIG_MBEDTLS_HAVE_TIME_DATE=y`; before that day they were not, IDF's
default). The library compares every certificate of the chain, the root
included, with the system clock, and a unit that started without a clock is
in 1970: it would refuse every server as "not valid yet", the update server
too. The rule (Ali, 2026-12-08: "check once the clock is set"):

| The unit's clock | A certificate's dates |
|---|---|
| set (`rtc_manager_time_valid()`: the RTC chip, an internet time sync or a manual set), and not before the floor day | judged: one that has run out and one that is not valid yet are refused |
| not set, or set to a day before the floor | not judged, except that a certificate whose last day is before the floor is refused as expired |

The **floor day** is the day in the image's description
(`esp_app_get_description()->date`) minus one: the firmware cannot be
running before it was built, so a certificate that had run out by then has
run out now, whatever the clock says. Minus one because that date is the
build PC's local date and a certificate's dates are UTC. No function stops
working on a unit without a clock, and the name and the chain are checked
either way. The log says it once per boot (`W cert_manager: the clock is
not set: a certificate's dates are not judged until it is (one that ran out
before 2026-12-07 is still refused)`), `dates` of `GET /api/certs` says it
to a program, and the web interface's Certificates card carries a note while
it holds. The rule itself is pure (`cert_manager_dates.c`: the day numbers,
the build day, `cm_clock_usable()`, `cm_dates_with_clock()`,
`cm_dates_without_clock()`; host tested).

The callback judges the dates itself in both rows, from ONE reading of the
clock per certificate, and replaces what the library said about them. The
library reads the clock once, before it checks the chain's signatures, and
calls the callback after (how long that takes was not measured): when a boot's
first time sync falls in between, its "not valid yet" was measured against
1970 while the clock is right by the time the callback asks. Left standing,
that is one refusal as `cert_future` on a boot without a clock (the update
check would show it until its next run). Found by review on 2026-12-08, not
seen on a unit.

**A CA that is there and cannot be read refuses every server.** A set's CA
that does not parse as a certificate (the upload validates the PEM frame,
not what is in it), that does not load, or for which there is no memory
right now, comes down to a chain that trusts no server: `cert_manager_ca_chain()`
returns it like any other chain, the connection gets an empty CA and a
callback that marks every certificate "not trusted", and the handshake
ends with `-0x2700`, flags `0x8` (`cert_untrusted`). The built-in bundle
never takes a named CA's place: the owner named a CA so that nothing else
is trusted, and a push to an address by IP does not compare the name, so
under the bundle any publicly issued certificate would pass there. The log
says it once per set change (`W cert_manager: certificate set 'home': its
CA does not parse as a certificate (-0x2180): the servers that use the set
are refused until it can be read`). A set that is missing or holds no CA
is the caller's to decide, as before: `http_client_manager` and
`mqtt_manager` use the bundle then (a set may hold a client certificate
only, for a public server that asks for one). The first build of this
check (the same day) used the bundle for a CA that did not parse as well;
the review found it before any commit.

**Why the check said no.** esp-tls of IDF 6.1 does not hand the check's
flags over for a handshake that failed (it asks for the peer certificate
first, and there is none before the handshake is done). The callback sees
them for every certificate of the chain and keeps them for the task that
connects; `cert_manager_check_flags()` returns them on that task.
`http_client_manager` turns them into a reason word (`cert_name`,
`cert_untrusted`, `cert_expired`, `cert_future`), `mqtt_manager` into the
sentence of its `W` line.

Both the CA named for a connection and the flags are per TASK (`__thread`,
the first use of it in this firmware: the two variables are 8 bytes, which the
port rounds up to 16 on every task's stack; `.flash.tdata` in the map file): a
connection is set up and checked on the task that opens it, so two tasks
never see each other's. A client names its CA right before it connects
(`cert_manager_trust()`), on the task that connects.

What to know:

- **A parsed chain is never freed**, like the PEM cache it is made from: a
  connection that is being set up may hold it. Every upload or delete, of
  any set, leaves the parsed chains of ALL sets behind (the registry is
  scanned again and every cache dropped, the PEM cache the same way): a few
  KB of PSRAM a set, estimated, until the next restart.
- **A set whose CA cannot be read is tried again at every connection**
  (a moment without memory passes; how long a failing parse takes was not
  timed). The `W` line comes once per set change.
- **`CONFIG_MBEDTLS_DYNAMIC_FREE_CA_CERT` must stay off** (it is: the
  dynamic buffers are not used). It frees a configuration's CA after the
  first handshake, and a parsed chain here is shared by every connection
  of its set. `cert_manager_verify.c` stops the build if it is on.
- **A clock that is wrong but plausible is believed.** The time sync is not
  authenticated: whoever can answer the unit's time request can set its
  clock, forward (every certificate reads as expired: pushes stop, nothing
  is disclosed) or back to any day from the floor on (a certificate that ran
  out after the firmware was built reads as valid again). The floor is what
  bounds the second case; an authenticated time source would close it and
  is not built.
- **Not through this check:** a request of `http_client_manager` with a CA
  of its own in the request (`ca_pem`: esp-tls's own path, nothing in the
  tree uses it), and the Tailscale relay connection (`microlink`), which
  does not verify the relay's certificate at all (its payload is the VPN's
  own encryption).

Proven on the bench unit by `.\test.ps1 tlsout` (the dates with the clock
set and with the clock manager off, the name and the root without a clock,
the broker's lines, a set whose CA cannot be read, the built-in bundle
against a public server with and without a clock) and `.\test.ps1
pushfail` (the reason words); the measurements are in the firmware repo's
`testing/tlsout.md`.

## Consumer example (how mqtt_manager uses it)

`cert_set` setting non-empty + `mqtts://` URL → CA from the set (and
client cert+key when both present → mutual TLS), falling back to
`ca_file`, then the built-in bundle, when the set is missing or holds no
CA (a CA that is there and cannot be read refuses the broker, see above).
**Live-verified 2026-07-04, both
modes**: bench CA + mosquitto TLS :8883 on rpi001, server-auth
(`cert_set 'bench'`, CA only) AND **full mutual TLS** (`cert_set
'mtls'`: one multipart POST carried ca+client_cert+client_key, the
broker enforced `require_certificate true`, device connected,
client cert presented and CA-validated on both ends).

## Files

- `cert_manager.c`: registry, filesystem I/O, PSRAM cache, a set's
  parsed CA.
- `cert_manager_policy.c`: PURE names/parts/PEM validation (host-tested).
- `cert_manager_dates.c`: PURE day numbers, the build day and the date rule
  of a unit without a clock (host-tested).
- `cert_manager_verify.c`: the certificate check of the TLS clients.
- `cert_manager_http.c`: the routes.

## Memory

≤10 sets × 3 parts × ≤8 KB PSRAM, loaded lazily (typical: one CA ≈
2 KB); registry ~1 KB PSRAM `.bss`; 8 KB PSRAM upload staging. (estimated)
A parsed CA: the library's certificate structure in PSRAM, per set that a
client uses. The check itself holds no buffer; its two per-task variables
cost 16 bytes on each task's stack (measured in the map file, 2026-12-08).
