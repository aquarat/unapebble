# Configurable data screens per sport

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: maintainer

## Context
Each sport had fixed screens of three fields in its source (`run.c`, `walk.c`, `bike.c`), then
the map. Garmin watches let the wearer choose the screens, their layout and every field, and the
maintainer asked for the same on the watch itself.

## Decision
- Per sport (Run, Walk, Bike), the data screens are a list the wearer edits from the menu (see
  261130-172939-02): add, remove and reorder screens; per screen a layout of 1, 2, 3 or 4 fields
  and each field's metric, from every `SportMetric`, picked by group (Timer, Distance, Pace and
  speed, Heart rate, Elevation, Other).
- The map is an entry of the same list: it can be switched off and moved. Data screens are
  removed rather than switched off; at least one stays.
- "Reset to defaults" puts the screens back as they come.
- The defaults are the screens each sport had, then the map.

## Consequences
At most 8 screens, the map included. Settings are kept per sport (261130-172939-04) and apply at
once, during an activity too. `SportMetric` values are stored, so they are never renumbered.
