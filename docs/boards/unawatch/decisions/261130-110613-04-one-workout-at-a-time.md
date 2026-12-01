# One workout at a time, said plainly

- Status: Accepted
- Date: 2026-11-30 11:06 UTC
- Decided by: maintainer (the limit stays, and is to be explicit); agent (how)

## Context
The workout service runs one workout. A Sport app started while the Workout app had one ran
without heart rate and steps, silently (261128-142535-01), and the Workout app, opened while a
Sport app's workout ran, showed it as its own.

## Decision
- The workout service records which client started the workout, the Workout app or the Sport
  apps (`workout_service_start_workout_for()`, `workout_service_get_current_workout_client()`).
- The Sport apps' ready screen says **Workout app busy** and "One workout at a time: stop it
  there first" while the Workout app has a workout, and Select only buzzes; a start or a resume
  that meets one is refused the same way.
- The Workout app, opened or starting while a Sport app has the workout, says "A Run, Walk or
  Bike workout is recording. Stop it in that app first."
- A Sport workout left in the service with no Sport app running (an app that crashed) is taken
  over by resuming its activity, or stopped when the user starts a new one.

## Consequences
261128-142535-01's last consequence no longer holds. Since leaving a Sport app saves its
activity, the Workout app meets a Sport workout only after a crash of the Sport app.
