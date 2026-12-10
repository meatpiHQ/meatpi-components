# car_gps

## Summary

The car's own GPS as a fix source (2026-11-26; from parameters since
2026-12-02), beside a USB receiver and the ESPNetLink dongle
(`usb_acm_cli`, `espnetlink_link`). Many cars know where they are: a
telematics module broadcasts its fix on the car's network, or answers a
request for it. This component turns that into the device's position, for
**any** car whose AutoPID table carries it: there is no decoder per make.

The table does the decoding, in its own expressions. A row (a vehicle
profile's, or one the user made) that has parameters with these names is
the car's GPS:

| Name | What | Range |
|---|---|---|
| `GPS_LAT` | latitude, degrees | -90..90 |
| `GPS_LON` | longitude, degrees | -180..180 |
| `GPS_ALT` | altitude, metres above sea level (optional) | -1000..20000 |
| `GPS_SPEED` | ground speed the GPS computed, km/h (optional) | 0..999 |
| `GPS_HEADING` | heading, degrees (optional) | 0 up to 360 |
| `GPS_HDOP` | dilution of precision (optional) | 0..100 |

The names are exact, in capitals (the vehicle profiles' `params.json`
carries them with the same ranges). Values come in through
`car_gps_value()`, whose signature is AutoPID's value sink: main hands it
every value and it ignores every other name at once. So a fix comes from
whatever AutoPID reads: a filter's window on any bus, the chip parked on
a second bus, the CAN controller, a polled PID.

- **A position** is a `GPS_LAT` and a `GPS_LON` that came within
  `CAR_GPS_PAIR_MS` (500 ms) of each other, neither used before: one
  frame's two values come together, two PIDs asked one after the other
  come close enough. A frame of a module that sends once a second never
  pairs with the next frame's.
- **A value outside its range is refused.** That is how a table marks a
  reading the car flagged invalid: its expression pushes the value out of
  range (`+ B0:6*1000` for a flag in bit 6 of B0). AutoPID's own bounds
  (the profile's `min` / `max` from `params.json`) drop it first; this
  component checks again for a row without bounds. A refused latitude or
  longitude also drops its waiting partner.
- **0/0 is no place** (a module with nothing to say); a 0 in one of them
  is (the equator, the prime meridian).
- **A position is live for `CAR_GPS_LIVE_MS` (60 s)**, and each optional
  value for 60 s from its own arrival: a heading that stopped coming
  leaves the fix without one.

main publishes each fix as the AutoPID values `gps_latitude`,
`gps_longitude`, and, when the car sent them, `gps_altitude`, `gps_speed`
and `gps_heading`: the HA push, MQTT, the dashboard, the data_logger's
GPX track, ABRP and event rules see them as they see a receiver's. It
also serves the fix behind `GET /api/gps`, and so HA's `device_tracker`,
where `car` stands in `usb_acm_cli`'s `gps_sources` order (default
`usb,link,car`: after a USB receiver and the dongle; first or never as
the user sets it), and publishes the `gps_*` values only while it is the
fix that route serves.
A car that sends nothing while it is off leaves its last position in
AutoPID's cache as the last known one.

**Privacy:** a position is never logged, at any level. One I line marks
the first fix after boot, without the position.

### A GM car (GMLAN)

GM's telematics module (OnStar, sender `0x97`) broadcasts
GPS_Geographical_Position_LS (`0x102AA097`) and
GPS_Elevation_and_Heading_LS (`0x102AC097`) about once a second on the
single-wire bus while the car is on (opendbc
`gm_global_a_lowspeed_1818125`; the position verified on a 2012 Volt on
2026-11-25). The Volt's vehicle profile reads them with two filters on
`"bus": "sw"`:

| Name | Frame | Expression |
|---|---|---|
| `GPS_LAT` | `0x102AA097` | `(([S0:S3] & 1073741823) - B0:5*1073741824)/3600000 + B0:6*1000` |
| `GPS_LON` | `0x102AA097` | `(([S4:S7] & 2147483647) - B4:6*2147483648)/3600000 + B4:7*1000` |
| `GPS_HEADING` | `0x102AC097` | `((B0 & 15)*256 + B1)/10 + B5:7*1000` |
| `GPS_SPEED` | `0x102AC097` | `B4 + B5:6*1000` |
| `GPS_ALT` | `0x102AC097` | `([B5:B7] & 2097151)/100 - 1000 + B5:5*100000` |
| `GPS_HDOP` | `0x102AC097` | `((B2 & 3)*256 + B3)/10 + B0:4*1000` |

Latitude is a signed 30-bit and longitude a signed 31-bit count of
milliarcseconds. The expression grammar has no hex and works its bitwise
operators on a 32-bit `int`, so the expressions take a signed span (in
range for `int`), mask the field, and take the sign bit off by
subtraction; a left shift into bit 31 would overflow. Each `* 1000` term
is a flag the module sets for an invalid field.

## API

| Function | What |
|---|---|
| `car_gps_init()` | registers the log descriptor; no settings, no task, no allocation |
| `car_gps_start()` / `car_gps_stop()` | values are taken / ignored |
| `car_gps_value(name, unit, value, changed)` | one AutoPID value; anything not named `GPS_*` is ignored at once. AutoPID's tasks: never blocks |
| `car_gps_get(&fix)` | the fix now (cache read); `ESP_ERR_NOT_FOUND` without a live one |
| `car_gps_set_sink(fn)` | one sink, called after each new position with the whole fix |
| `car_gps_get_stats(&st)` | `values`, `positions`, `refused` since boot. Nothing in the firmware reads it yet (no route, no console command): it is there for a bench and for a status row to come |

`car_gps_fix_t`: `valid`, `latitude`, `longitude`, `age_ms`, and with a
`has_` flag each: `altitude_m`, `speed_kmph`, `heading_deg`, `dop`.

## Dependencies

`PRIV_REQUIRES esp_timer log_manager`. No other component's header: main
wires AutoPID's value sink to `car_gps_value()` (beside the data_logger's
sink) and the sink to the gps_* values. Init after `log_manager`.

