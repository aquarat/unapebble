# The reset handler takes the main stack: the boot loop after an install

- Status: Accepted
- Date: 2026-12-11 20:11 UTC
- Decided by: agent (cause and fix); maintainer (tested on the watch)

## Context
A user reported a boot loop after installing `v4.47.0-una.1` through the
bootloader (261210-134541-01). The maintainer's watch, which had run every
build from the tether slot since image B looped in November
(261126-232719-01), looped the same way once the `traced` and `firstboot`
images of `test-first-boot-1` were installed through the bootloader menu.

The tether stub, installed next, read the boot trace the looping image had
left in RAM: boot 117, `kernel start` and nothing after, then a precise bus
fault at address 0 (CFSR `0x8200`, BFAR 0) in `memset()` called from
`pbl_heap_init()`, in thread mode on the process stack (EXC_RETURN
`0xffffffac`), SP `0x200643a0`; then a panic in `pbl_clk_enable()` on the
way to the reboot, and the emergency reset.

UNA's bootloader jumps to the image from one of its threads, on its process
stack. `Reset_Handler` assumed the state of a reset (privileged, on the main
stack loaded from the vector table) and set neither, so the kernel ran up to
its first thread on the bootloader's stack, around `0x20064400`: inside the
kernel heap, which `pbl_heap_init()` zeroes. The zeroing reached the saved
registers of `memset()` itself, which returned a zero for the heap's pointer,
and zeroing the heap's structure through it faulted. The stub sets the main
stack and clears CONTROL before it jumps to the slot, which is why the same
images ran from there. Where the bootloader's stack lands depends on its path
and on the image's layout; one in `.bss` is mostly harmless, which may be why
the Lab and image A booted.

## Decision
`Reset_Handler` clears the stack limits, loads MSP from `_estack`, clears
CONTROL (privileged, main stack, no floating-point context) with an ISB, then
sets MSPLIM as before, on every Cortex-M port: after a real reset it changes
nothing.

## Consequences
The traced image with the fix, installed through the bootloader menu, booted
to the watchface on the maintainer's watch and again after restarts without
an install. Every image installed through the bootloader needs the fix, so
`v4.47.0-una.1` needs a release after it. Supersedes
261126-232719-15-b-loop-hypotheses; B's loop had this cause besides the eMMC
write timeout (261127-123202-01), which was found and fixed through the slot.
