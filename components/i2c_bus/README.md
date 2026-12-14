# i2c_bus: the shared peripheral I2C bus (HAL)

Owns THE one I2C master bus (IDF v6 `i2c_master` driver) that WiCAN Pro's
on-board peripherals share: the AW2023 LED controller (`led_manager`,
0x45), the RX8130 RTC (`rtc_manager`, 0x32) and the ICM-42670 IMU
(`imu_manager`, 0x68). Managers attach devices; nobody else creates a bus.
Pins are Kconfig (`WICAN_I2C_SDA_GPIO`=5, `WICAN_I2C_SCL_GPIO`=6) so a
future hardware revision overrides them in its board sdkconfig without
code changes.

## API

| Call | Behavior |
|---|---|
| `i2c_bus_init()` | Creates the master bus. No device traffic. |
| `i2c_bus_start()` | Checks both lines before the first transfer (below). `ESP_OK` with both free, `ESP_ERR_INVALID_STATE` without a bus, `ESP_FAIL` with a line held low. Call it once, after `dev_status_manager_start()` and before the managers of the chips start. |
| `i2c_bus_stop()` | Lifecycle uniformity; nothing to stop. |
| `i2c_bus_lines_held()` | Which lines are held low: `I2C_BUS_LINE_SDA` / `I2C_BUS_LINE_SCL` bits, 0 = both free. Changes nothing; safe from any task while the bus carries traffic. |
| `i2c_bus_check()` | `i2c_bus_lines_held()` with the consequences: one E line that names the line, the fault code latched, `ESP_FAIL`. For a manager whose chip stopped answering. |
| `i2c_bus_handle()` | The `i2c_master_bus_handle_t` (for drivers that take a bus handle, e.g. the vendored icm42670). |
| `i2c_bus_add_device(addr, hz, *out)` | Attach a 7-bit device (wrapper around `i2c_master_bus_add_device`). |
| `i2c_bus_probe(addr)` | ACK-probe: diagnostics/bench. |

## Thread safety (the point of this component)

The v6 `i2c_master` driver serializes TRANSACTIONS on the bus with a
per-bus lock, so managers on different tasks can talk to their own devices
concurrently without coordination. A manager whose logical operation spans
MULTIPLE transactions (read-modify-write) still needs its own mutex around
the sequence: led_manager and rtc_manager each carry one.

## A line held low (2026-12-14)

With SDA or SCL low no chip on the bus can answer, and a transfer ends
only at its caller's time limit: the I2C controller reports the first
few time-outs and then raises nothing. Every transfer on this bus
therefore carries a limit (100 ms in all three managers; the vendored
IMU driver passed none until this day, and a line held low at the start
stopped the firmware's boot in `imu_manager_start()`: no LED, no WiFi).

`i2c_bus_start()` looks at both lines before the first transfer:

- **Both high:** `ESP_OK`, one read of each pin.
- **A line low:** one bus clear: up to nine clock pulses until SDA is
  let go, then a STOP, at 100 kHz. A chip that a reset cut off in the
  middle of a byte holds SDA until it has been clocked out, and this
  frees it: one I line, `ESP_OK`. Measured on the bench with a test
  build that read the three chips without a pause: SDA was low at 8 of
  86 starts that followed a reset in the middle of a read.
  The clear is driven on the two pads by hand (their outputs leave the
  I2C controller for about 0.1 ms and are handed back as the driver
  wired them, which is why the bus is controller 0 by name). The
  driver's own `i2c_master_bus_reset()` was tried first and did not free
  the LED controller when called before the first transfer: SDA stayed
  low and this start reported a fault that was none (the target app,
  2026-12-14). In that app the LED controller kept the line for as long
  as it was watched (150 ms); the IMU, cut the same way, let go by
  itself within 40 ms; the clock was not tried.
- **Still low:** one E line that names the line and its GPIO, the fault
  code below, `ESP_FAIL`. The boot goes on (standard §4.3): the three
  managers fail their starts degraded, each within its time limit.
  Measured on the unit with a line held from the first instruction of a
  start: this check 87 ms, then the three starts fail within 0.6 s (SDA
  held) to 0.8 s (SCL held) together, and the page answers about 9 s
  after the restart, as on a healthy unit.

A line counts as held when it reads low at five samples 10 ms apart. A
transfer keeps SCL low for microseconds and SDA low for a run of zero
bits (about 1.3 ms for the longest read on this bus at 100 kHz), so a
check from one task cannot mistake another task's traffic for a held
line. `i2c_bus_check()` is the same look at run time, without the bus
clear (the driver clears the bus itself before the transfer that follows
a time-out): `imu_manager` calls it when its chip stops answering.

**Fault code `i2c_bus_stuck`** (`I2C_BUS_FAULT_STUCK`): latched through
`dev_status_manager_fault_raise()` when a line is held low, at the start
or at run time. Detail: `SDA low (GPIO 5)`, `SCL low (GPIO 6)` or
`SDA and SCL low (GPIO 5, 6)`. Like every fault code it stays until it
is cleared by hand (`faults -c`, `POST /api/faults/clear`).

## Tests

No pure logic to test on the host. On the unit: the target app of
`imu_manager` (`../imu_manager/test_apps`, `.\test.ps1 target
imu_manager`) holds SDA, then SCL, low from before the bus exists and
checks this start's verdict, the held line and the fault's detail; it
also leaves the LED controller in the middle of a byte and checks that
the bus clear frees it with no fault.

## Dependencies

`esp_driver_i2c` (public: the header exposes handle types), `log_manager`,
`dev_status_manager` (the fault code), `esp_driver_gpio` (the two lines
are read as plain pins). Init before any peripheral manager's `_start()`
(main does it in the HAL block); start after `dev_status_manager_start()`
and before those managers. No settings.

## Memory (estimated)

Driver bus object + ISR bookkeeping ≈ 1 KB internal; no tasks, no PSRAM.
The line check holds nothing: 48 bytes of the caller's stack for the
fault's detail, and only when a line is held.
