# http_server_manager: host unit tests

The component's pure logic (no running httpd, no VFS), IDF `linux` target:
the asset match (`http_server_manager_match.c`), the admin password
(`_auth.c`), the flash audit (`_audit_core.c`), the app tokens
(`_token_core.c`) and the route matching (`_route.c`). Run via
`.\test.ps1 host http_server_manager` or manually per
`components/TESTBENCH.md` §4.

## The asset match (11 tests)

| Case | What it proves |
|---|---|
| normalize strips query and fragment | `/a?x=1#y` resolves as `/a` |
| normalize root maps to index | `/` serves `/index.html` |
| normalize rejects traversal | `..` in a URI → 400, never reaches the FS |
| normalize rejects overlong | URI beyond the path cap is refused |
| exact match: first table wins | registration order is the tie-breaker |
| exact match: fs-path entry | non-embedded entries resolve to their `fs_path` |
| prefix match joins remainder | `/web/*` + `/web/icons/x.svg` → `<fs_path>/icons/x.svg` |
| prefix requires remainder | bare `/web` does not match a `/web/*` entry |
| second table reachable | multiple registered asset tables are all searched |
| no match is NULL | unknown path → catch-all 404 path |
| MIME inference | extension → content-type when the entry has none |

## The route matching (11 tests, 2026-12-03)

The manager matches a request against its own table, by the server's rule
(`httpd_uri_match_wildcard`, the same function, linked from
`esp_http_server`). The table of the suite is like the firmware's: exact
routes, one path with two methods, a wildcard behind a specific route, a
template with an optional last character, a route for every method.

| Case | What it proves |
|---|---|
| path of an origin-form target | `/api/status?x=1#frag` → `/api/status`; `/` is a path |
| path of an absolute target | `http://192.168.0.10:80/api/fs/a.txt?raw=1` → `/api/fs/a.txt` (what a proxy sends) |
| a target without a path | a CONNECT target, an empty one, garbage, NULL arguments → no path |
| exact path and method | each method of one path finds its own route; one character more or less is another path |
| the length given is the path | the query behind the length takes no part in the match |
| first registered wins | `/api/fs/list` before `/api/fs/*`; a wildcard of another method is not skipped past |
| wildcard and optional character | `/api/fs/*` takes the bare folder and everything beneath, not the name without its slash; `/api/scripts/?` with and without the slash |
| a route for every method | `HTTP_ANY` answers GET, POST, OPTIONS |
| behind the table | a GET no route took is the asset server's; any other method is 405, on a route's path and on an unknown one |
| empty table, bad arguments | nothing registered: GET to the assets, POST 405; the index is optional |
| a route that could never be reached | the same path and method again, a path behind a wildcard of its method; another method, a wildcard after a specific route and a new path are free |

The other files of the suite: `test_auth.c` (6), `test_audit.c` (4),
`test_token.c` (6).

## Expected result

```
38 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-03 on rpi001 (38 tests). Serving, ETag/304,
fetch-on-miss and traversal-over-HTTP are covered on-target by
`../test_apps`.
