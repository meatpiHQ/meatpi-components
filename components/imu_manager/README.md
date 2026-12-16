# imu_manager: motion sensor owner (feature)

Owns the ICM-42670-P IMU (I2C 0x68 on `i2c_bus`) and runs **both** of its
motion detectors side by side. The detector task **polls** `INT_STATUS2`
every 200 ms (meatpi's call: safer than an ISR and nothing here is
time-critical): the status bits **latch until read**, so no event is
missed and worst-case detection latency is one tick. The chip's INT1 pin
(wired to GPIO3 on WiCAN Pro) stays configured but unlistened: flip to
interrupt mode only if latency ever matters.

- **SMD** (Significant Motion Detection, DMP/APEX: needs SUSTAINED
  motion) drives the ACTIVITY state: ACTIVE (+ `DEV_STATUS_BIT_MOTION`)
  until quiet for `stationary_s` → STATIONARY. "The vehicle is moving."
- **WoM** (Wake on Motion, per-sample threshold) catches single bumps:
  door open/close, a knock, vibration. It does NOT touch the activity
  state; it is published as an EVENT. Reference is the **previous
  sample** (differential), not legacy's initial sample: an initial
  reference latches forever after any orientation change (parked on a
  hill, remounted).

Since 2026-12-16 it can also serve the sensor's **live data** (the setting
`live`, off by default): acceleration, rotation and temperature 25 to 200
times a second, in `GET /api/imu`, on the WebSocket `/ws/imu` and on a
Bluetooth channel of its own, and, once level and direction are set up,
what that means for the car. "The live data" below; the contract for an
app is [IMU_STREAM_PROTOCOL.md](IMU_STREAM_PROTOCOL.md).

## Events (subscribe and react)

Any component attaches a queue and reacts: send a CAN frame on a door
slam, an MQTT alert on motion, wake logic, whatever the product defines:

```c
QueueHandle_t q = xQueueCreate(8, sizeof(imu_manager_event_t));
imu_manager_subscribe(q);
// items: {type: WOM|SMD|ACTIVE|STATIONARY, wom_axes, uptime_ms, strength_g}
```

Semantics: fan-out to every subscriber (≤4) with a zero-timeout send, a
full queue drops that subscriber's copy (counted + warned), the detector
task never blocks. WOM publishes are throttled to one per 500 ms so
driving vibration can't flood anyone; ACTIVE/STATIONARY transitions are
events too, so consumers don't poll.

`strength_g` is how hard the bump was (the largest departure from rest in
the samples of the last 250 to 500 ms). It is known only while the live
data runs, 0 otherwise. `imu_manager_events.c` publishes the bump as
`imu.bump {axes, g}` on the event_manager; `g` is left out when it is not
known.

## Driver note (vendored)

The chip driver is the **vendored espressif/icm42670 2.1.0**:
`icm42670/` with `PROVENANCE.md`: the managed component's mandatory
`sensor_hub` dependency doesn't compile on IDF v6, so the driver lives
here minus the hub glue, with a time limit of 100 ms on its two I2C
transfers since 2026-12-14 (upstream passes none, "A chip that stops
answering" below) and, since 2026-12-16, one read of temperature,
acceleration and rotation together (`icm42670_get_sample()`). Both
detectors are implemented in `imu_manager_chip.c` via the driver's raw
register access (it has no WoM/APEX API). SMD recipe per DS-000451 v1.0: accel LP 50 Hz →
DMP SRAM reset → `DMP_INIT_EN` (self-clears, polled) →
`SMD_SENSITIVITY_SEL` in MREG1 `APEX_CONFIG9` → `SMD_ENABLE` +
`DMP_ODR=50 Hz` in `APEX_CONFIG1`. WoM: `WOM_CONFIG` off, per-axis thresholds in MREG1 (each one
read back, a mismatch leaves WoM off and fails the start), then
`WOM_CONFIG` = enabled/previous-ref/OR/first-event. **MREG access
needs the chip's internal clock** (DS-000451 section 13: accel LP
mode on the wake-up oscillator does not support it), so the start
sets `PWR_MGMT0.IDLE` right after the power modes and leaves it set:
the RC oscillator's current is insignificant here (meatpi
2026-11-06). Before that the threshold writes landed at random (the
bench unit held 32/1/1 for a setting of 32; a unit from power-up kept
the reset value 0 on the lost axes and `imu.bump` fired every 600 ms
whatever the setting, issue report of 2026-11-06, Nissan Ariya). INT1 routing is kept
(status latching matches the verified config) but the pin is unlistened;
the polling task reads `INT_STATUS2` (read-clear) to tell the detectors
apart.

