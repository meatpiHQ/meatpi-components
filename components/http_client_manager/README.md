# http_client_manager: the HTTP(S) client owner (service)

Rewrite of the legacy `https_client_mgr`: the one way components do
HTTP-client work, synchronous request/response, TLS via cert_manager
sets, auth helpers, and atomic download-to-filesystem. Consumers:
autopid cloud posts, web-asset fetch-on-miss, future integrations.

## Thread-safety model (the point of the "manager")

Every request builds its own `esp_http_client` instance on the CALLER's
task (zero shared mutable state between requests) and a counting
semaphore caps concurrency at 4 so many tasks can't exhaust sockets/TLS
heap (excess callers briefly block). Any task may call any API.

The one exception is a connection that stays open (2026-12-16, below): it
belongs to ONE task, the caller whose requests carry it. The limiter counts
requests under way, not connections held.

**Caller contract** (each clause was earned on the bench):

- Calls are SYNCHRONOUS (seconds under bad networks): ordinary tasks
  only: never ISRs, timer callbacks, or handler contexts that must not
  block (mqtt/imu/battery callbacks included).
- `https://` runs the mbedTLS handshake on YOUR stack: budget **≥8 KB**
  (a 4 KB caller stack-overflowed and panicked, live-found). The figure
  is `HTTP_CLIENT_MANAGER_TLS_STACK_MIN` in the header: a caller checks
  its task against it at build time with a `_Static_assert` (the
  `http.post` action does, against the event manager's worker stack).
  Since 2026-12-10 that action is of the class `net` for a rule that runs
  while the unit sleeps (event_manager's README): the post is kept and sent
  after a short wake once an uplink is there (`output()` reads
  `dev_status_manager`'s network bits, the reason for the new
  `PRIV_REQUIRES dev_status_manager`).
  **Measured 2026-11-16** on that worker (IDF 6.1, the stack's high-water
  mark, of which 1.1 KB are the worker's own frames): a plain `http://`
  post 2.7 KB, an `https://` post 4.3 KB with an RSA chain and 4.5 KB
  with an ECDSA chain. The 4 KB that panicked here once did so again in
  the field: the event manager's workers had 4 KB, and a rule's first
  https post reset the device (GitHub issue 1067; 16 KB since).
- `download()` is stack-agnostic: ALL media writes run on filesystem's
  internal-stack async-pipe writer task, so PSRAM-stack callers are
  fine. (The first, staged implementation crashed a PSRAM-stack caller
  in the spi_flash cache-off assert: the pipelined design removed the
  hazard instead of guarding it.)

## API

| Call | Behavior |
|---|---|
| `http_client_manager_init()` | Log descriptor + the limiter. |
| `_request(req, *out)` | Full-control request: method, body, content type, auth, extra headers, TLS options, timeout, response cap. HTTP 4xx/5xx = ESP_OK with `status_code` set; transport failure = error. |
| `_get(url, *out)` / `_post(url, body, len, ct, *out)` | Conveniences. |
| `_download(url, save_path, progress_cb)` | **STREAMED, no size limit** beyond free space: the caller receives into a PSRAM buffer and feeds filesystem's ASYNC PIPE (2×32 KB slots + its internal-stack writer task), network RX and media writes overlap (meatpi's "fast writing while continuously reading"). Atomic via the temp+rename stream: a broken download never leaves a torn file. One at a time. **Measured: 8 MB → /sd in 16.2 s (505 KB/s, WiFi-bound; SD writes fully hidden), md5-identical round trip.** |
| `_stream(req, cb, ctx, *info)` | 2026-10-18 (fw_update's manifest and image): a GET whose body goes to `cb->on_data` chunk by chunk (4 KB PSRAM, no cap); `cb->on_headers(status, content_length)` may stop it before a byte (`ESP_ERR_INVALID_RESPONSE`); `info` carries the final status, the Content-Length, the bytes received, `complete` (the body ended where the server said), the hops and the `ETag`. `extra_headers` carries an `If-None-Match`; a 304 is ESP_OK with no body. |
| `_upload(req, chunk, progress, ctx, *info)` | 2026-10-19 (the firmware image fw_update pushes into the ESPNetLink dongle): a POST (or PUT) of a memory body in pieces of `chunk` bytes (0 = 8 KB) with the Content-Length announced at the open, `progress(ctx, sent, total)` after every piece (return false to stop: `info->aborted`), the answer read into `info->body` (255 bytes). No redirect. The request's timeout bounds every write and the wait for the answer (a peer that verifies the image before answering needs tens of seconds). |
| `_keep_close(keep)` / `_keep_tidy(keep)` / `_keep_info(keep, *out)` | 2026-12-16: the connection a caller keeps open between its requests (the request field `keep`, "A connection that stays open"): close it; close it when it is of no more use; is it open, and the counters. The first two from the owner's task only. |
| `_free(resp)` | Release the PSRAM response buffer. |
| `_fail_reason(err, *fail)` / `_fail_reason_str(reason)` / `_fail_code(*fail, out, cap)` | 2026-11-22: what a request that failed came down to, from the response's `fail` (below): the reason, its word for an API field or a log line, and a code for support. Pure. |
| `_stats(*out)` | requests / failures / bytes_rx. |

Responses are capped (default 16 KB, `max_response` up to 256 KB):
the legacy read unbounded bodies to heap; this one can't be OOM'd by a
fat endpoint. `http_client_response_t.truncated` (2026-10-18) says the body
went on past the cap.

**Where the request went (2026-11-14).** The response also carries the two
ends of the connection, read from its socket once the headers were in:
`conn_known` (the two below are valid), `peer_private` (the server's
address is not routed on the internet: 10/8, 172.16/12, 192.168/16,
100.64/10, 169.254/16, IPv6 unique-local and link-local, an IPv4-mapped
address by the IPv4 rule) and `local_ip4` (the device's own IPv4 the
request left from, network byte order, 0 when it is not an IPv4
connection). `ha_webhooks` takes settings from the reply to a push only
where it would take a registration, and asks with these (its
`HTTP_API.md`, "Settings in the reply to a push"). The classification is
pure (`hc_ip4_private()`, `hc_ip6_private()`, host tested); the socket read
is `http_client_manager_conn.c`. The streamed GET, the download and the
upload do not fill them.

## A connection that stays open (2026-12-16)

A request opens a connection, sends, reads the reply and closes it. Over
https the handshake that comes with that is most of the time a small request
takes: a Home Assistant webhook set to one second arrived every 2.9 s
(GitHub issue 1042; measured on the bench unit against a P-256 certificate
under two P-384 authorities: about 1.9 s a push, and the poster's pause of a
second). A caller that sends to the same place again and again can keep the
connection: it gives the request a `keep`, an `http_client_keep_t` in static
storage (PSRAM is fine), zeroed. `ha_webhooks` and `data_destinations` do.

```c
static http_client_keep_t s_keep EXT_RAM_BSS_ATTR;

http_client_request_t req = { .url = url, .method = HTTP_CLIENT_POST,
                              .body = body, .body_len = len, .keep = &s_keep };
http_client_manager_request(&req, &resp);   /* the same task every time */
...
http_client_manager_keep_tidy(&s_keep);     /* now and then in between    */
http_client_manager_keep_close(&s_keep);    /* nothing more to send       */
```

What holds for it:

- **`request()` only, and not for a GET** (a redirect may move a GET to
  another host). A `NULL` `keep` is the request as it always was.
- **A held connection is used when it is the same request again**: the same
  address, method, headers, credentials and certificate set, over the same
  network (the default interface and its address, and the connection's own
  address still on an interface), idle for 65 s at most, and not closed by the
  server. Anything else closes it and opens a new one. A certificate set whose
  CA was replaced counts as another one. What identifies the request is a
  64-bit print (`hc_keep_print()`), not its text. The print and the network
  are taken once, BEFORE the request (`hc_keep_for()`): taken after the reply
  they would put a CA that was replaced meanwhile on the connection the old
  one had let in (found by the bench on 2026-12-16, leg k12).
- **It is held when the server allows it** (`Connection: close` is
  respected), the reply was read to its end (a body over `max_response`
  closes it) and had a status.
- **A dead connection costs no request.** A server closes an idle connection
  sooner or later, and a router or a mobile network may forget one without a
  word to either end. A request that meets such a connection before a byte of
  the reply is sent again on a new one, which has the whole `timeout_ms` (with
  the rest of it one in nine lost the request over LTE, where a handshake
  takes 4.4 s of a webhook's six; 2026-12-17). Such a request takes up to
  half of its timeout longer. What
  tells "gone" from "slow" is the far end's TCP: when it acknowledged any of
  the request in time, somebody is there and is waited for; when it did not,
  nobody is. lwIP offers no socket call for that, so `acked()` reads the
  connection's control block in lwIP's own task (`esp_netif_tcpip_exec()`).
- **"In time" is learned.** 2 s (a third of the timeout when that is less), or
  three times what a reply takes on this slot, half the timeout at most
  (`hc_keep_ack_ms()`, `hc_keep_note_reply()`: a slow reply counts at once,
  quick ones bit by bit). A fixed 2 s called a live connection dead over the
  LTE of an ESPNetLink, where a round trip takes a second, and the request
  went twice (2026-12-17, legs k15 and k16).
- **A request may arrive twice**, in two cases: the server takes it and closes
  the connection without an answer (it stopped in that moment), or the network
  says nothing for the time above and delivers after all. Nobody can tell
  either from a request the server never read.
- **A network that drops idle connections** is learned: two held connections
  in a row dead without a word, and none is held for half a minute (one I
  line); each time the next one is dead too the pause is twice as long, up to
  ten minutes. Ten minutes at once was too much for a mobile network that
  stalled for some seconds right after it had lost a connection.
  A request then costs what it did before, and no wait on top. That counts for
  the network and the address it was learned on: home again on the WiFi the
  connection is held at once.
- **`info.lasting`** says that the last request went out on a connection that
  was open already. A server that closes an idle connection sooner than the
  next request comes has every request open a new one; a caller that shortens
  its pause between requests because there is no handshake any more asks this
  first (both posters do).
- **Closing is the owner's business.** Nothing closes a held connection by
  itself: call `_keep_tidy()` now and then (it closes one the server closed or
  that was idle for too long) and `_keep_close()` when there is nothing more to
  send, before the radios go down for sleep, when the target changes.

The decisions are pure and host tested (`http_client_manager_keep_core.c`);
the socket, lwIP and `esp_http_client` are `http_client_manager_keep.c`. The
failures above, one far end each: `.\test.ps1 keepopen` in the firmware repo
(`testing/keepopen.md`).

TLS session resumption is not used: a connection that has to be opened again
makes the full handshake.

**Every connection sends at once (`TCP_NODELAY`, 2026-12-17)**, held or not,
for every request of the manager: the end of the handshake, the request's head
and its body are small pieces, and TCP held each back until the far end had
acknowledged the one before. At home that is nothing; over LTE with 0.96 s
there and back a push on an open connection took 1.92 s instead of one round
trip, seen in a capture at the server. Set when the connection is up
(`send_at_once()`, on `HTTP_EVENT_ON_CONNECTED`): esp-tls offers no setting for
it, and the socket does not exist sooner.

## Why a request failed (2026-11-22)

esp_http_client answers `ESP_ERR_HTTP_CONNECT` for every connection that
does not open: a name that was not found, a port nothing listens on, a far
end that closes the TLS handshake, a certificate that is not accepted. A
field report of that day (a webhook whose far end closed the handshake)
could only be read from the device log's `mbedtls_ssl_handshake returned
-0x7280`. What tells the cases apart is kept by esp-tls beside the error,
and `request()` now hands it back: a failed request's response is zeroed
but for `status_code` -1 and `fail` (`http_client_fail_t`): esp-tls's own
code, the TLS library's code as a positive number, the certificate check's
flags, the socket's errno, and whether the connection was open when it
failed. It is read from the client just before the cleanup
(`hc_fail_read()`, `http_client_manager_conn.c`); the reading clears
esp-tls's record.

`http_client_manager_fail_reason()` turns it into one of these
(`http_client_manager_fail.c`, pure, host tested; the numbers it works with
are pinned to the libraries' macros by `_Static_assert` in
`http_client_manager_conn.c`). Measured on the bench unit, IDF 6.1
(`.\test.ps1 pushfail`):

| The far end | What esp-tls kept | Reason (`_fail_reason_str`) | `_fail_code` |
|---|---|---|---|
| A name that does not exist | `ESP_ERR_ESP_TLS_CANNOT_RESOLVE_HOSTNAME` | `dns` | `esp-tls 0x8001` |
| A port nothing listens on | `..._FAILED_CONNECT_TO_HOST`, errno 104 | `no_answer` | `esp-tls 0x8004 errno 104` |
| An address nobody has | `..._CONNECTION_TIMEOUT` | `no_answer` | `esp-tls 0x8006` |
| Closes the connection after the hello, no alert (the field report; also what Home Assistant's own TLS end does when it refuses a hello) | handshake `-0x7280` | `tls_closed` | `tls -0x7280` |
| Answers the hello with an alert | handshake `-0x7780` | `tls_refused` | `tls -0x7780` |
| A port that speaks plain http | handshake `-0x7200` | `not_https` | `tls -0x7200` |
| A certificate under a root the built-in bundle does not hold | handshake `-0x3000` | `cert_untrusted` | `tls -0x3000` |
| With a certificate set, a chain that does not end at the set's CA | handshake `-0x2700`, flag `0x8` | `cert_untrusted` | `tls -0x2700 flags 0x8` |
| With a certificate set whose CA cannot be read (it does not parse, it does not load): any server | handshake `-0x2700`, flag `0x8` | `cert_untrusted` | `tls -0x2700 flags 0x8` |
| A certificate for another name than the one in the address | handshake `-0x2700`, flag `0x4` | `cert_name` | `tls -0x2700 flags 0x4` |
| A certificate that has run out (the clock set) | handshake `-0x2700`, flag `0x1` | `cert_expired` | `tls -0x2700 flags 0x1` |
| A certificate that is not valid yet (the clock set) | handshake `-0x2700`, flag `0x200` | `cert_future` | `tls -0x2700 flags 0x200` |
| The certificate check said no for another reason, or kept no flags | handshake `-0x2700` | `cert` | `tls -0x2700` (with the flags, when there are any) |
| Any other handshake failure | another code | `tls` | `tls -0x....` |
| Took the request and never answered | the connection was open | `no_reply` | (the errno, when there is one) |

Three things to know:

- **The certificate check says which "no" it was (2026-12-08).** Every
  "no" of the check but the bundle's missing root ends the handshake with
  `-0x2700`; what tells them apart is the check's flags, and esp-tls of IDF
  6.1 does not hand them over for a handshake that failed
  (`esp_mbedtls_handshake()` asks `mbedtls_ssl_get_peer_cert()` first, which
  is NULL until the handshake is done, and skips the read). So the check is
  this firmware's own: `cert_manager`'s callback behind esp-tls's
  `crt_bundle_attach` hook, for the built-in bundle and for a certificate
  set alike (`configure_tls()`), which keeps the flags for the task that
  connects. `hc_fail_read()` takes them from there
  (`cert_manager_check_flags()`) when esp-tls has none. Several flags at
  once give ONE reason, in the order a person would fix them: not trusted,
  then the name, then expired, then not valid yet; the code carries all of
  them. Until that day the two cases with a certificate set were one reason,
  `cert`.
- **A certificate's dates are checked (2026-12-08).**
  `CONFIG_MBEDTLS_HAVE_TIME_DATE` is on (it was off, IDF's default: a
  certificate that ran out yesterday, or one that starts tomorrow, was
  taken). A device whose clock is not set would take no certificate at all;
  the rule for it is `cert_manager`'s (its README, "The certificate check of
  the TLS clients"): the dates are not judged until the clock is set, except
  that a certificate that ran out before the firmware was built is refused
  as `cert_expired`. Measured on the bench unit with and without a clock:
  `.\test.ps1 tlsout`.
- **A request with a CA of its own (`ca_pem` in the request) goes esp-tls's
  own way**, not through that check: its dates are judged by the library
  alone (so it fails on a device without a clock) and its refusal has no
  flags (`cert`). Nothing in this tree uses `ca_pem`; a certificate set is
  the way.
- **A request that got no status line** comes back from `request()` as
  ESP_OK with `status_code` -1 (IDF reports the read timeout as "try
  again"); a caller that wants a 2xx sees it as a failure all the same.
  `ha_webhooks` calls it `no_reply`.

The streamed GET, the download and the upload do not fill `fail`.

## Redirects (2026-10-18)

The engine never calls `esp_http_client_perform`, so IDF's own redirect
handling was inert (`disable_auto_redirect` did nothing): a GitHub release
asset, which answers 302 with a 1.2 KB signed Location on another host,
failed. `open_and_fetch()` follows 301, 302, 303, 307 and 308 by hand for a
GET (`hc_redirect_follow`, pure, host-tested): the Location the parser
captured becomes the URL (`esp_http_client_set_redirection`), the connection
is closed and reopened (scheme, host and port may change; the TLS
configuration stays), at most three hops; a POST keeps its 3xx. The client
buffers are 2 KB each way so the hop's request line fits (`HC_BUF_RX` /
`HC_BUF_TX`). `request()`, `stream()` and `download()` share it.

## TLS (priority: `cert_set` > `ca_pem` > bundle)

`cert_set` names a cert_manager set: its CA verifies the server, and a
client cert+key pair (when present) is offered = mutual TLS, the same
model as mqtt_manager. **Live-verified 2026-07-04** against the bench
TLS endpoint (socat + bench CA on rpi001:8443): with `cert_set` →
status 200; without → correctly refused (the bundle doesn't trust the
bench CA).

The bundle stands in for a `cert_set` only when the set is missing or
holds no CA (it may hold a client certificate alone). A CA that is there
and cannot be read refuses every server of the request, with one `W` line
of `cert_manager` (2026-12-08; cert_manager's README, "A CA that is there
and cannot be read"): with `skip_common_name` the bundle would take any
publicly issued certificate in a private CA's place.

`skip_common_name` drops the comparison of the certificate's name, never
the verification of its chain. The callers set it for an `https://`
address by IP (ha_webhooks, data_destinations): a Home Assistant or a
receiver on the LAN whose certificate names a host, such as a Let's
Encrypt certificate for a DuckDNS name reached at `https://192.168.1.10:8123`.
esp-tls prints a W line on every such connection (`skip_common_name=true:
hostname matching and SNI disabled ...`), one per push, which filled the
log ring and the warning count of a device that pushes every 15 s (seen
2026-11-14 with a Home Assistant on SSL). The manager therefore registers
the tag `esp-tls-mbedtls` at ERROR (a quiet tag, log_manager README) and
logs one I line a boot itself: `https to an address by IP: the
certificate's chain is verified, its name is not compared`. A handshake
that fails still logs its E lines (`mbedtls_ssl_handshake returned
-0x2700` for a name or a chain that does not verify). To see esp-tls's own
warnings again: `PUT /api/logs/level {"tag":"esp-tls-mbedtls","level":"warn"}`.
Bench: `.\test.ps1 tlsbyip`.

## Auth helpers (pure, host-tested: 19 tests incl. RFC vectors, the redirect rule, the address classes, why a request failed and the rules of a connection that stays open)

`bearer_token` → `Authorization: Bearer …`; `basic_username/password` →
`Authorization: Basic base64(u:p)` (own tiny base64, RFC 4648 vectors);
`api_key`(+`api_key_header`, default `x-api-key`); plus pre-formatted
`extra_headers`. The legacy's query-string builders and custom signer
were dropped in v1: build the URL yourself; ask if a signer consumer
appears.

## Verified live (2026-07-04, driven via the MQTT bench surface)

GET → `{"status":200,"len":33,…}`; 100 KB download → `/data`,
**byte-identical md5** round trip; HTTPS cert_set both ways (above).
Bench fixtures on rpi001: `wican-http-8080` (python http.server) and
`wican-tls-8443` (socat TLS front) systemd units, files in
`~/wican-http`.

## Files

- `http_client_manager.c`: the engine, the limiter, TLS, the
  streamed GET; its internals are lent to the request and transfer files
  through `http_client_manager_engine.h` (2026-10-19 split: the file had
  crossed 700 lines).
- `http_client_manager_request.c`: `request()`, `get()`, `post()`, `free()`
  (2026-12-16, moved out of the engine file).
- `http_client_manager_keep.c`: the connection that stays open between a
  caller's requests: is it still good, the request on it, the second try.
- `http_client_manager_keep_core.c`: PURE, its rules (2026-12-16).
- `http_client_manager_download.c`: the atomic download to the filesystem.
- `http_client_manager_upload.c`: the chunked upload with progress.
- `http_client_manager_auth.c`: PURE url/base64/auth/header helpers, the
  redirect rule and the class of an address (private or not).
- `http_client_manager_conn.c`: what became of a request's connection,
  read from the client while it exists: the two ends of it, from its socket
  (2026-11-14), and what esp-tls kept about one that failed (2026-11-22).
- `http_client_manager_fail.c`: PURE, why a request failed: the reason, its
  word, the code for support (2026-11-22).

## Memory (verified against the main sdkconfig)

Nearly everything is PSRAM: response buffers and the 2×32 KB download
ping-pong buffers are explicit PSRAM; mbedTLS sessions (~35–45 KB
per TLS connection incl. the 16 KB/4 KB record buffers) go external via
`CONFIG_MBEDTLS_EXTERNAL_MEM_ALLOC=y`; esp_http_client internals follow
`CONFIG_SPIRAM_USE_MALLOC` (≥128 B → PSRAM). Internal RAM: only lwIP's
per-socket machinery (a few KB), worst case bounded by the 4-slot
limiter at ~10 to 15 KB transient, inside the §12b both-radios envelope.
**A connection that stays open** (2026-12-16, measured on the bench unit, at
rest between two requests, against the same settings with a connection for
each): https 1.2 KB of internal RAM and 36 KB of PSRAM (three of them 3.6 KB
and 109 KB), http 0.85 KB and 4 KB. Besides that one of lwIP's 16 TCP
connections and 24 sockets. The two callers hold three at most (`ha_webhooks`
one, `data_destinations` two). A NEW https connection takes 5.7 KB of internal
RAM from its handshake to the end of its first request; that is the same with
and without this, so the lowest free memory does not move.
One task of its own: the 4 KB internal-stack download writer (owns the
flash/SD writes); requests run on the CALLER's stack (see the caller
contract above).
