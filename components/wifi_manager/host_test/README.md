# wifi_manager: host unit tests

Pure selection/failure-memory suite (`wifi_manager_select.c` only: no esp_wifi),
IDF `linux` target. Run via `.\test.ps1 host` or manually per
`components/TESTBENCH.md` §4.

## What is covered (40 tests)

| Case | What it proves |
|---|---|
| scan prefers primary | primary wins whenever visible, regardless of scan order |
| falls back in priority order | primary absent → fallback1 beats fallback2 |
| skips failed candidate | an entry whose last 3 attempts failed yields to a visible clean fallback |
| all failed keeps trying, round-robin | never defer: when every visible entry failed they alternate every cycle |
| clean alternative always first | a clean entry beats a failed one every cycle, for as long as it takes |
| nothing present returns none | no configured network visible → defer, don't guess |
| deprioritised after threshold + fade | 3 strikes deprioritise; the memory fades after `WM_FAIL_MEMORY_MS` |
| faded streak starts over | old strikes do not add up with a new one after the fade |
| success clears failures | one good connect resets an entry's strikes |
| deprioritise at once | a failed roam trial needs one strike; later strikes keep counting |
| sequential rotates and wraps | no-scan path round-robins 0→1→2→0 |
| sequential skips failed | rotation hops over entries that failed lately |
| sequential all failed rotates anyway | rotation degrades to "try them all in turn", never to silence |
| single network keeps trying | one SSID, rejected: returned every cycle (the drive-home case) |
| roam better available | migrate to a visible clean preferred entry; not to one that rejected us until the memory fades |
| duplicate SSID entries independent | same name, two passwords: strikes on one never block the other |
| roam never to same SSID | the same name as the working connection is the same AP: stay |
| parse / netmask / backoff / AP-client pause | unchanged helpers |
| the search interval (2026-11-18) | `sta_search_interval_s` as the cap of the backoff: seconds to loops, the curve up to 300 s and to 3600 s, a 10 s interval, a huge retry count |
| trial (10 cases, `test_trial.c`) | the connection trial's pure machine (2026-10-06): the address verdict, a wrong password by reason, not found / refused, the address and total budgets, a busy station lets go first, a letting-go that never comes, bad credentials and a second run refused, foreign events, the clock wrap |
| trial channel hint kept and bounded | the scan row's channel rides the trial (2026-10-08); 14 or 0 means all channels; a busy station still lets go first |
| the setup window's access point (2 cases, `test_setup.c`, 2026-12-04) | `wm_setup_shape` (`wifi_manager_setup.c`, a build with the first-use rules): whatever the stored mode was (off, station only), the device opens its access point, WPA3, one client, not hidden, no stored station; the name, the password, the channel, the address and the 40 MHz choice stay as stored; no configuration at all does not crash |
| three cases this table did not name until 2026-12-05 | `test_sequential_first_pick_is_primary` (the first blind pick is the primary), `test_vpn_pause_applies` (the VPN pause follows the connected network's own flag, never without a station session or past the configured list), `test_ssid_list_has` (a name in a comma list: whole names only, blanks around the commas, no case folding, empty entries skipped) |

## Expected result

```
40 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001. The radio/event integration of the
same logic (real auth failures, real reconnects) is covered by
`../test_apps_hil` on the bench.
