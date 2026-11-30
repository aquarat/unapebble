# Where the menu's status comes from

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: agent

## Context
The menu's top shows the GPS and both heart rate sources (261130-172939-02). The GNSS driver is
being changed on another branch, so the menu must not read it directly.

## Decision
- GPS: from the location service's epochs, as the sensors already read them: the status, the
  satellites used and in view, and the HDOP of the last fix. The quality bar has four steps from
  the HDOP (1.0, 1.5, 2.5), at most two with fewer than six satellites, from the satellites alone
  without an HDOP (`sport_gnss_bars()`).
- Wrist: off when heart rate is off in Settings or the watch has no sensor; before the activity
  "reads at the start", since the sensor is read through the workout service, which starts with
  the activity; during it the rate, or "no reading" (off the wrist or settling).
- Strap: the strap service's state, name, contact and rate.

## Consequences
The wrist is not read on the ready screen, so whether the watch sits on the wrist is only known
once the activity runs.