## API

| Call | Behavior |
|---|---|
| `imu_manager_init()` | Settings + log descriptors. No bus traffic. |
| `imu_manager_start()` | Chip probe (WHO_AM_I), WoM config, INT GPIO ISR, activity task. `ESP_ERR_INVALID_STATE` when unconfigured. A chip that does not answer: an error within about half a second (every transfer has a time limit since 2026-12-14), never a wait. |
| `imu_manager_activity()` | STATIONARY / ACTIVE / UNKNOWN (debounced). |
| `imu_manager_subscribe(q)` / `unsubscribe(q)` | Attach/detach an event queue (see Events above). |
| `imu_manager_last_bump(&e)` | The last bump; false when there was none since the start. |
| `imu_manager_register_http()` | `GET /api/imu` and `POST /api/imu/level`: HTTP_API.md §6e; main wires it. |
| `imu_manager_read_accel(x,y,z)` | g units (accel always on, LP mode). |
| `imu_manager_read_temp(t)` | Die temperature °C. |
| `imu_manager_device_id(*id)` | WHO_AM_I (0x67): diagnostics. |
| `imu_manager_read_live(&r)` | The newest sample: g, degrees a second, °C, its time, and the car's values when they are known. `ESP_ERR_INVALID_STATE` while the live data is off or the chip has not answered for a second. |
| `imu_manager_live_stop()` | The samples end, the gyro goes off, the detectors go on. The way to sleep: main's prepare callback calls it. Needs a restart to come back. |
| `imu_manager_level_measure()` / `_cancel()` / `_clear()` / `_status(&v)` | The set-up of level and direction, below. The first needs live data and a chip that answers. |

What an application has to call: `imu_manager_start()` before
`ble_manager_start()`, because the live data registers its Bluetooth
channel at the start, and `imu_manager_live_stop()` before it sleeps.

## The live data (setting `live`, 2026-12-16)

Off by default: the gyro draws current and nothing on the device needs it.
Reading it is for apps (asked for by a user who wants a drift angle).

- **The sampler** (`imu_manager_live.c`): one task, one I2C transfer of 14
  bytes per period for temperature, acceleration and rotation, stamped
  with the time of the read, into a ring of 256 samples in PSRAM. A
  read that fails is counted and left out, never repeated as a new sample.
- **The streams** (`imu_manager_stream.c`, `imu_manager_ble.c`): one task
  per link, WebSocket and Bluetooth, each reading the ring at its own pace
  25 times a second, and only while somebody listens. A link that stalls
  loses the oldest samples and counts them; the sampler and the other link
  do not notice. One frame format for both (`imu_manager_frame.c`).
- **The chip runs differently** (`imu_manager_chip.c`): gyro on, both
  sensors in low noise, both faster than they are read (the accelerometer
  at 100 to 400 Hz), with a filter at about half the sample rate. So a
  sample is never served twice and is at most one period of the chip old.
  For the same reason a sample that would follow the one before it by less
  than half a period (the one before came late) is not taken.
  Side effect on the bump detector: it compares a sample with the one
  before it, and closer, filtered samples differ less. A threshold that
  was right may need a lower value with live data on. Not measured.
