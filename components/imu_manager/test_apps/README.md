# imu_manager: on-target test app

The unit's own motion sensor, its live data, and the I2C bus lines forced
low by the app itself: nothing is wired. Builds against the main partition table and
reads the unit's own `imu_manager` settings (the sensor must be enabled
there, which is the default). Run:

```powershell
.\test.ps1 target imu_manager
```

About 80 s after the flash (132 s with the build and the flash). The app covers `i2c_bus` too (its start-up check, its bus clear
and its fault code), which has no app of its own.

## Why it exists

Until 2026-12-14 the vendored chip driver gave its I2C transfers no time
limit. With SDA or SCL held low the first transfer of
`imu_manager_start()` never returned and the firmware's boot stopped
there: no LED, no WiFi, no access point. This app holds each line low and
requires the start to RETURN. On the driver without the limit it prints
`IMU START returned=0` and `TEST FAILED`.

Step 4 (2026-12-16) guards a second start that failed: a chip that was
running in low power and is told to run at 200 samples a second with the
gyro. The chip keeps running over a restart of the ESP32, so this is every
first start after the setting was changed.

## What is covered

One step per boot (a call that never returns cannot be cleaned up; the
step number and the failed steps ride in RTC memory):

| Step | What the app does | What must hold |
|---|---|---|
| 0 `line_low_while_running` | A healthy start. Then SDA is pulled low while the poll task runs, a read is tried, SDA is let go, and one register of the chip's setup (`APEX_CONFIG1`) is zeroed behind the manager's back. | The start succeeds. Within 6 s the fault code `i2c_bus_stuck` is latched with the detail `SDA low (GPIO 5)`. A read with the line held returns an error (it used to wait for ever, with the bus taken). Within 36 s after the line is free the register holds its value again: the poll task found the chip and set it up as at a start. The poll task's stack keeps 256 bytes free. |
| 1 `sda_low_at_start` | SDA is driven low and frozen before the bus exists. | `i2c_bus_start()` answers `ESP_FAIL`, names SDA, the fault code is latched with `SDA low (GPIO 5)`. `imu_manager_start()` returns within 2 s with an error. |
| 2 `scl_low_at_start` | The same with SCL. | The same, with `SCL low (GPIO 6)`. |
| 3 `chip_cut_off_in_a_transfer` | The app clocks a read of the LED controller (address 0x45, register 0x00) by hand up to the first bit of its answer and stops: the chip holds SDA low, as after a reset in the middle of a read. The line must still be low 60 ms later (`sda_later=0`), or the step proves nothing. | `i2c_bus_start()` answers `ESP_OK` after its bus clear (it says so in one I line and takes 35 ms or more: its full look at the lines, which only a held line costs), no fault code, the IMU's start succeeds and a read works. |
| 4 `live_data` | The live data switched on in RAM only (200 samples a second, 2000 degrees a second, 16 g) on a chip that step 3 left in low power. After a second of samples SDA is held low for 4 s and both sensors are switched off behind the manager's back (as after a dip of the supply). Then `imu_manager_live_stop()`, the way to sleep. | The start succeeds. 180 to 220 samples in a second, the readings change (a chip that stopped measuring repeats its last one), 1 g at rest. With the line held no old sample is served. Within 36 s after the line is free the live data is back with both sensors in low noise (`modes=0x0f`). After the stop: no gyro, low power (`modes=0x02`), the detectors set up, an accelerometer that measures. The tasks `imu_detector`, `imu_live` and `imu_ws` keep 256 bytes of their stacks. |

How the lines are forced: before the bus exists a pad is driven low and
frozen with `gpio_hold_en()`; once the bus exists a pad's output is
switched from the I2C controller to the GPIO register and back
(`esp_rom_gpio_connect_out_signal()`). The chips on the bus see what a
short to ground would show them.

Why step 3 uses the LED controller: cut off in a read, the motion sensor
lets go of SDA by itself within 40 ms (seen 2026-12-14), which is inside
the time `i2c_bus_start()` watches the lines, so the bus clear never ran.
The LED controller keeps the line.

## Expected result: serial markers, in this order

