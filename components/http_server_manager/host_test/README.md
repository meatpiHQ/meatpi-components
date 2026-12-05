# http_server_manager: host unit tests

The component's pure logic (no running httpd, no VFS), IDF `linux` target:
the asset match (`http_server_manager_match.c`), the admin password
(`_auth.c`, `_session.c`, `_crypto.c`, `_migrate.c`), the flash audit
(`_audit_core.c`), the app tokens (`_token_core.c`), the route matching
(`_route.c`) and HTTPS (`_tls_core.c`). Run via `.\test.ps1 host http_server_manager` or manually per
`components/TESTBENCH.md` §4. cJSON (the settings document of
`_migrate.c`) comes from the registry (`main/idf_component.yml`), mbedtls
(the PSA calls of `_crypto.c`) from the IDF.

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

## The admin password (23 tests, 2026-12-04)

The pure half of the password's gate: what a request presents, where it
comes from, the logins and the delay (the clock is handed in), the two
hash functions against published vectors, and the settings document
between its versions.

| Case | What it proves |
|---|---|
| header: Bearer and Basic | the one secret of an `Authorization` header: a Bearer value, the password part of Basic with any user name, a password with a colon in it |
| header: nothing presented | no header, another scheme, base64 that is none, a secret that does not fit: no secret |
| cookies by name | the cookie of a name among others; a name that is only the tail of another's is not it; a second cookie of the name is found too |
| flat compare | equal and unequal, a difference at the first and at the last byte |
| the rule for a new password | 8 to 64 bytes, no control character, each refusal with its reason |
| what the device asks for | the owner's choice: nothing until the switch is on and a password is stored; a build with the first-use rules: the switch has no say, a stored password is asked for, and without one the device waits for the first |
| the setup window | only the routes under `/api/setup/` pass, the prefix with its slash; `/api/setup`, `/api/setups/state`, another route, the console's socket do not; no prefix or no route: nothing passes |
| an address as text | IPv4 as `a.b.c.d`, IPv6 in full |
| the Origin names this host | with and without a port, the scheme's own port, upper case, IPv6 in brackets; another host, another port, `null` |
| behind a reverse proxy | the first `X-Forwarded-Host` stands for the Host |
| the cross-site rule | no browser passes; another site's change, WebSocket and read of a route are refused; the page may be opened from anywhere; the browser's own `same-origin` passes where the names cannot match |
| a login's value | 32 hex digits to 16 bytes and back; anything else is none |
| a login found, dropped, idle | found by its value, its last use moved; gone after a logout and after 3600 s without a request |
| the table full, all dropped | a ninth login takes the place of the one used longest ago; a new password ends all but one |
| three at once, then a growing wait | the waits 0, 0, 1, 2, 4, 8, 16, 32, 64, 64, 64 s; during a wait nothing is judged |
| the right password, and forgetting | the right password clears the count; so do 900 s without a wrong one |
| changing the address buys nothing | a ninth address takes over the row that failed longest ago with its count |
| SHA-256 | the vector "abc" |
| PBKDF2-HMAC-SHA256 | "password"/"salt" with 1, 2 and 4096 rounds, "passwd"/"salt" with 1 round (the vectors of RFC 7914, section 11, and the common SHA-256 ones) |
| version 1: the password leaves the document | the caller gets it, the switch stays, a second pass changes nothing, a dry run takes it out all the same |
| version 1 without a password | an empty one, none, no string: nothing handed out, the key gone |
| version 2, bad arguments | a document of this version is not touched; no document; a password that does not fit the caller's buffer |
| a document that brings a password | refused with the route to use, the password not in the reason; an empty one passes |

The other files of the suite: `test_audit.c` (4), `test_token.c` (5).

## The link credential (2 tests, 2026-12-04)

What `ble_http` shows for a request over a paired Bluetooth link (the
README's "The link credential").

| Case | What it proves |
|---|---|
| the unit itself (`test_auth.c`) | `127.0.0.1` and any `127.x.y.z` as an IPv4-mapped address and `::1` are the unit itself; a client's address on the access point, `128.0.0.1`, an IPv6 address that only ends in `127.0.0.1`, an address that could not be read (all zero) and none at all are not |
| the credential's form (`test_token.c`) | `wcl_` and 32 lowercase hex digits made from 16 bytes; an app token is not one and it is no app token; too short, too long, upper case, a password, nothing: not one |

## HTTPS (6 tests, 2026-12-05, `test_tls.c`)

The pure part of the HTTPS server (`http_server_manager_tls_core.c`; the
README's "HTTPS").

| Case | What it proves |
|---|---|
| when a request in clear is sent on | only when the owner wants it, the HTTPS server runs, the request came in clear and from the home network or the VPN; never with the setting `serve`, never without a server to go to, never an encrypted request, never the unit itself, its access point or the USB link |
| the address from the Host header | `https://` with the request's host and its path and query; the port of the server in clear is dropped whatever it was; an HTTPS port other than 443 is named; an IPv6 host keeps its brackets; a target that is no path (`*`, an absolute address) goes to the page |
| what is no host | an empty header, a host with a blank, a slash, a line end, a user part, a port that is no number, brackets that do not close or a zone name: no address (the caller answers 403); a target with a blank or a control character; no room for the whole address gives nothing, never a part of it; missing arguments |
| the fingerprint as people compare it | 32 pairs of upper case hex digits with 31 colons (95 characters), from the 32 bytes of the SHA-256 |
| an address among the names | `192.168.80.1` as its four bytes; a name, three or five parts, a part above 255, an empty part, a blank behind it are no address |
| the names a certificate may hold | letters, digits, `-`, `.`, `_`, 63 characters at most, no dot or hyphen at either end; a comma, an equals sign, a blank, a star and a colon are refused (they would end a name in the certificate's subject, or are no name) |

## Expected result

```
62 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001 (62 tests; the two rows "what the
device asks for" and "the setup window" were missing from the table until
that day). Serving, ETag/304,
fetch-on-miss and traversal-over-HTTP are covered on-target by
`../test_apps`.
