# imu_shaker: a motor that shakes the WiCAN on command (bench instrument)

A firmware for a second board, not for the WiCAN: a Seeed XIAO ESP32-S3
that drives a small vibration motor (an LRA) through a TM6605 haptic
driver. The motor is fixed to the case of the unit under test, the XIAO
hangs on the bench PC by USB, and a bench script tells it what to play.
The shaker keeps a record of every vibration with its own clock, so a
bench can hold what the WiCAN's motion sensor reported (`imu.bump`,
`imu.motion`, `GET /api/imu`) against what was really played, and can do
so again tomorrow with the same knocks at the same milliseconds.

It lives here because it exists to test `imu_manager`. It is its own
ESP-IDF project (own `sdkconfig.defaults`, the default partition table):
the rule that a test app builds on the main firmware's configuration is
about apps that run on the product, and this never does.

- PC side (in the wican-fw repo): `tools/testbench/lib/imu_shaker.py` (the
  client), `tools/testbench/imu/imu_shaker_check.py` (the shaker checked
  on its own), `tools/testbench/imu/imu_shake_bench.py` (the WiCAN's
  motion sensor against the shaker, `.\test.ps1 imushake`),
  `tools/testbench/instruments/imu_shaker/` (the BenchBoard chip).
- Pure logic, host-tested with the component's suite
  (`../host_test`, 16 of its 31 cases): the effect table, the schedule
  and the command parser.

## Tools and versions

| Part | What | Version / note |
|---|---|---|
| Board | Seeed Studio XIAO ESP32-S3 | 8 MB flash; its USB-C is the chip's own USB Serial/JTAG (303A:1001, the serial number is the MAC) |
| Motor driver | DFRobot DRI0056, "Gravity: I2C Haptic Motor Driver for LRA Motors" | Titan Micro TM6605 (datasheet V1.1), I2C address 0x2D, 10 k pull-ups to VCC on the module |
| Motor | the LRA that comes with the module | driven at its own resonance, which the chip tracks between 140 and 220 Hz |
| Firmware | this directory | `imu_shaker` 1.0.0, ESP-IDF 6.1 |
| PC | Python 3.10 with pyserial 3.5 | Windows: the inbox USB serial driver, nothing to install |

## Wiring

| Module wire | XIAO pad | |
|---|---|---|
| Red (VCC) | 3V3 | 3.3 V keeps the module's pull-ups, and so the I2C lines, at 3.3 V. Not 5 V: the pads are not 5 V tolerant |
| Black (GND) | GND | |
| Green (SDA) | D4 (GPIO5) | |
| Blue (SCL) | D5 (GPIO6) | 100 kHz |

The motor: flat and tight on the WiCAN's case (double-sided tape, no
slack: a loose motor rattles and adds knocks of its own after it
stopped), its two wires relieved so they do not pull on it. The unit
itself on something that lets it move (foam, a cloth), not clamped to a
heavy desk. Which axis of the sensor the motor shakes, and how hard, is
what the bench's coupling leg measures. On this bench the motor sits on
the box the unit is plugged into. The first runs there (2026-12-15), with
the motor held by sticky tape and rattling: a buzz spread the sensor's
samples about 1.4 g on x, and a knock's vibration was gone 300 ms after
it began. A firm mount may read differently.

The XIAO's user LED (GPIO21) is lit while the motor is driven.

## Build and flash

```powershell
.\build.ps1                 # build into .\build
.\build.ps1 -Flash COM22    # build, then flash over the board's USB port
.\build.ps1 -Clean          # a full rebuild
```

ESP-IDF 6.1 at `C:\esp\v6.1\esp-idf` with the tools in `C:\Espressif`
(`-IdfPath`, `-IdfTools`, `-IdfVenv` name other places). The port is
whatever number the PC gave the board:
`python tools\testbench\detect_ports.py` in wican-fw prints it as
`imu_shaker`.

A board that runs this firmware (or any firmware with the USB
Serial/JTAG console) is flashed with no button. A board that runs
something else on its USB (MicroPython, a TinyUSB firmware) must be put
into the ROM bootloader once: hold BOOT while plugging it in, or ask that
firmware for its bootloader.

Expected at the end of a build: `OK: ...\build\imu_shaker.bin (211616
bytes, ...)`, zero compiler warnings in `main/`. After a flash the board
answers `id` (below).

## Bring-up, step by step

Paths are those of the wican-fw repo; the PC needs Python with pyserial.

1. Wire the module to the XIAO (the table above) and plug the XIAO into
   the PC.
2. `.\build.ps1 -Flash COMx` here. Pass: `OK: flashed over COMx`.
3. `python tools\testbench\lib\imu_shaker.py id`. Pass: one line that
   starts with `imu_shaker` and has `present=1`, then `OK`. `present=0`:
   the driver does not answer, check the four wires (`scan` lists who
   does). `no 303A:1001 port with the serial ...`: the board is another
   one than the bench's, set `WICAN_SHAKER_SERIAL` to the serial number
   the message lists for it.
