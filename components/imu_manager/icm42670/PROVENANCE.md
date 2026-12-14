# Vendored: espressif/icm42670 2.1.0~1 (Apache-2.0, license.txt)

From https://github.com/espressif/esp-bsp `components/sensors/icm42670`
(commit 7198face). Vendored 2026-07-04 instead of consumed as a managed
component because its mandatory `sensor_hub` dependency (0.1.4) does not
compile on IDF v6 (`portTICK_RATE_MS` removed). Local changes, kept
minimal on purpose:

- removed `#include "iot_sensor_hub.h"`
- removed the sensor-hub plugin glue (`icm42670_impl_*`, lines 487-end)
- 2026-12-14: both I2C transfers (`icm42670_write`, `icm42670_read`) have a
  time limit, `ICM42670_XFER_TIMEOUT_MS` (100 ms). Upstream passes `-1`,
  wait for ever. With SDA or SCL held low the I2C controller raises no
  event after its first time-outs, so the call never returned: the
  firmware's boot stopped in `imu_manager_start()` (no LED, no WiFi), and
  the poll task would have stopped the same way had a line gone low later.
  The other two chips on the bus (the LED controller, the clock) always
  had 100 ms. Target app: `../test_apps` (the marker `IMU START`).

Everything else is byte-identical upstream driver code. If a sensor_hub
release ever supports IDF v6, this can go back to being a managed
dependency unchanged.
