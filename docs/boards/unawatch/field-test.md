# UNA Watch: field tests

The **Field test** app runs the tests that need the watch worn, unplugged and
away from the desk: the wrist heart rate against a chest strap, HRV, the
strap's link, power, GNSS, a run or walk, steps and the IMU. Each test shows
its instructions step by step, logs what it measures to the watch, and ends
with a short result on the screen. The logs come off over USB afterwards.

It is a debug tool: it is only in debug builds and in images for the tether
stub's slot, never in a release `.ota` (decision
261130-134442-01).

## What to bring

- The watch, charged, with the field-test image on it.
- A Bluetooth chest strap (Polar, Garmin, Wahoo...), with water to wet its
  electrodes.
- A phone with a compass app, for the IMU test.
- For the run or walk: a route of known length if you have one (a 400 m
  track, a measured loop).
- Somewhere to sit, and somewhere to lie down, for 5 minutes each.
- Open sky for the GNSS: a park or a field, away from tall buildings.

## Starting

1. **Unplug the watch.** The wrist sensor, steps and the compass's
   calibration stay off while it is plugged in, and plugged in, the charger
   feeds the watch, so the power figures would mean nothing.
2. If the screen shows the tether stub (**Tether v1** at the top,
   **Up: boot slot** at the bottom), press **Up** (top left) to start PebbleOS.
   The watch comes back to that screen after any restart: press Up again.
3. In the launcher, open **Field test**: a menu of the eight tests and
   **Logs**. Under each test is how long it takes, or its last result.

## The buttons

| Button | |
| --- | --- |
| **Select** (top right) | go on, start a capture, take a number |
| **Select** held 1 s | skip the rest of a timed step |
| **Up** (top left) | pair a strap, where a first step says so; a number up |
| **Down** (bottom left) | a number down; Run or Walk in test 6 |
| **Back** (bottom right), twice within 3 s | stop the test: what it logged is kept |

Up and Down held change a number faster. The watch buzzes at each new
step and twice at the end. The bottom line shows the time left, or what
Select does. Back leaves the result screen.

## Pairing the strap

Put the strap on with wet electrodes. On the first step of tests 1 to 4,
press **Up**: the straps paired, and **Pair a strap**. Select it, wait for
your strap in the list, Select it. Back returns to the test. Straps are
remembered; the Sport apps use the same list.

## The tests

Any order; skip what you like. A sensible order: at home 7, 8, 1, 2, 3,
then the first part of 4; outdoors 5, the GNSS part of 4, then 6.

### 1 HR vs strap: about 4 minutes, sitting

Strap on; the watch snug, a finger's width above the wrist bone.

1. Setup: the strap's rate shows when it is connected. Select.
2. Sit still for 3 minutes, arm resting.
3. Take the watch off for 20 s and hold it in the air, sensor away from you.
4. Put it back on, snug, and sit still for 40 s.

Result: the mean absolute difference between wrist and strap (MAD), how
often the wrist had a reading, and the sensor's touch value and pulse
variation on and off the skin, to set the off-wrist detection and the
300 ppm pulse gate. It also records the raw PPG and accelerometer samples.

### 2 HRV at rest: about 6 minutes, lying down

Lie on your back, strap on, watch snug. Select, then lie still for
5 minutes. Result: RMSSD and SDNN of the wrist's beat-to-beat intervals
against the strap's. Raw PPG recorded too.

### 3 Strap link: about 8 minutes

1. Setup: wait until the strap's rate shows, then Select.
2. Pull the strap's electrodes off your skin for 30 s.
3. Put them back for 30 s.
4. Unclip the pod from the strap and leave it off for 2 minutes.
5. Clip it back on and wear it: the step ends when the strap is back
   (3 minutes at most). This times the reconnection.
6. 2 minutes with the phone near: if Gadgetbridge is connected, send
   yourself a notification or two. The log has whether the phone was
   connected and whether the strap's readings kept coming.

### 4 Power: about 13 minutes, then about 6 to 15 outdoors

Unplugged, the watch on a table. The screen updates only every 15 s, so it
costs little.

1. Setup, with the strap off. Select.
2. Idle, 3 minutes.
3. Put the strap on: the step waits for it to connect.
4. Strap connected, 3 minutes (the watch can stay on the table).
5. Wear the watch: the wrist sensor, 3 minutes.
6. Watch and strap together, 3 minutes.
7. GNSS next: go outdoors, then Select. To stop here, Back twice.
8. GNSS searching from a cold start, 2 minutes.
9. Waiting for a fix (up to 10 minutes).
10. GNSS with a fix, 3 minutes.

Result: the mean current of each phase, from 20 s into it.

### 5 GNSS: 10 to 30 minutes, outdoors

Stand still under open sky. Select starts the receiver.

