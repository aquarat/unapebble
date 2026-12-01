# The wrist's heart rate without Health, and on the ready screen

- Status: Accepted
- Date: 2026-12-01 08:48 UTC
- Decided by: maintainer (heart rate in a workout whether or not Health runs; the wrist's rate on
  the ready screen, Garmin-style); agent (how)

## Context
The maintainer recorded a Run with the watch on the wrist and got no heart rate, though the
PAH8316 driver had read the skin all along. The workout service took heart rate only from
the activity service's `HealthEventHeartRateUpdate` events, and the activity service runs only
with Health's tracking on, which is off by default and which nothing turns on on this watch.
The frontend's HRM subscription (`sys_hrm_manager_app_subscribe`) kept the sensor on, but its
events go to the app's queue, where neither app reads them. The Sport ready screen showed only
a strap. The maintainer asked for heart rate in workouts whatever Health does, and for the
wrist's rate on the ready screen, the sensor starting when the Run, Walk or Bike app opens.

Sources considered for the ready screen: the Sport app's own HRM events (the frontend's
subscription already delivers them to it), or a reading kept by the workout service, which
needs its own subscription for the workout anyway.

## Decision
- **One subscription, the workout service's:** a SysWorkq callback subscription
  (`hrm_manager_subscribe_with_callback`, 1 s, BPM), open while a workout runs or a frontend
  is open (`workout_service_frontend_opened` to `_closed`). Its readings go through the same
  smoothing, zones, averages and calories as before. Without a workout it expires after an
  hour, or after the 10 minute recovery window once a workout stopped with the frontend open,
  as the app's subscription does, in case the frontend never says it closed.
- **No double counting:** while that subscription is open, the activity service's heart rate
  events are ignored; they carry the same sensor's readings.
- **Same gates as Health:** readings outside 40 to 200 bpm are dropped unless off the wrist, as
  the activity service drops them. Being a background subscriber, it gets BPM only while the
  heart rate preference is on, and the HRM manager's charging gate (`hrm plugged`) applies.
- **Lock order:** the HRM manager calls back with its lock held, and the workout service takes
  its own lock before the HRM manager's, so the callback hands each reading to a SysWorkq call
  of its own.
- **The ready screen reads the service:** `workout_service_get_wrist_hr()` gives the last
  reading, no pulse (nothing usable for 5 s), off the wrist, or off (no subscription, or heart
  rate off in the settings). It was chosen over the app's own HRM events so that one
  subscription, one set of gates and one meaning of "no pulse" serve the ready screen, the
  workout and any other frontend; the Workout app needed no change.
- **What the ready screen shows:** a heart and the rate the activity would show
  (`sport_hr_ready`, picking as `sport_hr_select` does): the strap's while it counts, otherwise
  the wrist's rate or "no pulse"; when the wrist gives nothing either, the strap's state as
  before. Under a wrist line, a grey line says what the strap is doing, so that
  "UP: pair a HR strap" stays; the app's name moves up to make room.

## Consequences
- Workouts get the wrist's heart rate with Health's tracking off, in the Sport apps and in the
  Workout app (which on this watch still asks for Health to be enabled before it starts).
- The sensor is on at 1 s from the moment a sport app opens, as it already was through the
  app's subscription. The service's subscription keeps it on about as long as that one did:
  until the frontend closes, until the workout stops (the abandoned workout timer stops one
  left running after about an hour), or through the recovery window.
- Checked on the watch with `hrm plugged allow` and no wrist: the subscription opens with the
  app, the ready screen says "no pulse", a recording starts and stops, and the subscription
  closes with the app. A pulse reaching the workout is checked only by the unit tests.
- With Health on, its own heart rate history is unchanged: the activity service keeps its
  subscription and its events.
- The ready screen's rate is the sensor's last reading, not smoothed; during the activity the
  shown rate is the workout's, median-filtered at low confidence, as before.
