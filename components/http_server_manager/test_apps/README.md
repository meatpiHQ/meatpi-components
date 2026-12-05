# http_server_manager: on-target test app

Self-contained: serves on the lwIP **loopback** interface and asserts against
itself with esp_http_client, no network or instruments. Files come through
the `filesystem` component (`/data`); builds against the **main partition
table** (standard rev 2.1 §7). Run:

```powershell
.\test.ps1 target http_server_manager
```

**Erase flash first** when asserting the fetch-on-miss counter: the cached
file persists on LittleFS by design, so a re-run without erasing serves it
locally (`fetches=0`), which is correct cache behavior, but not the
first-run expectation below.

## What is covered

Specific API route beating the wildcard catch-all, the component's own
routes present from init (the app token list, open and empty with the admin
password off), embedded asset serving
with `/` → `/index.html` mapping, filesystem serving through a `/prefix/*`
asset entry, fetch-on-miss (exactly one fetch via the injected stub, second
request served locally, destination written atomically via
`filesystem_write`), 404 for unknown paths, traversal rejected with 400.

Since 2026-12-03 the manager's own route matching (README "Routes are
matched by the manager"): a route that could never be reached is refused at
its registration (the same path and method again, a path behind a wildcard),
a specific route registered before the wildcard of its family answers its
own path, a method no route has is 405 on a route's path and on an unknown
one, a route registered after the start is served, a WebSocket route after
the start is refused, and the table holds exactly the accepted routes. The
three refusals each write an E line in the product; this app asks for them
on purpose and reads the return code, so it silences the component's log
for those calls (the run stays at `errors=0`).

## Expected result: serial markers, in this order (clean flash)

```
REFUSED same=ESP_ERR_HTTPD_HANDLER_EXISTS behind_wildcard=ESP_ERR_HTTPD_HANDLER_EXISTS
PING status=200 body={"pong":true}
TOKENS status=200 body={"auth_enabled":false,"cap":8,"tokens":[]}
INDEX status=200 match=1
FSFILE status=200 body=hello-from-fs
MISS1 status=200 body=fetched-content fetches=1
MISS2 status=200 body=fetched-content fetches=1
NOPE status=404
TRAVERSAL status=400
FAMILY one=200:one other=200:family
METHOD route=405 unknown=405
LATE reg=ESP_OK status=200 body=late
LATEWS reg=ESP_ERR_INVALID_STATE
TABLE used=12 cap=176
PRIO status=200 lent=+10 after=+0
TEST DONE
```

`PRIO` (2026-12-06): a handler runs under the manager's request lock. This
one takes a mutex of its own, a task 10 above it waits for that mutex (the
kernel lends the handler's task that priority, `lent=+10`), the handler
gives the mutex back, and reads its own priority while the request is still
being served: `after=+0`. With a mutex as the request lock the line read
`lent=+10 after=+10` (the kernel takes a lent priority back only when the
task holds no mutex at all) and the server's task stayed up there to the
end of the request. This check withholds `TEST DONE` when it fails and
prints `TEST FAILED: ...` in its place, so the runner sees it (see below:
the runner compares no marker). The table holds one route more for it
(`used=12`).

`Failed to post esp_http_server event` log lines are benign (no default event
loop in this app; tracked in CHECKLIST). Last verified green: 2026-12-06 on
WiCAN Pro (every marker above, `errors=0`; six W lines, all of them the
HTTP server's own for the requests this app has refused on purpose: one
404, one 400, two 405 with their "uri handler execution failed";
`test-reports/2026-12-06_0019_target_http_server_manager.md` in the firmware
repository). The red record of `PRIO`, with a mutex as the request lock:
`test-reports/2026-12-05_2351_target_http_server_manager.md`
(`lent=+10 after=+10`, `TEST FAILED`, the stage FAIL). `TABLE` read `used=7 cap=160` until 2026-12-04: the page's own
login added four routes of the manager (`/api/auth/login`, `logout`, `state`,
`password`) and the table's room went to 176, and this page and the pytest
file were brought in line a day later, when the app was run again.

**The runner's judge is not the markers' judge.** `.\test.ps1 target` passes a
run that reaches `TEST DONE` without a crash; it does not compare the markers
above. Read them. On 2026-11-29 the app reached `TEST DONE` with `FSFILE`,
`MISS1` and `MISS2` at 404 and two E lines: the server task's stack moved to
PSRAM on 2026-10-31, every file it touches goes through the flash worker
since, and this app never started the worker (`flash_jobs_init()`, which main
does). The app starts it now, as main does.