4. `python tools\testbench\lib\imu_shaker.py buzz 1000 5 1000`. Pass: the
   motor vibrates one second on, one second off, five times, in step with
   the XIAO's LED. The LED alone: the motor's two wires.
5. `python tools\testbench\imu\imu_shaker_check.py`. Pass: `IMU SHAKER
   CHECK PASS`. Any `FAIL:` line names what did not hold.
6. Fix the motor to the unit's case (Wiring, above) and run
   `.\test.ps1 imushake`. Pass: `IMU SHAKE PASS`. A run that ends at
   `coupling` with exit 2 says the motor does not reach the sensor.

## The command line

115200 8N1 on the USB port (the rate does not matter on USB). One command
line in (CR, LF or CR LF; at most 120 characters, 8 words; case does not
matter; numbers decimal or `0x` hex), then:

- data lines of `key=value` words and a closing line `OK`, or
- one line `ERR <word> <text>`.

The firmware writes nothing nobody asked for, apart from the ESP-IDF log
(`I (1234) tag: text`), which a client skips by its shape. A line is sent
whole or not at all, and a reply line waits up to 2 s for the PC to take
it; `status` counts the lines that had to be dropped (`out_dropped`).
`echo on` gives a person at a terminal an echo and a prompt.

| Command | What it does | Data line(s) of the reply |
|---|---|---|
| `id` | who is there | `imu_shaker fw=1.0.0 chip=tm6605 addr=0x2D present=1 sda=5 scl=6 mac=44b176ad3474` |
| `status` | the player and the board | `state=idle\|armed\|playing run= step=a/b pass=a/b left_ms= chip= asleep= i2c_err= segments= prog_steps= echo= out_dropped= uptime_ms= stack_free=<command line>/<player>` |
| `time` | the shaker's clock | `t_ms=` (ms since its start) |
| `scan` | who answers on the I2C bus | `found=0x2D count=1 chip=1` |
| `effects` | the chip's 44 effects | `effect=<n> ms=<datasheet length> name=<name>` each |
| `scenarios` | the named scenarios | `scenario= arg= default= min= max= what=<text>` each |
| `help` | the commands | text |
| `effect <n> [count] [gap_ms]` | one of the chip's effects, `count` times, `gap_ms` of rest between (default 100) | the play reply |
| `buzz <ms> [count] [gap_ms]` | continuous vibration for 10 to 600000 ms | the play reply |
| `knock [count] [gap_ms]` | a sharp click (effect 1); the gap defaults to 700 ms | the play reply |
| `play <scenario> [number]` | a named scenario | the play reply |
| `prog clear` / `prog show` / `prog add effect <n>` / `prog add buzz <ms>` / `prog add wait <ms>` | a list of up to 64 steps kept on the shaker (`e`, `b`, `w` for short) | `step= kind= effect= ms=` each for `show`, then `steps= active= total_ms=` |
| `prog run [passes]` | play that list, up to 10000 times | the play reply |
| `after <ms> <a play command>` | arm now, start later (up to 24 h) | the play reply, `delay_ms` set |
| `stop` | end what is armed or playing, at once | `stopped=0\|1 run=` |
| `log [first]` | the record from segment `first` on | `seg= run= kind=effect\|buzz effect= t_ms= ms= measured= ok=` each, then `next=` |
| `log clear` | empty the record | |
| `sleep` / `wake` | the chip's sleep mode (a play wakes it by itself) | |
| `raw <reg> <value>` | one register write, for bring-up (also while a program plays) | |
| `echo on\|off` | echo and prompt for a terminal | |
| `reboot` | restart the shaker | |

**The play reply:** `run=<number> steps= passes= active=<vibrations>
delay_ms= total_ms=<first start to last end> start_ms=<the shaker's clock
at the first start>`. It comes at once; the program plays behind it.
While one is armed or playing, another play, `sleep` and `wake` answer
`ERR busy` (`raw` goes through: it is the bring-up tool).

**Error words:** `unknown_command`, `bad_args` (a word missing or not a
number), `out_of_range`, `bad_effect` (not one of the 44), `bad_scenario`,
`prog_full`, `prog_empty` (nothing in the list that vibrates), `too_long`
(the line), `busy`, `no_chip` (the driver did not answer at the start),
`i2c` (a write failed twice).

**The record.** Every vibration is one segment: its number, the run it
belongs to, `t_ms` = the shaker's clock when its play command went to the
chip, `ms` = its length. For a buzz and for anything `stop` cut short the
length is measured from start to stop (`measured=1`); for an effect it is
the datasheet's length (`measured=0`). `ok=0`: the chip did not take the
command. A segment is in the record from its start. The last 128 are
kept; a restart empties it and starts the run numbers again.

