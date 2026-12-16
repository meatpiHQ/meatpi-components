"""On-target tests for imu_manager and the bus under it (i2c_bus) with an I2C
line held low: while the firmware runs, from the start of a boot (SDA, then
SCL), and with a chip cut off in the middle of a read. One step per boot;
the app forces the pads itself, nothing is wired. Builds against the MAIN
firmware's partition table and reads the unit's own `imu_manager` settings.

Run (hardware):
    pytest --target esp32s3 pytest_imu_manager.py

The bench runs the same app through `.\\test.ps1 target imu_manager`, which
passes on `TEST DONE` (the app prints `TEST FAILED` in its place when a check
did not hold). This file keeps the strict marker sequence.
"""
import pytest


@pytest.mark.esp32s3
def test_imu_manager(dut):
    # Step 0: a healthy start, then SDA goes low while the firmware runs.
    dut.expect_exact("IMU STEP 0 line_low_while_running")
    dut.expect("BUS start=ESP_OK held=0 fault=0 detail=\"\" ms=\\d+")
    dut.expect("IMU START returned=1 ok=1 ms=\\d+")
    dut.expect("RUN setup ok=1 apex_config1=0x[0-9a-f]{2}")
    # the poll task notices (five failed polls), the bus names the line
    dut.expect("RUN held lost=1 detail=\"SDA low \\(GPIO \\d+\\)\" "
               "after_ms=\\d+")
    # a read with the line held comes back with an error (it used to wait
    # for ever, with the bus taken)
    dut.expect("RUN held read returned=1 failed=1 ms=\\d+")
    # line free again, a part of the chip's setup dropped behind the
    # manager's back: the next retry (within 30 s) sets the chip up again
    dut.expect_exact("RUN setup dropped=1 apex_config1=0x00")
    dut.expect("RUN back=1 apex_config1=0x[0-9a-f]{2} after_ms=\\d+",
               timeout=40)
    dut.expect("STACK imu_detector free=\\d+")
    dut.expect_exact("IMU STEP 0 passed")

    # Steps 1 and 2: a line low from before the bus exists. The bus reports
    # it and latches the fault code; the IMU's start RETURNS with an error
    # (it stopped the boot until 2026-12-14).
    for step, name, line, mask in ((1, "sda_low_at_start", "SDA", 1),
                                   (2, "scl_low_at_start", "SCL", 2)):
        dut.expect_exact(f"IMU STEP {step} {name}")
        dut.expect(f"BUS start=ESP_FAIL held={mask} fault=1 "
                   f"detail=\"{line} low \\(GPIO \\d+\\)\" ms=\\d+")
        dut.expect("IMU START returned=1 ok=0 ms=\\d+")
        dut.expect_exact("BUS freed held=0")
        dut.expect_exact(f"IMU STEP {step} passed")

    # Step 3: the LED controller left in the middle of the byte it sends (as
    # a reset in the middle of a read leaves it). It keeps SDA low; the bus
    # clear of i2c_bus_start() frees it: one I line, no fault.
    dut.expect_exact("IMU STEP 3 chip_cut_off_in_a_transfer")
    dut.expect_exact("CUT acked=1 sda=0 scl=1 sda_later=0")
    dut.expect_exact("i2c_bus: a line was low at the start")
    dut.expect("BUS start=ESP_OK held=0 fault=0 detail=\"\" ms=\\d+")
    dut.expect("IMU START returned=1 ok=1 ms=\\d+")
    dut.expect_exact("RUN read ok=1")
    dut.expect_exact("IMU STEP 3 passed")

    # Step 4: live data on at 200 a second from a chip in low power (until
    # 2026-12-16 the accelerometer stopped measuring there and the start
    # failed), with the WebSocket component never started (the stream task's
    # question stopped the boot that day). Then the line low and the chip
    # switched off: the live data comes back by itself. Then the way to sleep.
    dut.expect_exact("IMU STEP 4 live_data")
    dut.expect("IMU START returned=1 ok=1 ms=\\d+")
    dut.expect("LIVE start samples=\\d+ differ=\\d+ of \\d+ g=\\d\\.\\d+ ")
    dut.expect_exact("LIVE held stale=1")
    dut.expect("LIVE back=1 modes=0x0f after_ms=\\d+", timeout=40)
    dut.expect("LIVE back samples=\\d+ differ=\\d+ of \\d+ g=\\d\\.\\d+ ")
    dut.expect("LIVE stopped=1 modes=0x02 apex_config1=0x[0-9a-f]{2} ")
    for task in ("imu_detector", "imu_live", "imu_ws"):
        dut.expect(f"STACK {task} free=\\d+")
    dut.expect_exact("IMU STEP 4 passed")
    dut.expect_exact("TEST DONE")
