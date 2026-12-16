# imu_manager: host unit suite

Unity suite for the component's pure logic: no I2C, no FreeRTOS, the
clock injected. It compiles `imu_manager_policy.c`,
`imu_manager_migrate.c` and, since 2026-12-16, `imu_manager_car.c` and
`imu_manager_frame.c` (the live data); since 2026-12-15 also the three pure
sources of the bench instrument in `../shaker/main` (`tm6605_effects.c`,
`shaker_prog.c`, `shaker_cmd.c`).

Run:

```powershell
.\test.ps1 host imu_manager                           # on rpi001, the IDF linux target (the reference run)
wsl bash tools/testbench/host_gcc_wsl.sh imu_manager  # the same sources with gcc, ASan and UBSan, no Pi
```

## What is covered (67 tests)

`test_main.c` (15):

- the activity state machine: stationary at the start, a motion event
  makes it active, stationary after the time-out, a motion event inside
  the time-out extends it, the clock's wrap;
- the publish gate of the wake detector: one `imu.bump` per 500 ms, across
  the clock's wrap;
- a chip that stops answering: lost after five failed polls in a row, an
  answer resets the count, one retry per 30 s while lost, back at the
  first answer, the retry across the clock's wrap, the activity state
  untouched by it;
- the settings migrations: the keys of version 1 and 2 survive, bad input
  is refused.

`test_car.c` (29, the arithmetic of the live data, against the simulated
car of `car_sim.c`: road, engine and slopes, WiCAN mounted at any angle,
and the sensor's own noise as measured on the bench unit at each of the
four rates):

- rest: the mean and the spread of a block of samples, a gap starts over;
  a car that stands is at rest at 25, 50, 100 and 200 samples a second, a
  car that rolls is not, at any of them;
- level: found for any mounting, waits for rest, gives up after a minute,
  not fooled by a car that pulls away very smoothly;
- forward: two starts and a bend are enough, also in an electric car;
  without a bend there is no forward; reversing out, braking, parking, a
  bend and a ramp are not taken for a start; a crooked start is replaced;
  reversing far does not turn it round; a start on a hill;
- the car's values: yaw rate before forward is known, zero at rest, the
  sign of each of the five, a hill is pitch and not acceleration, a long
  gentle push stays a push, a wrong estimate is put right, half an hour in
  town;
- the record from the flash is checked, the strength of a bump is held for
  the detector.

`test_frame.c` (7, the bytes of `../IMU_STREAM_PROTOCOL.md`): the
document's example byte for byte, many samples and their times, the car's
values and their units, frames that fit the link, one kind of sample per
frame, nothing to send and no room.

`test_shaker.c` (16, the shaker's firmware, see `../shaker/README.md`):

- the effect table: 44 effects, each number once, every one found again,
  a number the chip does not have is refused;
- a program's limits: effect numbers, buzz and wait lengths, the repeat
  count, the delay, a 65th step;
- the schedule: 20 ms kept between two vibrations that follow each other,
  none behind a vibration that is followed by a wait, the same across the
  end of a pass, and waits behind the last vibration neither played nor
  counted;
- the scenarios: each one's steps, its argument's default and range, an
  unknown name;
- the command parser: every command word, the arguments of `effect`,
  `buzz`, `knock`, `play`, `prog` and `after`, `log`, `echo`, `raw`, and
  the error word for each kind of wrong line.

## Expected result

```
...
<path>/test_main.c:252:test_migrate_bad_input:PASS
<path>/test_car.c:645:test_block_mean_and_deviation:PASS
...
<path>/test_frame.c:227:test_cars_values_on_the_wire:PASS
<path>/test_shaker.c:457:test_shaker_effect_table:PASS
...
<path>/test_shaker.c:472:test_shaker_error_words:PASS

-----------------------
67 Tests 0 Failures 0 Ignored
OK
```

No compiler warning (`-Wall -Wextra` in the gcc run).

## Records

- 2026-12-16 10:19, the reference run on rpi001 with the live data's 36 new
  cases: 67 Tests 0 Failures 0 Ignored
  (`test-reports/2026-12-16_1019_host_imu_manager.md`). The run before it
  (10:17) did not link: the linux target needs the maths library named
  (`main/CMakeLists.txt`), the gcc run in WSL names it itself.
- 2026-12-16, the gcc run in WSL (ASan + UBSan): 67 Tests 0 Failures. The
  new cases shown to fail: 26 deliberate faults in copies of
  `imu_manager_car.c` and `imu_manager_frame.c` (a sign, a limit, a step
  left out), each turned at least one test red.
- 2026-12-15 01:40, the gcc run in WSL (Ubuntu, gcc 9.4, ASan + UBSan):
  31 Tests 0 Failures 0 Ignored, no warning. The run on rpi001 was not
  made that night: the bench was held by another run.
- 2026-12-15 09:28, the reference run on rpi001
  (`.\test.ps1 host imu_manager`): 31 Tests 0 Failures 0 Ignored.
- The same night, the new cases shown to fail: three copies of the
  sources broken on purpose in a scratch folder (the 20 ms guard taken
  out: 2 failures, `Expected 85 Was 65` and `Expected 1020 Was 1000`;
  `prog run` allowed on an empty list: 2 failures; an effect 2 added to
  the table: 3 failures).