## How it plays

Every play command becomes one program: steps (an effect, a buzz, a wait)
played `passes` times. Its whole schedule is fixed at the start in
microseconds of the shaker's clock, so a late step does not push the ones
behind it. Measured on the board (`imu_shaker_check.py`, 2026-12-15, by
the shaker's own clock): every start within 1 ms of its planned time, a
buzz within 1 ms of its asked length (the check allows 2 ms).

- A buzz is the chip's 10 s effect (118) cut by a stop. A buzz longer than
  8 s is stopped and started again every 8 s: a dip of a few milliseconds
  in the vibration at each.
- Two vibrations never touch: 20 ms are kept between the end of one and
  the start of the next, because the chip ignores an effect sent while
  another plays.
- A wait behind the last vibration is not played, and not counted in
  `total_ms`.

## The scenarios, and what each is for

| Scenario | What is played | The motion sensor feature it exercises |
|---|---|---|
| `knock` | one sharp click (65 ms) | a single bump: a door, a knock on the case. One `imu.bump` per knock, none lost, none doubled; the axis bits |
| `tick` | one flash strike (20 ms), the chip's shortest effect | the faintest bump: where a threshold stops seeing it |
| `levels` | five effects 1.5 s apart: flash strike, light tap, medium click, sharp click, strong alert | which strengths are a bump at a given `wom_threshold` (choosing a threshold for "a door, not a passing truck") |
| `burst [count]` | sharp clicks 100 ms apart (10 by default, 2 to 50) | bumps faster than the 500 ms publish gate: a few events, never a flood |
| `drive [seconds]` | one continuous buzz (10 s by default, up to 600) | sustained motion: `imu.motion active`, held while it lasts, `stationary` after `stationary_s` |
| `rumble [seconds]` | 0.3 s on, 0.2 s off | sustained motion with pauses in it: stop and go, and whether pauses shorter than `stationary_s` flap the state |
| `rampup` | from nothing to full in 650 ms | a slow start: the wake detector compares each sample with the one before, so a slow rise is its hard case |
| `rampdown` | from full to nothing in 620 ms | the same for the end |

And the commands that make new ones without a new firmware:

- `knock <n> <gap>`, `effect`, `buzz` with a count: counting. N knocks in,
  N events out, at any spacing.
- `prog`: a pattern of your own (a door that closes twice 150 ms apart, a
  knock inside a drive, an hour of traffic: `prog run 10000`).
- `after <ms> ...`: the shake comes later. The bench arms the shaker, puts
  the WiCAN to sleep, and the motion arrives while it sleeps. This is how
  wake on motion can be tested once the firmware has it (today "wake on
  motion" publishes `imu.bump` and does not wake the device), and how
  rules and alerts on motion while asleep can be.
- `stop`: a vibration that ends at a moment the bench chooses.

Features this instrument is meant to help build next: wake from sleep on
motion, an alert on motion while parked (towing, a break-in), the start
and end of a trip from motion alone, a threshold calibration that says in
mg what a knock on this car's dashboard is.

## What it cannot do

- **It is not a car.** An LRA shakes at 140 to 220 Hz with a small
  amplitude. A driving car moves the sensor at a few hertz, much harder.
  On the first unit (2026-12-15) the chip's detector of sustained motion
  did not answer this motor: no `imu.motion active` for a 20 s buzz nor
  for six other patterns (0.3 s on 0.2 s off, pulses at 0.5, 1 and 5 Hz,
  knocks twice a second, 2 s on 1 s off), while `imu.bump` came every
  600 ms. Whether that detector answers real movement on that unit was
  not shown that day, so this says nothing yet about the firmware. The
  bench's drive leg notes a missing `imu.motion` and fails on it only
  with `--expect-motion`.
- **No amplitude setting.** The TM6605 plays 44 fixed effects; strength
  varies only with the choice of effect.
- **Nothing can be read back.** The chip is write-only: the record is what
  the shaker sent. That the mass moved is seen by the LED (a person) or by
  the WiCAN's own accelerometer (the bench's coupling leg).
- **The effect lengths are the datasheet's**, measured by Titan Micro on
  their demo board with their motor, not on this one.
- **The WiCAN samples at 50 Hz.** A 170 Hz vibration read at 50 Hz is
  aliased: single samples from `GET /api/imu` look like noise of the
  vibration's size, not like a sine. Judge the spread of many samples.
- No tilt, no free fall, no rotation: a motor cannot turn the unit over.

## Traps

- **Its USB ids are ECU sim v2's.** The simulator's debug port is also a
  303A:1001 port, and a careless open of that one resets the simulator,
  which powers the unit under test. The PC side therefore finds the shaker
  by its USB serial number alone (`44:B1:76:AD:34:74` on this bench;
  another board: `WICAN_SHAKER_SERIAL`) and never opens a port to see what
  it is.
- **Open the port with DTR and RTS released.** The pattern that resets an
  ESP32 over this port needs them driven; `lib/imu_shaker.py` presets
  both off. A program that opens the port its own way may restart the
  shaker: its record and run numbers begin again, and the client says so
  (`ShakerError("reset")`).
- **Replies through stdio lose bytes.** With the USB Serial/JTAG driver
  installed, ESP-IDF's stdout writes character by character and drops
  what the PC did not take within 50 ms. On 2026-12-15 a 9 kB `log` reply
  came back with about 1150 bytes missing from its middle and still ended
  in `OK` (1 read in 20, and two reads in a bench run that never
  answered). The firmware now hands each line to the driver in one piece
  and waits for room (`shaker_console.c`); the client also refuses a
  record whose segment numbers have a gap.
- The I2C slave stretches the clock for at least 13 us after each byte:
  no faster than 400 kHz, and 100 kHz is what was tried.
- A chip asleep (after `sleep`) may drop the first command it wakes on:
  the firmware wakes it with a stop and waits 2 ms before a play.

## Build options (`main/Kconfig.projbuild`)

| Option | Default | |
|---|---|---|
| `SHAKER_I2C_SDA_GPIO` | 5 | pad D4 |
| `SHAKER_I2C_SCL_GPIO` | 6 | pad D5 |
| `SHAKER_I2C_HZ` | 100000 | 10000 to 400000 |
| `SHAKER_TM6605_ADDR` | 0x2D | fixed in the chip |
| `SHAKER_LED_GPIO` | 21 | the XIAO's user LED, active low |

No settings are stored: the shaker starts the same way every time.

## Dependencies

ESP-IDF only (`esp_driver_i2c`, `esp_driver_gpio`,
`esp_driver_usb_serial_jtag`, `vfs`, `esp_timer`, `esp_hw_support`,
`esp_system`), built with `MINIMAL_BUILD`. No MeatPi component: the
shaker shares no code with the product.

## Memory footprint

Internal RAM only (the board's PSRAM is not enabled). Sizes from the
build's map file and from `status` on the board, 2026-12-15.

| What | Where | Size | |
|---|---|---|---|
| The project's own static data | `.bss` | 10,578 bytes | measured: the record 4096 (128 segments), the player's stack 4096, three programs of 64 steps 1580, the log line 256 |
| Command line (the main task) | task stack | 6144 bytes, 4884 free at its lowest | measured after the check and three dry runs of the bench |
| Player task | static stack | 4096 bytes, 2696 free at its lowest | measured, the same runs |
| USB driver buffers | heap | 512 (in) + 2048 (out) bytes | by configuration |
| I2C bus and device | heap | about 1 kB | estimated |
| Whole image | flash | 211,505 bytes (80 % of the 1 MB app partition free) | measured |
| Whole firmware, static | internal RAM | 63,011 bytes of 341,760 | measured |

Nothing is allocated after the start.

## Files

| File | |
|---|---|
| `main/tm6605_effects.c/.h` | the chip's 44 effects with their datasheet lengths (pure) |
| `main/shaker_prog.c/.h` | a program, its limits, its schedule, the scenarios, the error words (pure) |
| `main/shaker_cmd.c/.h` | the command line's parser (pure) |
| `main/tm6605.c/.h` | the chip: two registers, write-only |
| `main/shaker_player.c/.h` | the task that plays a program on its schedule and keeps the record |
| `main/shaker_console.c/.h` | lines in and out on the USB port |
| `main/shaker_exec.c/.h` | one parsed command carried out, its reply |
| `main/shaker_main.c` | the start, then the command loop |
| `build.ps1`, `sdkconfig.defaults`, `main/Kconfig.projbuild` | the build |

## Tests

| Test | Needs | Expected |
|---|---|---|
| Host: `.\test.ps1 host imu_manager` (16 shaker cases among the suite's 31; `tools/testbench/host_gcc_wsl.sh imu_manager` runs the same sources in WSL) | nothing | `31 Tests 0 Failures 0 Ignored` |
| The shaker on its own: `python tools\testbench\imu\imu_shaker_check.py` | this board on USB, the motor wired (it runs for about 8 s in all) | `IMU SHAKER CHECK PASS`, 39 checks, about 40 s |
| The WiCAN's motion sensor against it: `.\test.ps1 imushake` | the motor on a unit, the bench | `IMU SHAKE PASS` (see wican-fw `testing/imushake.md`; the first run on a unit, 2026-12-15, failed with the motor's mount rattling: no PASS on a unit yet) |

Pass and fail of the first two, in full: wican-fw `testing/imu_shaker_check.md`.