1. Searching: ends at the first fix, the time to first fix.
2. Stand still for 3 minutes: positions, satellites, HDOP.
3. Cold start: the receiver forgets everything and searches again.
4. Warm start: searches again.
5. Walk around for 2 minutes.

The log has the time and place of the first fix. Result: the times to the
first fix, the satellites and HDOP, and how far the standing positions
spread.

### 6 Run or walk: any length, outdoors

Strap on, watch snug. Up or Down chooses Run or Walk; Select opens that
app, and the field test closes.

1. Record the route as usual (see {doc}`workouts`): start, run or walk,
   Select, **Save**.
2. Open **Field test** again: it goes straight to the route's length.
   Up and Down set it in 10 m steps (held: faster); 0 if you do not know it.
   Select.

Result: the distance against the route, and how much of the workout had the
wrist's heart rate and the strap's, and their difference. This is the check
that the Sport app gets the wrist's heart rate unplugged.

### 7 Steps: about 2 minutes

Stand still, arms by your sides. Select, then walk, counting 100 steps, and
Select at 100. Stand still for 15 s, then set the number you counted
(Up/Down) and Select. Result: the watch's count against yours, and the
cadence.

### 8 IMU: about 5 minutes

1. Shake: Select, then flick your wrist sharply 3 times within 15 s.
2. Six orientations: for each, put the watch as asked (flat face up, face
   down, on its edge with 12, 6, 3 or 9 o'clock up), Select, and keep it still
   for 3 s. The screen says OK or WRONG.
3. Compass: turn the watch slowly in every direction, a figure of eight, for
   30 s, away from metal.
4. Four directions: hold the watch flat with 12 o'clock pointing north (your
   phone's compass), Select, keep still for 5 s; then east, south and west.

Result: the shakes counted, the axes right, and the worst heading error. The
log has the magnetometer's raw and calibrated values.

## Logs

Each test run writes `ftNNN-<test>.csv`, and the heart rate tests also
`ftNNN-<test>.ppg`, the raw samples. **Logs** in the menu shows how many
files there are and the free space; Select twice deletes them all. A test
stopped early keeps its log. A test needs about 32 to 256 KiB, the raw
samples about 1.2 MB an hour; the watch keeps 2 MiB free for workouts.

## Getting the results off

Plug the watch into a Linux computer with the firmware's `tools/una`
(the watch's USB developer access is on in this image while it is plugged
in), and run:

```shell
python3 tools/una/fieldtest.py list
python3 tools/una/fieldtest.py get -o ~/fieldtest --summary
```

`get` downloads the logs not downloaded yet, checked by CRC, and `--summary`
prints each one's figures, worked out again on the computer: the heart rate
comparison, the power table, the times to first fix, the step error, the
axes and headings. With the watch on another machine running `bridge.py`,
add `--tcp HOST:4501`. Then:

```shell
python3 tools/una/fieldtest.py summary ~/fieldtest/ft*.csv
python3 tools/una/fieldtest.py csv ~/fieldtest/ft003-link.csv -o ~/fieldtest/csv
python3 tools/una/fieldtest.py trace ~/fieldtest/ft001-hr.ppg
python3 tools/una/fieldtest.py rm all
```

`csv` splits a log into a CSV file per kind of row, `trace` turns the raw PPG
samples into CSV, one row a sample, with the accelerometer's in a second file. The
run's workout itself is a FIT file: `tools/una/workouts.py get ID`, with the
id from the log or the summary.

## Building and installing it

The field test's image is a debug image for the tether stub's slot whose
USB developer access is powered only while plugged in, so that unplugged it
draws what the watch draws (decision 261130-134442-02):

```shell
BOARD=unawatch BUILD_DIR=build-slot docker/build.sh \
    -DCONFIG_BOARD_UNAWATCH_TETHER_SLOT=y -DCONFIG_DEV_USB_FOLLOW_VBUS=y
python3 tools/una/tether/tether.py flash build-slot/pebbleos_resources.bin --boot
```

`CONFIG_APP_FIELD_TEST` is on by default where it may be: in debug builds and
slot images.

## The log's format

Text lines, the first field saying what each is: `I` information
(firmware, time, battery, plugged in), `P` a step starting, `C` the columns
of a kind of sample, `S` a sample, `E` an event, `R` a beat-to-beat
interval (wrist or strap), `X` a result. Times are milliseconds since the
test started. Every test logs a `base` sample each second: the fuel gauge's
current and average current (positive while discharging), voltage, charge,
plugged in, the wrist's and strap's heart rates, the strap's state, the
phone's link and the notifications counted. The `.ppg` file is binary: a
header, then a record a second with the PPG channels' samples, the LED
current, the touch value and the accelerometer's samples
(`pebble/apps/system/field_test/trace.h`).
