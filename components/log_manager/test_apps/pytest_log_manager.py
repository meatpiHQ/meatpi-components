"""On-target tests for log_manager: capture, sink routing, runtime level,
the flush before a restart, drop-oldest backpressure, PSRAM ring surviving a
real esp_restart().
Builds against the MAIN firmware's partition table (standard rev 2.1).

Run (hardware):
    pytest --target esp32s3 pytest_log_manager.py
"""
import pytest


@pytest.mark.esp32s3
def test_log_manager(dut):
    # Phase 1
    dut.expect_exact("INIT ok=1")
    dut.expect_exact("SINK saw_probe=1 lines_gt0=1")
    dut.expect_exact("LEVEL filtered=1 passed=1")
    # a descriptor below INFO: quiet across a wildcard, raised by name,
    # quiet again after the next wildcard (2026-11-14)
    dut.expect_exact("QUIET kept=1 raised=1 again=1")
    dut.expect("LEVELS used=\\d+ cap_ge_64=1")
    # log_manager_flush() from a task above the log task: every line logged
    # before the call is on the sinks when it returns, and it had lines to
    # wait for (2026-12-10)
    dut.expect_exact("FLUSH ok=1 all=1 ring=1 waited=1 idle=1")
    dut.expect_exact("DISABLE unchanged=1")
    dut.expect_exact("BACKPRESSURE dropped_gt0=1")
    dut.expect_exact("PHASE1 rebooting")

    # Phase 2 (after the real reboot): pre-reset lines are still in the ring.
    dut.expect_exact("INIT ok=1")
    dut.expect_exact("RING survived=1 has_boot_mark=1")
    dut.expect_exact("RINGCLEAR empty=1")
    dut.expect_exact("TEST DONE")