- **The own flash stops it for a moment.** Every erase of a 4 KB sector of
  the internal flash holds the sampler up for about 20 to 25 ms
  (2026-12-16: one late step for each erase the health counter showed, over
  300 of them, and no such step without). The sample times stay true. Without an
  erase the latest sample seen came 3.4 ms late (at 200 a second, two of
  4100; what held those was not looked into). Reads and short writes of
  the flash do not add up: the sampler (8) gets its turn between them,
  because the flash worker runs one above the task it works for
  (`flash_jobs`, "How it runs a job"). An idle second core would not help:
  the arithmetic is float, so FreeRTOS keeps the task on the core it began
  on.

**Level and direction** (`imu_manager_car.c`, pure, host-tested). WiCAN
hangs in the OBD port at any angle, so the sensor's axes say nothing about
the car until two things are known:

1. *Up*, from three seconds of rest, together with what the gyro reads at
   rest. From then on there is a yaw rate.
2. *Forward*, learned while driving: the direction of two pushes on a
   straight road that agree within 15 degrees, and from one bend which
   end of that line is the front. From then on there are braking and
   acceleration, cornering, pitch and roll.

The result is one NVS record (`imu_manager_level.c`), not a setting: the
device finds the numbers itself, and a settings page that was open while
it did would write the old ones back. It is not part of a backup (it
belongs to one car and one way of plugging in) and goes with a factory
reset.

"At rest" is judged on means of 40 ms, not on single samples: at 200
samples a second the Z rotation is so noisy (0.78 degrees a second, ten
times X and Y) that a unit lying still never passed on single samples
(seen on the bench, 2026-12-16).

The learning has been tested against a simulated car only
(`host_test/main/car_sim.c`), never in a real one.

## Decided semantics

- Accel runs permanently in **low-power mode at 50 Hz** feeding both
  detectors (`ACCEL_ODR` must be ≥ `DMP_ODR`); reads work anytime. With
  live data on it runs in low noise at 100 to 400 Hz instead.
- The internal clock (MCLK) runs permanently (`PWR_MGMT0.IDLE`): the
  MREG banks are reachable at any time, `imu -x` is truthful, and the
  SMD sensitivity write lands too (it shared the fault: in LP mode on
  the wake-up oscillator it never reached the chip).
- **The gyro is off unless the live data is on**: it dominates the chip's
  power budget. It goes off again on the way to sleep.
- **Both sensors are stopped before they get another way of running**
  (`sensors_stop()`, 2026-12-16). An accelerometer taken from low power at
  50 Hz straight to 400 Hz in low noise stops measuring: its registers keep
  the last sample, the DMP's initialisation never ends and the start fails.
  The chip keeps running over a restart of the ESP32, so that was every
  first start with live data at 200 samples a second (0 of 9 worked).
  Longer waits did not cure it (1 of 3), stopping the sensors first did (3
  of 3, then 32 of 32 changes between all rates). Low power to low power,
  every ordinary start, writes nothing.
- Detector task polls `INT_STATUS2` every 200 ms (read-clears the
  latched bits): the PURE state machine + WOM gate
  (`imu_manager_policy.c`, injected clock, wrap-safe) decide
  transitions/publishes; transitions log at INFO, raw events at DEBUG.
- Activity is **SMD-only** by design: loading the trunk (bumps) is not
  "the vehicle is moving". Consumers that care about bumps subscribe to
  WOM events.
- `smd_sensitivity` 0..4 (datasheet): low = more detections + more false
  positives; high = robust but "reduces detection rate, especially for
  transport use cases", hence default 0 for a car device.

## A chip that stops answering (2026-12-14)

Until this day the vendored driver gave its transfers no time limit.
With SDA or SCL of the shared bus held low the I2C controller reports
its first time-outs and then raises nothing, so the first transfer of
`imu_manager_start()` never returned: the firmware's boot stopped there
(no LED, no WiFi, no access point) for as long as the line stayed low.
The poll task makes the same call five times a second, so a line that
went low later would have stopped that task with the bus taken. Shown on
the bench by holding each line low from the pads; the stack of the
stopped boot ended in `icm42670_read()`.

