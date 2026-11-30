# Sport workouts in Health: no auto-paused time, no "way to go" over the summary

- Status: Accepted
- Date: 2026-11-30 11:06 UTC
- Decided by: maintainer (the fixes); agent (how)

## Context
261128-142535-01 left two things as consequences: Health's duration for a sport activity
included auto-paused time, unlike the Sport timer and the FIT file, because auto-pause did not
pause the workout service, whose steps the apps resume on; and stopping showed the workout
service's "way to go" notification over the Sport summary.

## Decision
- `workout_service_set_auto_paused()`: auto-paused time does not count toward the workout's
  duration, as a pause, while steps, distance and heart rate keep coming in. A pause and an
  auto-pause together count once. The Sport apps set it each second from the engine's state.
- A workout started by the Sport apps is saved to Health without the notification.

## Consequences
261128-142535-01's first two consequences no longer hold. A Sport workout of less than a
minute without its auto-paused time is not saved to Health, as with any workout. Steps taken
while auto-paused still count in Health's session.
