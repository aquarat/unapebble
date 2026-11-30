# UNA Watch: recording and exporting workouts

The watch records runs, walks and rides with its own GPS, with no phone, keeps
them, and gives them to a computer as FIT files, which Strava, Garmin Connect,
intervals.icu and most training tools import. This page is the how-to; the
design is on the board page ({doc}`index`, Workouts) and in the decision log
from 261128-092921-01.

What it records each second: the position, distance, speed and pace, the
elevation (from the barometer, set from the GPS's altitude), the time, the
cadence while the watch counts steps, and the heart rate of a Bluetooth chest
strap and of the watch's own sensor, both at once.

## The buttons

| Button | |
| --- | --- |
| Top right | **Select**: start, pause, choose |
| Bottom right | **Back**: a lap during a workout; leaves a screen |
| Top left | **Up**: the previous screen of data; **held**, the menu |
| Bottom left | **Down**: the next screen of data |

## Recording

1. In the launcher, open **Run**, **Walk** or **Bike**. The watch looks for
   satellites: **Locating GPS...** and how many it uses. Go outdoors, under
   open sky, and keep still: the first fix can take a few minutes, with no
   phone to help it.

   ```{thumbnail} images/workout-ready-searching.webp
   :title: Locating GPS.
   ```

2. **GPS ready**, with a buzz: press **Select** to start after a 3 second
   countdown, or hold it to start at once.

   ```{thumbnail} images/workout-ready.webp
   :title: Ready to start.
   ```

   Indoors, or to start before the fix, press Select twice: the time,
   steps and elevation record, the track once the fix comes. A ready screen
   left 10 minutes turns the GPS off to save the battery; Select searches
   again.

3. During the workout, **Up** and **Down** show the other screens: as they
   come on Run, timer, distance and pace; average and lap pace and lap time;
   heart rate, its zone and cadence; elevation, ascent and the clock; then the
   map. The screens and their fields
   can be changed from the menu (below). The dot at the bottom is green with a
   fix, red without. **Back** closes a lap; laps also close every kilometre or
   mile (every 5 on the bike, and as set in the menu), with a buzz and the
   lap's time and pace.

   ```{thumbnail} images/workout-active.webp
   :title: Timer, distance and pace.
   ```

   ```{thumbnail} images/workout-active-pace.webp
   :title: Average pace, lap pace and lap time.
   ```

   ```{thumbnail} images/workout-active-elevation.webp
   :title: Elevation, ascent and the clock.
   ```

   ```{thumbnail} images/workout-lap.webp
   :title: A lap.
   ```

   The workout pauses itself when you stop (**AUTO PAUSE**) and carries on
   when you move.

4. **Select** pauses and shows **Resume**, **Save** (with the time and
   distance so far) and **Discard**.

   ```{thumbnail} images/workout-pause-menu.webp
   :title: Paused.
   ```

5. **Save** ends it. A workout of a minute or more also goes to Health, which
   says so; Back dismisses it. Then the summary: time, distance, average pace
   or speed, top speed, ascent, laps, each lap. The GPS is off from then on.
   **Back** leaves.

   ```{thumbnail} images/workout-health.webp
   :title: Health has it too.
   ```

   ```{thumbnail} images/workout-summary.webp
   :title: The summary.
   ```

If the watch restarts in the middle of a workout, from a fault or a flat
battery, what it recorded is kept, all but at most the last 10 seconds. Open
the same sport within 30 minutes: it offers to **Resume** (Select), paused,
with its time, distance and laps, or (Down) to save it as it was and start a
new one.

```{thumbnail} images/workout-resume.webp
:title: A workout cut short by a restart.
```

The watch keeps the 30 latest workouts, about 115 KiB an hour each, and
keeps them through firmware updates.

With the GPS on, the watch draws about 12 to 13 mA (measured indoors, the GPS
searching): some 15 hours of recording on a full charge.

## The menu

**Hold Up**, on the ready screen or on any screen during a workout, for the
menu. The workout carries on recording while it is open; **Back** closes it.
At the top it shows the time, the battery, the GPS (off, searching with the
satellites, or the satellites and HDOP of the fix, with a bar of four for its
quality), the watch's own heart rate and the strap's (its name, and its rate
or "no contact").

```{thumbnail} images/workout-menu.webp
:title: The menu on the ready screen (the strap's reading made up with `hrstrap inject`).
```

Below that:

- **Data screens**: the screens Up and Down go through, in order. Select a
  screen to change it: **Layout** (1, 2, 3 or 4 fields), each field by its
  place (Top, Middle, Bottom; Left and Right for the middle of four), **Move
  up**, **Move down** and **Remove**. A field's metric is picked by its group
  (Timer, Distance, Pace and speed, Heart rate, Elevation, Other), then from a
  list with the current one marked. The **Map** is in the list too: switch it
  off or move it. **Add a screen** adds one at the end, **Reset to defaults**
  puts the sport's screens back as they came (Select twice). At most 8
  screens, the map included.
- **Heart rate strap**: pair one, or forget one (below).
- **Auto pause**: on or off.
- **Auto lap**: off, or every 0.5, 1, 2, 5 or 10 km (or miles).
- **Zoom the map**, during a workout: see {doc}`maps`.
- With a route loaded, **Route shown** or **hidden** (hidden, it is neither
  drawn nor followed), and **Clear the route** (Select twice).

```{thumbnail} images/workout-menu-screens.webp
:title: The data screens of Run.
```

```{thumbnail} images/workout-menu-screen.webp
:title: A screen of four fields.
```

```{thumbnail} images/workout-menu-field.webp
:title: Picking a field's metric, here from Pace and speed.
```

```{thumbnail} images/workout-active-four.webp
:title: Four fields: timer, average pace and pace, heart rate (QEMU; a made-up strap reading).
```

Changes apply at once, mid-workout too, without touching what is recorded:
turning auto-pause off while auto-paused carries on at once, and a lap
already longer than a new auto-lap distance closes at the next second. Each
sport keeps its own settings, through restarts and firmware updates; a
damaged settings file is ignored and the sport starts with its defaults.

## A heart rate strap

Any chest strap with the standard Bluetooth Heart Rate Service works (Polar,
Garmin's HRM-Dual and HRM-Pro, Wahoo TICKR and most others); it does not have
to be paired with a phone, nor unpaired from one, though most take only one
connection at a time.

1. Put the strap on: most straps only advertise while worn, with the
   electrodes moist.
2. Open **Run**, **Walk** or **Bike**: the ready screen says
   **Hold UP: menu, HR strap**. Hold **Up**, select **Heart rate strap**, then
   **Pair a strap**. The straps
   heard are listed by name and signal; **Select** the one you wear. Up to
   four are remembered.

   ```{thumbnail} images/workout-strap-pair.webp
   :title: Looking for straps.
   ```

3. From then on, the ready screen looks for the remembered straps as soon as
   the sport opens and shows the strap and its rate when connected. A strap
   that drops out, or is taken off, is looked for again until the workout
   ends.

   ```{thumbnail} images/workout-strap-ready.webp
   :title: The strap connected (here a made-up reading from the shell's `hrstrap inject`).
   ```

During the workout the heart rate field says **STRAP** while the strap's rate
is shown, **WRIST** while the watch's own is (the strap off the skin, or out
of reach). Both are recorded, and both are in the FIT file: the one shown as
the heart rate every tool reads, and each as a field of its own, `strap_hr`
and `wrist_hr`, which tools that know them can chart; the strap's beat-to-beat
(RR) intervals are in it too, for HRV tools. Health's heart rate stays the
watch's own.

```{thumbnail} images/workout-strap-active.webp
:title: The strap's heart rate in a run (a made-up reading).
```

To forget a strap: hold **Up**, **Heart rate strap**, select the strap, and
select it again.

Only one workout runs at a time: while the **Workout** app has one, the
ready screen says **Workout app busy** and does not start; stop it in the
Workout app first.

## Getting the workouts off the watch

### As a USB drive

Plug the watch into a computer: a drive named **UNA WATCH** appears, with one
FIT file for each saved workout, named by its start in the watch's time, its
sport and, for a second one in the same minute, a number:

```text
2026-11-28-1123-run.fit
2026-11-28-1137-walk.fit
2026-11-29-1926-walk.fit
```

Copy them off, then eject the drive before unplugging. The drive is read-only:
nothing on it can be changed or deleted from the computer. A workout being
recorded shows once it is saved; one saved or deleted while the drive is in
use makes the drive go away for a few seconds and come back with the change.
Once ejected, the drive comes back at the next plug-in.

**Settings > System > USB Drive** turns it off (it is on by default): whoever
plugs the watch into a computer can copy the tracks, as with any watch that
shows a drive. Plugged into a charger, the watch gives the USB up after 10 s
and saves its power as usual.

The files are the same, byte for byte, as `workouts.py` below downloads.

It works on Linux (and so should on Android and ChromeOS, which share its
USB storage driver): the drive, its files, copying, ejecting, a workout saved
while plugged in. **macOS does not show the drive yet**: the Mac reads the
watch's USB descriptors and stops there (see the decision log,
261128-142600-01). Windows is not tried yet. On a Mac, for now, get the files
with `workouts.py` below, over the developer access of a debug build; later
they will come over Bluetooth.

