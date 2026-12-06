# api_http: host unit suite

Compiles ONLY the pure utility layer (`api_http_util.c`: no
esp_http_server dependency) on the IDF **linux** target. Runs on the bench
Pi via `.\test.ps1 host` (or manually: `idf.py --preview set-target linux &&
idf.py build && ./build/api_http_host_test.elf`).

## What is covered (18 tests)

- Password redaction: every `*_password` string key → `""`; non-suffix keys
  (`password_hint`) and non-password fields untouched.
- Unredaction (PUT semantics): `""` password restored from the stored
  object; a real new value passes through; no stored value → `""` stands.
- Settings route parsing: `/api/settings/<name>` and `<name>/schema`;
  rejects empty name, extra segments, bare `/schema`, wrong prefix, and
  name-buffer overflow.
- Log level mapping: all six names → `esp_log_level_t`; unknown/NULL
  rejected.
- The secrets named by component and key (six tests, 2026-12-03): the
  webhook addresses of `ha_webhooks` and the SIM PIN of `espnetlink` read
  `""`; the same keys in another component, or with no component given,
  stay readable; a secret number (the Bluetooth passkey) reads `null` and
  the stored number is never in the text; on the way back `null` keeps the
  stored passkey, a number (0 included) is a new one, an absent key is not
  put in, and `null` on a key that is no secret stays `null`; an address
  served as `""` comes back as it was stored, a typed one replaces it, an
  absent one is not put back; read and save untouched gives the stored
  document.
- Five more that this page did not name until 2026-12-05: the WireGuard
  keys (`test_redact_wireguard_keys`), the secrets inside array items,
  hidden and restored by the item's name or by its index
  (`test_redact_array_items`, `test_unredact_array_items_by_name`,
  `test_unredact_array_items_by_index`), and the bridge a jack belongs to
  for the data-path routes (`test_bridge_for_jack`: either side matches,
  the first enabled bridge wins, a parked bridge and one without
  `enabled` do not count).

## Expected result

```
18 Tests 0 Failures 0 Ignored
OK
```

Last verified green: 2026-12-05 on rpi001.

(The FreeRTOS POSIX ELF never exits by itself: the runner judges by the
Unity summary line, same as the other host suites.)
