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

## Expected result: serial markers, in this order (clean flash)

```
PING status=200 body={"pong":true}
TOKENS status=200 body={"auth_enabled":false,"cap":8,"tokens":[]}
INDEX status=200 match=1
FSFILE status=200 body=hello-from-fs
MISS1 status=200 body=fetched-content fetches=1
MISS2 status=200 body=fetched-content fetches=1
NOPE status=404
TRAVERSAL status=400
TEST DONE
```

`Failed to post esp_http_server event` log lines are benign (no default event
loop in this app; tracked in CHECKLIST). Last verified green: 2026-11-29 on
WiCAN Pro (every marker above, `errors=0`).

**The runner's judge is not the markers' judge.** `.\test.ps1 target` passes a
run that reaches `TEST DONE` without a crash; it does not compare the markers
above. Read them. On 2026-11-29 the app reached `TEST DONE` with `FSFILE`,
`MISS1` and `MISS2` at 404 and two E lines: the server task's stack moved to
PSRAM on 2026-10-31, every file it touches goes through the flash worker
since, and this app never started the worker (`flash_jobs_init()`, which main
does). The app starts it now, as main does.