### With the developer access

This goes over the USB developer access, so it needs a debug build,
or **Settings > System > Debugging > USB Developer** on: while it is on,
anyone with a cable can read the watch's memory, so turn it off afterwards.

On a computer with Python 3 and the firmware's `tools/una` directory (in its
sources, or the tether host tools of a release), plug the watch in and run:

```shell
python3 tools/una/workouts.py list
python3 tools/una/workouts.py get -o ~/workouts
```

`get` downloads the workouts not downloaded yet, checks them end to end and
names them by their start (UTC), sport and id. `get ID` downloads one,
`get --all --force` all again, `delete ID` deletes one from the watch. If the
watch is plugged into another machine running `bridge.py`, add
`--tcp HOST:4501`.

For example, from the watch used to test this, indoors (the first two
before the watch had set its clock):

```text
$ python3 tools/una/workouts.py list
4b3f6957  2010-01-02 15:42Z?  Run     0.62 km  0:03:14    2 laps  done
4b3f6b38  2010-01-02 15:50Z?  Run     1.46 km  0:08:02    1 laps  done
6b0ab3fb  2026-11-28 10:59Z?  Run     0.00 km  0:00:03    1 laps  done
6b0ab9cf  2026-11-28 11:23Z  Run     0.24 km  0:01:14    2 laps  done
$ python3 tools/una/workouts.py get -o ~/workouts
~/workouts/2026-11-28-112359-run-6b0ab9cf.fit  2385 bytes  6b0ab9cf  2026-11-28 11:23Z  Run     0.24 km  0:01:14    2 laps  done
...
```

A public FIT decoder reads them back, here fitdecode and fitparse through
`tests/pebble/apps/system_apps/sport/check_fit.py`:

```text
2026-11-28-112359-run-6b0ab9cf.fit: ok, 74 records, 2 laps, running 237 m in 74 s, from 2026-11-28T11:23:59+00:00
```

A `?` after the time means the GPS never gave the time during that workout,
so the watch's clock was used; the watch also sets its clock from the GPS
whenever it has the time and no workout is running.

Then upload the files: on Strava, **+ > Upload activity > File**; on Garmin
Connect, **Import Data**; on intervals.icu, **Import**.

```{thumbnail} images/workout-track.webp
:title: The track of an exported workout, drawn from its FIT file (the replayed test route).
```

## Not yet

- The watch's own heart rate sensor has no driver yet: the strap is the only
  heart rate until it does.
- Cadence needs the watch's clock to be set, which it does from the GPS
  before a workout once the GPS has the time.
- No list of past workouts on the watch itself; the computer lists them.
- No phone sync: Bluetooth works now, but the workouts do not go over it
  yet.
