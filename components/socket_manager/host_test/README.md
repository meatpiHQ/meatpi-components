# socket_manager: host unit suite

Compiles ONLY the pure policy layer (`socket_manager_policy.c`: no lwIP)
on the IDF **linux** target. Runs on the bench Pi via
`.\test.ps1 host socket_manager`.

## What is covered (14 tests)

- Backoff progression 1→2→4→8 s with cap (listener-recovery pacing).
- Accept/reject decision at max_clients (accept-then-close policy input).
- Config item parse: code defaults (max_clients 2, keepalive 30 s,
  disabled, `allow_lan` off), name charset rejection, `allow_lan` read
  from an item.
- Cross-item validation: valid sets accepted; duplicate names rejected;
  enabled-port clashes rejected; a DISABLED server may park an enabled
  server's port; max_clients bounds.
- The settings migration from version 1 to 2 (`smp_migrate`, 2026-12-04):
  a server that was switched on stays open to every network, one that was
  switched off gets the new default, a value that is already there is kept,
  a version 2 document and a document without a server list are untouched,
  and something that is not an object is refused.

## Expected result

```
14 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-04 on rpi001.