## Settings

None. The tables are the switch: no `GPS_LAT` and `GPS_LON`, no fix.

## Memory footprint

Measured 2026-12-11 (the linker map of the WiCAN PRO image, ESP-IDF 6.1,
the tree behind 6.0.0-beta.17; first measured 2026-12-02 with the flags
and the sink pointer still in internal RAM):

| What | Where | Size |
|---|---|---|
| fix state, counters, the two flags, the sink pointer | PSRAM `.bss` | 138 B (measured) |
| spinlock | internal `.data` | 8 B (measured) |
| code and constants (the name table) | flash | 1,228 B + 200 B (measured) |
| task stacks | none | 0 |
| heap | none | 0 |

It runs on AutoPID's tasks, inside the value sink (its largest frame is a
`car_gps_fix_t`, about 96 B). Against the GMLAN decoder and AutoPID's
frame tap it replaces, the image is 608 B smaller (measured). No flash
writes.

## Tests

`host_test/` (run: `.\test.ps1 host car_gps`, 9 tests): the names, exact
and in capitals, and their ranges (both ends, a heading of 360, NaN); a
position from a pair in either order and at the pairing limit, a lone
value waiting, a late partner making none, each value used once; a
flagged value dropping its partner, 0/0 refused and a 0 in one of them
kept, an optional value out of range; the fix with its optional values
and each one's own 60 s. The GMLAN recipe's six expressions run through
the real expression parser: the landmarks of the former decoder's tests
(public places, encoded by an independent script), each invalid flag
taking its own field out of range and only that one, a sweep of every
sign and flag corner of both position fields against the former C
decoder (identical to 1e-9 degrees, refused where it refused), and the
save-time check with each expression's last byte.

On the device: `.\test.ps1 cargps` in the firmware repository (prints
`CAR GPS PASS`; `testing/cargps.md` there). The PC's PCAN plays a car that
sends its position in one frame and its heading, speed, altitude and
dilution of precision in a second one, two CAN filters of the table read
them under the `GPS_*` names, and the stage judges `GET /api/gps`, the
`gps_*` values, the order of the sources, what is no position (a latitude
out of range, 0/0, the 60 s), the one I line and the log without the place,
and the unit's own page.
