# The receiver kept in its backup mode for 6 hours after use, woken by RTC_EINT

- Status: Proposed
- Date: 2026-11-30 17:36 UTC
- Decided by: agent

## Context
A receiver whose power is cut forgets its time, orbits and position: the next
start is cold. UNA's kernel cuts GNSS_EN after each use and sends a hot start
(PAIR004) that has nothing to work with. The AG3335 has a backup (RTC) mode:
`PAIR650,0` turns off all but its clock and the RAM that keeps "all the
necessary GNSS data", and it answers nothing more until RTC_EINT rises for a
millisecond or more (Quectel LC26G/LC76G/LC86G protocol specification 2.4.51;
an AG3335MV module datasheet, pin 18; Seeed's T1000-E and Meshtastic's drivers
wake it so, with a 3 ms pulse). The modules draw 13 to 35 uA in it, against
0.8 to 1.0 mA for the whole watch idle and about 10 mA for the receiver
searching. The hot start the specifications describe needs the clock alive and
an ephemeris under 2 to 4 hours old.

On the link2 board, PC3 goes to a net called RTC_EINT, pulled down there, which
UNA's firmware never drives. Whether GNSS_EN switches the receiver's backup
supply with its main one is not known: keeping GNSS_EN high keeps both.

## Decision
- With a wake line in the device tree (`wake-gpios`, PC3 on the UNA Watch), a
  stop unlocks the receiver's sleep (`PAIR382,0`, as Seeed's driver does) and
  sends `PAIR650,0`, again up to four times while its line is not quiet for
  1.5 s; GNSS_EN stays high and the UART's pins sleep. A refusal, or the
  receiver still talking, cuts its power as before.
- A start from there drives RTC_EINT high for 3 ms; any good sentence within
  3 s means it is awake, and the usual set-up follows (sleep locked, L1, the
  GNSS subsystem on, a hot start). No answer cuts its power, then powers it up
  as usual.
- `CONFIG_GNSS_AG3335_BACKUP_HOURS` (6) after the stop, its power is cut: by
  then the orbits it kept are stale, and the uploaded predictions, the time and
  the last position do the work. 0 restores the old behaviour.

## Consequences
Proposed until measured on the watch: the current drawn in the backup mode
(`pbl power measure`, against the 0.8 to 1.0 mA with the receiver off); that
the pulse on PC3 wakes it (PC3 is a 1.8 V output; the receiver's threshold is
not known); and the time to first fix after 10 minutes, 1 hour and 5 hours in
it, against a start from power-up. If it draws too much, the hours go down; if
it never wakes, a firmware with the hours at 0 behaves as before. A watch
restart drives GNSS_EN low at boot and loses the kept state.
