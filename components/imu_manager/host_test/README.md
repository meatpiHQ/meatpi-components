# imu_manager: host unit suite

Unity suite for the component's pure logic: no I2C, no FreeRTOS, the
clock injected. It compiles `imu_manager_policy.c` and
`imu_manager_migrate.c`, and, since 2026-12-15, the three pure sources of
the bench instrument in `../shaker/main` (`tm6605_effects.c`,
`shaker_prog.c`, `shaker_cmd.c`).

Run:

```powershell
.\test.ps1 host imu_manager                           # on rpi001, the IDF linux target (the reference run)
wsl bash tools/testbench/host_gcc_wsl.sh imu_manager  # the same sources with gcc, ASan and UBSan, no Pi
```

## What is covered (31 tests)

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
<path>/test_main.c:247:test_migrate_bad_input:PASS
<path>/test_shaker.c:457:test_shaker_effect_table:PASS
...
<path>/test_shaker.c:472:test_shaker_error_words:PASS

-----------------------
31 Tests 0 Failures 0 Ignored
OK
```

No compiler warning (`-Wall -Wextra` in the gcc run).

## Records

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