- **Every transfer ends after 100 ms** (`ICM42670_XFER_TIMEOUT_MS`, the
  limit the LED controller and the clock always had).
- **At the start:** a chip that does not answer fails the start with an
  E line within about half a second (five tries of the identity read),
  and the boot goes on without motion sensing (standard §4.3).
  `i2c_bus_start()`, which main calls first, has by then named a held
  line and latched the fault code `i2c_bus_stuck` (the `i2c_bus` README).
- **While running:** after five failed polls in a row (about 1.5 s) the
  chip counts as lost. One W line says so, `i2c_bus_check()` is asked
  whether a line is held (its E line and fault code), and from then on
  the chip is asked once per 30 s: a failed poll takes the bus for up to
  100 ms, and the LED and the clock wait behind it. The task
  keeps its 200 ms tick, so the activity state still times out on time;
  with no motion events it settles on STATIONARY.
- **Back:** at the first answer the chip is set up again as at a start
  (it may have lost its setup with its supply), then one I line. A setup
  that fails keeps the chip lost.

The counting is in `imu_manager_policy.c` (`imu_policy_on_poll()`,
`imu_policy_poll_due()`: pure, host-tested, wrap-safe).

## Tests

- **Host** (`host_test`, 67 cases, its README has the list): the
  activity state machine, the WOM publish gate, the chip's link state
  (lost after five failures in a row, an answer resets the count, one
  retry per 30 s, back at the first answer, clock wrap, the activity
  time-out while lost) and the settings migrations; the arithmetic of the
  live data against a simulated car, and the frames, held to the bytes of
  IMU_STREAM_PROTOCOL.md (since 2026-12-16); the pure logic of the
  shaker's firmware (since 2026-12-15).
- **Target** (`test_apps`, `.\test.ps1 target imu_manager`): the unit's
  own chip with the bus lines forced by the app, one step per boot: a
  line that goes low while running (lost, the fault code, a read that
  returns, back with the setup restored), SDA and then SCL low from
  before the bus exists (the start returns with an error), and a chip
  (the LED controller) cut off in the middle of a read (freed by the bus
  clear, no fault). Since 2026-12-16 a fifth step, the live data: a start
  at 200 samples a second from a chip in low power, a line held low and
  the chip switched off behind the manager's back, back by itself with the
  gyro, and the way to sleep. Its README has the markers.
- **Live** (wican-fw): `.\test.ps1 imulive` (the WebSocket, `GET /api/imu`,
  the settings, level and its record over a restart) and
  `.\test.ps1 bleimu` (the same samples over Bluetooth): every sample a
  client got held to the number the unit says it sent.
- **Shaken on command** (`shaker`, since 2026-12-15): a second board (a
  Seeed XIAO ESP32-S3 with an LRA motor on a TM6605 haptic driver) whose
  motor is fixed to the unit's case. A bench plays knocks, bursts and
  sustained vibration at known times and holds `imu.bump`, `imu.motion`
  and `GET /api/imu` against the shaker's record: one bump per knock, the
  500 ms gate, active while it lasts, stationary after `stationary_s`.
  The firmware, the wiring, the command line and the scenarios:
  `shaker/README.md`. The bench is in wican-fw (`.\test.ps1 imushake`,
  `testing/imushake.md`). Its first run on a unit (2026-12-15) failed
  with the motor's mount rattling: no PASS on a unit yet. That day the
  unit reported no sustained motion for any pattern of this motor (the
  record is on that page).

## Settings (`"imu_manager"`, version 3, field table)

`cli` (bool, default true): register this component's console command(s) with cmdline_manager on the settings boot apply (reboot-to-apply). Ownership: the component registers its own commands, main wires nothing (2026-07-05).

`enabled` (bool, true) · `smd` (bool, true) · `wom` (bool, **false**) ·
`smd_sensitivity` (0..4, default 0) · `wom_threshold` (1..255, default 32
≈ 125 mg) · `stationary_s` (1..3600, default 3).

