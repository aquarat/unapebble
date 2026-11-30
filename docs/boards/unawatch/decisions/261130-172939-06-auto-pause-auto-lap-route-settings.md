# Auto-pause, auto-lap and the route as settings that apply mid-activity

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: agent

## Context
The engine already closed laps by distance (`auto_lap_mm`) and auto-paused, both fixed per sport.
The menu changes them, and the route, at any time, and changing them must not disturb the
recording.

## Decision
- Auto pause: on or off. Auto lap: off, or every 0.5, 1, 2, 5 or 10 km or miles (the unit in
  Settings); defaults as before, 1 for Run and Walk, 5 for Bike.
- `sport_engine_set_auto()` changes both at any time. Turned off while auto-paused, the activity
  resumes and an auto-resume event is recorded, as if it had moved. A lap already longer than a
  new auto-lap distance closes at the next second, at that distance, the rest carried over.
- Route shown or hidden: hidden, it is neither drawn nor followed (no distance to go, no
  off-course alert); shown again, following starts afresh. Clear the route deletes the stored
  route, as the Maps app does, after a second Select.

## Consequences
Laps keep closing by distance only; no laps by time.
