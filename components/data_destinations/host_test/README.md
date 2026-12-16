# data_destinations host suite

Covers the PURE modules (`data_destinations_core.c`,
`data_destinations_gate.c`, `data_destinations_keep.c`,
`data_destinations_abrp.c`) only: no IDF glue:

- settings-item parse/normalize: defaults (mqtt, `~/autopid`, 5 s,
  retained), scheme prepending per type, the ABRP default endpoint and
  header/query names, every rejection (missing name/url, https type with
  an `http://` URL, ABRP without a user token, auth modes without their
  credential, unknown type), disabled half-filled entries accepted,
  duplicate names refused;
- the scheduler: due-now on a fresh state, period kept on success, the
  3-failure backoff ladder (10 → 20 → 40 → 60 s cap for a 5 s period;
  8 × period / 10 min caps for long periods), success clearing it,
  offline skips counting without backoff;
- the "when to send" rules (2026-12-14): `only_car_online` and
  `only_on_change` parsed with their default off; the print of the values
  (FNV-1a vectors, another text gives another print, NULL reads as empty);
  the decision of a due lap (rules off always send; a silent car holds;
  an unchanged print holds only once a delivery was remembered; with both
  the car rule comes first); a held lap counted on its own counter, the
  next lap a period away, no failure and no backoff;
- connections that stay open (2026-12-16, `test_keep.c`): `keep_open`
  parsed with its default off; the first two rows that can have one (not a
  row that is off, not MQTT, not ABRP, not a period over 60 s); an hour of
  a row every second whose laps come 20 ms late, with no drift; the
  poster's wait;
- percent-encoding, URL composition (`?`/`&` joins, raw extra query,
  encoded api-key pair), dotted-IP host detection, `~/` topic expansion;
- ABRP: the snapshot→tlm map (numbers, booleans, "on"/"off", numeric
  strings, GPS names, SPEED over gps_speed, utc/car_model), the form
  body, the `APIKEY` header value, and response interpretation
  (`status` ≠ `ok` fails even on HTTP 200; non-JSON defers to HTTP).

Run: `.\test.ps1 host data_destinations` (or by hand on the Pi:
`idf.py --preview set-target linux && idf.py build && build/*.elf`).
Expected: Unity `33 Tests 0 Failures 0 Ignored`.