Since 2026-12-16, new optional keys, no version bump (validation fills
them from the defaults):

| Key | Values | Default | |
|---|---|---|---|
| `live` | bool | false | the live data: gyro on, samples, streams |
| `live_rate` | "25" "50" "100" "200" | "50" | samples a second |
| `gyro_range` | "250" "500" "1000" "2000" | "500" | full scale, degrees a second |
| `accel_range` | "2" "4" "8" "16" | "2" | full scale, g; only with live data on (2 g otherwise) |

Defaults decision (meatpi 2026-09-07): the IMU itself stays ON, but
anything a user reads as sleep/wake related ships OFF, WoM ("Wake on
motion" in the UI) defaults to off, and its threshold to a real bump
(32 ≈ 125 mg, was 8 ≈ 31 mg) so enabling it is not twitchy. The web UI
flags an enabled WoM on the Power Saving page and spells out what it
does: `imu.bump` events for rules/MQTT, it does NOT wake the WiCAN from
sleep_manager's light sleep (timer/voltage wake only). Defaults only:
devices with stored settings keep their values (no schema bump).

History: v1 = WoM only, v2 = SMD only, v3 = both. Both migrations are
pass-throughs (`imu_manager_settings.c`, pure, host-tested): every
historical key is valid again; validation fills the new keys from schema
defaults. v1→v2 and v2→v3 both verified LIVE on the bench device.

## Files

- `imu_manager.c`: lifecycle, the detector task, event fan-out.
- `imu_manager_chip.c`: everything the chip is told: power modes, ranges,
  rates, filters, both detectors, the raw sample.
- `imu_manager_live.c`: the sampler, its ring, the set-up of level and
  direction as it runs.
- `imu_manager_car.c` / `.h`: PURE arithmetic of the live data: rest, up,
  forward, yaw rate, pitch, roll (host-tested).
- `imu_manager_frame.c` / `.h`: PURE frames of the streams (host-tested).
- `imu_manager_stream.c`: the two links' tasks; `imu_manager_ble.c`: the
  Bluetooth channel.
- `imu_manager_level.c`: the NVS record.
- `imu_manager_http.c`, `imu_manager_cli.c`, `imu_manager_events.c`: the
  routes, the `imu` command, the event_manager glue.
- `imu_manager_policy.c`: PURE activity state machine + WOM publish
  gate + the chip's link state (host-tested, incl. clock wrap).
- `imu_manager_settings.c`: the settings descriptor;
  `imu_manager_migrate.c`: PURE migrations (host-tested).
- `icm42670/`: vendored driver (Apache-2.0, see PROVENANCE.md).
- `shaker/`: the bench instrument's firmware, a project of its own for
  another board (never part of the product's build).

## Memory

Activity task 3 KB PSRAM stack, events task 2.5 KB PSRAM stack; driver
handle ~100 B heap. The live data's buffers are static and in PSRAM,
whether it is on or not: the ring 256 x 40 B, the sampler's and the two
links' stacks 3 x 4 KB, two batches with a frame 2 x 1128 B, the channel's
receive buffer. Internal RAM: the tasks' control blocks, about 80 B for the
record in use and the state the web UI shows (copied under a spinlock).
With live data off the tasks of the live data are not created.

Stack left, measured on 2026-12-16 at 200 samples a second with level
known, bytes: `imu_detector` 1816, `imu_live` 1424, `imu_ws` 2032,
`imu_ble` 2048.

## CLI

`imu_manager_register_cli()` (main, CLI builds) registers the `imu` command with cmdline_manager (`imu_manager_cli.c`).
`imu -x/--regs` (2026-11-06) dumps the detector registers as the chip
holds them: WHO_AM_I, MCLK_RDY, PWR_MGMT0, ACCEL_CONFIG0, INT_CONFIG,
INT_SOURCE1, APEX_CONFIG0/1, WOM_CONFIG and the MREG1 thresholds and
SMD sensitivity. The first thing to ask of a unit whose `imu.bump`
rate or threshold looks wrong.
