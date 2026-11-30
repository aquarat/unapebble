# PebbleOS clears its software failure bit at boot

- Status: Accepted
- Date: 2026-11-29 19:17 UTC
- Decided by: agent

## Context
A fault, a panic or a failed assertion sets `BOOT_BIT_SOFTWARE_FAILURE_OCCURRED`
in the boot bits (TAMP backup register 24) before its reset, and
`pebble/system/die.c` takes a core dump at any orderly restart while the bit is
set. Pebble's bootloader cleared the bit at the next boot; the UNA Watch's
bootloader does not know PebbleOS's boot bits, and nothing else cleared it. The
watch here read 0x4200: since some failure long ago, every restart (the shell's
`reboot`, `tether.py flash`, a slot build's timed restart) had first written a
core dump of the RAM to the eMMC and then reset by the emergency path; the flash
log said "Unread coredump file is present!". The boot trace of the drive's test
runs shows the restart breadcrumb, then the emergency one 0.5 s later.

## Decision
On the STM32U5, PebbleOS clears the bit at boot, once the services are up,
where it clears the reset loop bits, and logs that it did. The core dump of the
failure itself, taken before its own reset, is unchanged.

## Consequences
An orderly restart no longer writes a core dump after an old failure, nor resets
the hard way. A failure's own core dump is still written as before. On the watch
the bit read 0x4000 after one boot of a build with the change.

Two watch hangs after a timed restart (2026-11-28 and 29) are not explained by
this: in both, the record ends with the emergency reset, so the core dump had
finished and the reset was issued; what did not come back was the bootloader or
the tether stub after it. That stays open.
