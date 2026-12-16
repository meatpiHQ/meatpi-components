# The live data of the motion sensor: what an app reads

Acceleration, rotation and temperature, 25 to 200 times a second, and once
WiCAN knows how it hangs in the car also yaw rate, braking and
acceleration, cornering, pitch and roll. The same bytes over WiFi and over
Bluetooth.

| | WiFi | Bluetooth |
|---|---|---|
| Where | WebSocket `ws://<wican>/ws/imu`, binary messages | service `FFF0`, subscribe to `FFF9` (notify) |
| One message | one whole frame | one whole frame from an MTU of 51 on; below that a frame is cut into several notifications |
| Frames | up to 25 a second | up to 25 a second |
| To WiCAN | nothing: what is sent is dropped | `FFFA` is there for a later version; what is written is dropped |
| Rights | as for the web page: with an admin password the WebSocket asks for the login (`websocket_manager` README) | a paired phone |

**It is off by default.** Switch it on in the web UI (the page Advanced,
the card "Motion (IMU)": "Live motion data") or with the settings key
`live` of `imu_manager`, then restart. The row "Live values" there shows the
newest sample in numbers. While it is off the WebSocket is open but silent,
`FFF9` / `FFFA` do not exist, and `GET /api/imu` says `"live":false`.

A single reading without a stream: `GET /api/imu` (`HTTP_API.md`
section 6e), over Bluetooth through `ble_http`.

WiFi and Bluetooth at the same time: with the factory settings WiCAN's
WiFi pauses while a phone is connected over Bluetooth
(`ble_manager` README, `sta_ble_handover`). An app picks one of the two.

## 1. The frame

Every number is little endian. A frame is a header of 8 bytes and a
payload.

```
off 0  u8   magic    0x4C
off 1  u8   version  0x01
off 2  u8   type     0x20 = motion sensor samples
off 3  u8   flags    0
off 4  u16  seq      counts every frame this WiCAN sends on this link,
                     wraps after 65535
off 6  u16  length   bytes of payload that follow, at most 480
```

Rules for a reader:

- Take the frame's end from `length`, never from the end of a message or
  a notification.
- Skip a frame whose `type` you do not know: later versions may add some.
- A gap in `seq` is a frame that did not arrive (a notification the phone
  dropped, a message a slow WebSocket client did not get). Nothing is
  repeated: every sample carries its time, go on with the next one.
- When the bytes at a frame's start are not `4C 01`, a piece of a frame was
  lost: drop bytes up to the next `4C 01 20`.

## 2. The payload of type 0x20

```
off 0   u8   count        samples in this frame, 1 to 33
off 1   u8   sample_size  bytes of one sample: 14, or 24 with the car's
                          values
off 2   u8   status       bit 0: the car moves (the activity state)
                          bit 1: the yaw rate is valid
                          bit 2: the other four car values are valid too
off 3   u8   accel_range  full scale of the acceleration, g (2, 4, 8, 16)
off 4   u16  gyro_range   full scale of the rotation, degrees a second
                          (250, 500, 1000, 2000)
off 6   u16  rate         samples a second, as set
off 8   i16  temp         temperature of the chip, 0.01 degrees Celsius
off 10  u16  reserved     0
off 12  u32  ts_ms        time of the first sample, milliseconds since
                          WiCAN started, wraps after 49.7 days
off 16       the samples, sample_size bytes each
```

One sample:

```
off 0   u16  dt      time after ts_ms, in 0.1 ms
off 2   i16  ax      acceleration, counts: g = ax * accel_range / 32768
off 4   i16  ay
off 6   i16  az
off 8   i16  gx      rotation, counts: degrees a second
off 10  i16  gy      = gx * gyro_range / 32768
off 12  i16  gz
                     only with sample_size 24:
off 14  i16  yaw     yaw rate, 0.01 degrees a second, positive to the left
off 16  i16  accel   0.001 g, positive speeding up, negative braking
off 18  i16  corner  0.001 g, positive in a left turn
off 20  i16  pitch   0.01 degrees, positive with the nose up
off 22  i16  roll    0.01 degrees, positive leaning to the right
```

- Step through the samples with `sample_size`, not with a fixed 14 or 24:
  a later version may append to a sample.
- `sample_size` is 24 from the moment level is known. Until forward is
  known too (status bit 2) `accel`, `corner`, `pitch` and `roll` are 0 and
  mean nothing.
- The time is that of the reading inside WiCAN, good to about a
  millisecond. Use it for integration; the time of arrival is not.
- The rotation is as the chip reads it, with its zero offset (about 1
  degree a second on our bench unit). `yaw` has the offset taken off.
- The rate is the rate of WiCAN's own clock: 50 a second means a sample
  each 20 ms. A sample that could not be read is left out, not repeated;
  `dt` shows it.
- **Now and then a sample comes about 25 ms late.** While WiCAN erases a
  block of its own flash (it saves a setting, or a file in its internal
  storage) the sensor is not read. The samples that fall into that time are
  left out, and the next one carries its true time. Work with the times,
  never with "every sample is 20 ms".
- The Z rotation is noisier than X and Y. At rest on our bench unit: about
  0.15 degrees a second (standard deviation) at 25 samples a second, 0.28
  at 50 and 0.78 at 200, against 0.03 to 0.07 on X and Y. It is the
  sensor's own noise: integrated over time it averages out.

