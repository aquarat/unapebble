# Metric units by default

- Status: Accepted
- Date: 2026-11-30 10:32 UTC
- Decided by: maintainer (metric default); agent (Kconfig design)

## Context
PebbleOS starts a watch whose user has never chosen units in miles
(`pebble/shell/normal/prefs.c`), and wind speed and temperature follow the
distance units until set on their own, so a new watch also shows mph and
degrees Fahrenheit. The maintainer wants the UNA Watch to start in metric
units. Upstream's boards are left as they are.

## Decision
A Kconfig choice, `UNITS_DISTANCE_DEFAULT` in `pebble/Kconfig`, picks the
default: `UNITS_DISTANCE_DEFAULT_MILES`, the default, or
`UNITS_DISTANCE_DEFAULT_KM`, which `pebble/boards/unawatch.conf` sets for
the UNA Watch and its experiments firmware. The shell preferences start from
it, and an out of range unit received from the phone falls back to it
instead of to miles. The SDK shell, which has no stored preferences, returns
the configured units too.

## Consequences
Only watches with no stored `unitsDistance` preference change: one saved by
the user or the phone is loaded over the default at boot and kept. Health,
the Workout and Sport apps and activity insights read the preference, so they
follow it; FIT files are written in SI units whatever the preference. The
phone-driven Sports app takes its units from the phone, as before. Another
board opts in with `CONFIG_UNITS_DISTANCE_DEFAULT_KM=y` in its `.conf`.