```
IMU STEP 0 line_low_while_running
BUS start=ESP_OK held=0 fault=0 detail="" ms=<n>
IMU START returned=1 ok=1 ms=<n>
RUN setup ok=1 apex_config1=0x42
RUN held lost=1 detail="SDA low (GPIO 5)" after_ms=<n>
RUN held read returned=1 failed=1 ms=<n>
RUN setup dropped=1 apex_config1=0x00
RUN back=1 apex_config1=0x42 after_ms=<n>
STACK imu_detector free=<n>
IMU STEP 0 passed
IMU STEP 1 sda_low_at_start
BUS start=ESP_FAIL held=1 fault=1 detail="SDA low (GPIO 5)" ms=<n>
IMU START returned=1 ok=0 ms=<n>
BUS freed held=0
IMU STEP 1 passed
IMU STEP 2 scl_low_at_start
BUS start=ESP_FAIL held=2 fault=1 detail="SCL low (GPIO 6)" ms=<n>
IMU START returned=1 ok=0 ms=<n>
BUS freed held=0
IMU STEP 2 passed
IMU STEP 3 chip_cut_off_in_a_transfer
CUT acked=1 sda=0 scl=1 sda_later=0
BUS start=ESP_OK held=0 fault=0 detail="" ms=<n>
IMU START returned=1 ok=1 ms=<n>
RUN read ok=1
IMU STEP 3 passed
IMU STEP 4 live_data
BUS start=ESP_OK held=0 fault=0 detail="" ms=<n>
IMU START returned=1 ok=1 ms=<n>
LIVE start samples=<n> differ=<n> of <n> g=<g> gyro=<x> <y> <z> errors=0
LIVE held stale=1
LIVE chip off=1 modes=0x00
LIVE back=1 modes=0x0f after_ms=<n>
LIVE back samples=<n> differ=<n> of <n> g=<g> gyro=<x> <y> <z> errors=0
LIVE stopped=1 modes=0x02 apex_config1=0x42 differ=<n> y=<g> z=<g>
STACK imu_detector free=<n>
STACK imu_live free=<n>
STACK imu_ws free=<n>
IMU STEP 4 passed
TEST DONE
```

`apex_config1` reads `0x42` with the sustained-motion detector on (the
default) and `0x02` with it off. A check that does not hold prints
`CHECK FAILED: <what>`, its step ends with `IMU STEP <n> FAILED`, and the
run ends with `TEST FAILED: steps 0x<mask>` in the place of `TEST DONE`,
so the runner says FAIL. `pytest_imu_manager.py` keeps the strict
sequence. Between `CUT` and `BUS` of step 3 the log carries
`i2c_bus: a line was low at the start (a chip cut off in a transfer);
freed by a bus clear`.

## Error lines

This app provokes real faults, so its console carries E lines and the
runner's verdict shows `errors=13 warnings=7` (2026-12-16; 11 and 1 before
step 4; five of the warnings are `dev_status_manager` finding the fault
code of the step before). They are the genuine reports of a held line:

| Step | Lines |
|---|---|
| 0, once SDA is pulled | E `i2c_bus: a bus line is held low: SDA low (GPIO 5); ...`, E `dev_status_manager: FAULT i2c_bus_stuck: ...`, W `imu_manager: the IMU stopped answering (..., an I2C line is held low): no motion events, asking again every 30 s`, E `ICM42670: ... Get sensitivity error!` (the app's own read with the line held) |
| 1 and 2, each | E `i2c_bus: a bus line is held low: ...`, E `dev_status_manager: FAULT i2c_bus_stuck: ...`, E `ICM42670: icm42670_create(...): Incorrect Device ID (0x00).`, E `imu_manager: ICM-42670 not found: ESP_ERR_NOT_FOUND` |

| 4, once SDA is pulled | the first two E lines and the W line of step 0 |

Step 0 and step 4 before the line is pulled, and step 3, must show none.

## What it leaves on the unit

Nothing: no pad stays frozen, and the fault code `i2c_bus_stuck` is
cleared at the end of every step (a code latched before the run is
cleared too: the code is this test's for the length of the run). It
writes no setting and no file (step 4 switches the live data on in RAM,
for its own boot). The serial flash itself replaces the
firmware: flash the main firmware back afterwards.
