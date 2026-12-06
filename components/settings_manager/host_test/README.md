# settings_manager: host unit tests

Pure-logic suite (IDF `linux` target, no hardware). Run via
`.\test.ps1 host settings_manager` (or `.\test.ps1 host` for all suites, on
rpi001) or manually per `components/TESTBENCH.md` §4.

## What is covered (68 tests)

| Area | Cases | What they prove |
|---|---|---|
| Schema validation (`test_schema.c`, 23) | valid object accepted; missing `required` / wrong type / out-of-range int / non-int / enum non-member / overlong string rejected (with error text); number+enum+bool accepted; `format:"file"` present vs missing; unknown keys allowed; defaults collected. Bounded arrays (9): array of objects accepted; over `maxItems` rejected; a bad item field rejected with its index; an item's missing `required` and `enum` enforced; scalar items checked; an array without `maxItems` is a schema error; a non-array rejected; an array default collected | the JSON-Schema subset behaves exactly as documented in the component README |
| Registry: rev 2 contract (`test_registry.c`, 21) | `set()` never calls `on_apply`; `changed` flag + write dedup; `defaults_json` whole-object override; schema defaults primary; migrate happy path / migrate failure / invalid migrate result / missing hook → defaults; `on_apply` failure → retry with defaults (degraded); defaults also fail → unconfigured, boot continues; bad `defaults_json` rejected at register; register-after-start rejected; PUT is full-replace not merge. Backup and restore (8): the export's shape and versions; a restore of the same version persists; an older backup migrates; a newer one is rejected; a dry run validates and persists nothing; an unknown component is not found; an identical restore reports unchanged; the pending-reboot flag through its life | Coding Standard §4.2/§4.3 reboot-to-apply and boot-fallback semantics |
| Codec (`test_codec.c`, 4) | CRC-32 known vector; envelope encode/decode roundtrip; tamper detected; malformed rejected | §4.4 integrity guarantees |
| Field-table schema generator (`test_fields.c`, 10) | generated keywords (enum/minLength/maxLength/max); validator roundtrip accept+reject; defaults collected; duplicate/empty keys rejected; `required` emitted + enforced; the array schema's shape, its validator roundtrip and its defaults; `SETTINGS_JSON` stringizing; malformed array tables rejected | rev 2.2 / 2.5 table authoring produces the same schema semantics |
| The superblock probe (`test_lfs.c`, 2) | erased flash, our own filesystem and the factory firmware's told apart; another filesystem and bad input | the mount formats what is not ours without a loud error |
| A document that nests too deep, and the compare (`test_json.c`, 8, 2026-12-03) | the depth count (a scalar is 0, `{"a":1}` is 1); the bound holds at 12, 13 and 60 levels; `sm_json_equal()` agrees with `cJSON_Compare()` on 22 pairs of documents, each tried in both directions (member order, the case of a name, array order and length, `1.0` against `1`, a string against a number, null, booleans, an object against an array, nested objects, a missing and an extra member), and differs from it in one place that is pinned: an object that holds a name twice is not equal to one that holds it once; a pair of 60 levels compares at once (the library's compare would need 2^60 steps: the test would not end); a `set` of 13 levels is refused with `settings nested deeper than 12 levels` and nothing is saved; a `set` of exactly 12 levels is taken and the same document again reports unchanged; a `restore` of 13 levels is refused; a stored file of 13 levels falls back to defaults at boot | the bound of README "Constraints & limitations" and the compare of README "Settings" (CVE-2026-67216 of cJSON) |

## Expected result

```
68 Tests 0 Failures 0 Ignored
OK
```

The ELF does not exit afterwards (FreeRTOS POSIX port): the runner kills it
and judges by the summary line. Any `:FAIL` line or a lower test count is a
failure. Last verified green: 2026-12-03 on rpi001.
