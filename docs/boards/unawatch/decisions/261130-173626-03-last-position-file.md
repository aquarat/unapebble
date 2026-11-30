# The last position in a file, given with an uncertainty that grows with its age

- Status: Accepted
- Date: 2026-11-30 17:36 UTC
- Decided by: agent

## Context
The receiver asks for a reference position at each start (261130-173626-01).
UNA's kernel keeps the last fix in RTC backup registers, written at every fix,
and gives it at any age with 50 m of uncertainty. PebbleOS's backup registers
are spoken for; the filesystem is there. Airoha's application notes ask for a
position within 30 km.

## Decision
- `/gnss/position`, 28 bytes with a CRC: the UTC, latitude, longitude, height
  and quality of the last 2D or 3D fix with a time. Written at the first fix 15
  minutes after the last one kept, every 15 minutes, and when the receiver
  stops, from the system work queue; never from the simulator's replayed route.
- Given with 50 m of uncertainty, 2 km more for each hour of age, at most 30 km,
  for up to 30 days; the height only from a 3D fix.

## Consequences
At most four small writes an hour while the receiver runs. A watch carried far
while its receiver was off (a flight) gives a wrong position for its first
start, with 30 km of uncertainty; the receiver then takes longer, as without
one.