## 3. The axes

The sensor sits on WiCAN's circuit board, and its axes belong to WiCAN,
not to the car. Looking at the end with the USB connector, the SD card
slot on the left:

| Axis | Points |
|---|---|
| +X | to the right |
| +Y | away from you, into the car's OBD port |
| +Z | up |

An axis that points up reads +1 g while the car stands. Rotation follows
the right-hand rule: with the thumb along the axis, positive is the way
the fingers curl, so a left turn is positive around an axis that points
up.

How WiCAN hangs in the OBD port is different in every car. Either the app
works that out itself from the raw values, or the driver sets up "Level
and direction" once in the web UI and the app reads the car's values.

## 4. Level and direction

`POST /api/imu/level` with `{"action":"measure"}` starts it, the web UI
does the same:

1. The car stands on level ground. After three seconds without movement
   WiCAN knows where up is and what the gyro reads at rest. From here on
   `yaw` is valid (status bit 1).
2. The car is driven. Speeding up and braking on a straight road tell
   which way the car points, the first corners tell the front from the
   back. Two pushes that agree and about one corner are enough, so it
   takes a few minutes of ordinary driving. From here on the other four
   values are valid (status bit 2).

Both are kept across restarts. They belong to one car and one way of
plugging WiCAN in: set them up again after a move. The gyro's offset moves
with the temperature; WiCAN follows it whenever the car stands.

`accel` and `corner` are what the car does: the part of gravity that a hill
or a leaning body adds is taken off. `pitch` and `roll` are those of the
car against level ground, the hill included. On a very long and very even
push (a few hundredths of a g for more than four seconds on a road without
a tremor) WiCAN cannot tell the push from a slope, and `accel` goes back to
0.

## 5. An example

One raw sample, frame number 7, 50 a second, ranges 2 g and 500 degrees a
second, 34.50 degrees Celsius, read 123456.5 ms after the start:

```
4C 01 20 00 07 00 1E 00                            header: type 0x20, seq 7,
                                                   30 bytes follow
01 0E 00 02 F4 01 32 00 7A 0D 00 00 40 E2 01 00    1 sample of 14 bytes,
                                                   status 0, 2 g, 500, 50 a
                                                   second, 3450, 123456 ms
05 00                                              + 0.5 ms
64 00 38 FF 00 40                                  100, -200, 16384:
                                                   0.006, -0.012, 1.000 g
0A 00 71 FD E2 01                                  10, -655, 482: 0.15,
                                                   -9.99, 7.35 degrees/s
```

The host test `test_frame_the_documented_example` holds the firmware to
these bytes.

Reading it in Python:

```python
import struct

def samples(frame):
    magic, ver, kind, _, seq, length = struct.unpack_from("<BBBBHH", frame, 0)
    if magic != 0x4C or ver != 1 or kind != 0x20:
        return
    count, size, status, a_fs, g_fs, rate, temp, _, ts = \
        struct.unpack_from("<BBBBHHhHI", frame, 8)
    for i in range(count):
        at = 24 + i * size
        dt, ax, ay, az, gx, gy, gz = struct.unpack_from("<H6h", frame, at)
        s = {"t_ms": ts + dt / 10,
             "accel": [v * a_fs / 32768 for v in (ax, ay, az)],
             "gyro": [v * g_fs / 32768 for v in (gx, gy, gz)]}
        if status & 2:
            yaw, acc, corner, pitch, roll = \
                struct.unpack_from("<5h", frame, at + 14)
            s["yaw_rate"] = yaw / 100
            if status & 4:
                s.update(braking=acc / 1000, cornering=corner / 1000,
                         pitch=pitch / 100, roll=roll / 100)
        yield s
```

## 6. Is everything arriving?

`GET /api/imu` counts for each link what went out (`streams.websocket`,
`streams.bluetooth`: `frames`, `samples`, `dropped`) beside what was read
from the chip (`samples`, `errors`, `late`). `dropped` is what a link could
not take: a phone that accepts notifications too slowly for the rate, a
WebSocket client that fell behind.

Measured over Bluetooth on 2026-12-16 (a Linux central with an MTU of 517,
about 25 frames a second in both cases): 50 samples a second without the
car's values are 1.3 KB/s, 200 a second with them 5.5 KB/s; nothing was
dropped. At an MTU of 23 use 50 a second or less (not measured).

## 7. While the live data is on

The motion sensor's other work goes on: the activity state, the bump event.
The bump detector compares each sample with the one before it. With live
data the accelerometer takes 100 to 400 samples a second in place of 50 and
filters them, so two samples in a row differ less and the same knock may
stay under the threshold. If bumps matter to you, try the threshold again
after switching the live data on. (How much less is not measured.)

When WiCAN goes to sleep the stream ends and the gyro is switched off. It
is back after the wake-up.

## 8. Reference clients

Both are in the firmware's repository, `tools/testbench/`:

- `lib/imu_stream.py`: reads the frames in plain Python, with the counting
  of gaps. Run as a program it checks itself against the example above.
- `ble/ble_imu_pi.py`: the Bluetooth side with `bleak` (pair, subscribe to
  `FFF9`, read).

## 9. Changes

| Firmware | |
|---|---|
| 6.0.0-beta.19 | first version |
