# A sport's settings in a small file of its own, checked, the defaults otherwise

- Status: Accepted
- Date: 2026-11-30 17:29 UTC
- Decided by: agent

## Context
The configurable screens (261130-172939-01) and the menu's settings have to survive restarts and
firmware updates, per sport, and a damaged or foreign file must not stop a sport from opening.

## Decision
- One file per sport on the filesystem, `/sportcfg.<sport>` (the `SportType`: 1 Run, 2 Bike,
  3 Walk), of a fixed 70 bytes: magic `SPC1`, version 1, the sport, the number of screens,
  flags (auto-pause, route hidden), the auto-lap distance in tenths of the unit, the map scale,
  then 8 screens of 7 bytes (kind, flags, number of fields, 4 metrics) and a CRC-16 (the
  journal's).
- Written whole with `PBL_FS_O_REPLACE`, as the strap list is, each time a setting changes.
- Read back only if it is exactly that size, the CRC, magic, version and sport match, no unknown
  flag is set, and the settings are valid: 1 to 4 fields of known metrics on each data screen, at
  least one data screen, one map, an offered auto-lap distance and a known scale. Anything else
  is ignored as a whole, with a warning in the log, and the sport's defaults are used.
- Pure code (`sport/config.c`, host tests) apart from the file access (`sport/config_store.c`).

## Consequences
A file from a later firmware with new metrics reads as invalid and the defaults return; a later
format bumps the version and may read version 1. Only the screens are reset by "Reset to
defaults"; deleting the file resets everything.
