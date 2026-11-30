# The workouts' USB drive: a virtual FAT of FIT files, on whenever plugged in

- Status: Accepted
- Date: 2026-11-28 14:26 UTC (accepted 2026-11-30, with macOS open)
- Decided by: agent; maintainer (accepted with Linux verified, macOS deferred)

## Context
261128-095312-01 chose a read-only USB drive of FIT files served by
PebbleOS as the normal user's way to get workouts off the watch. What there
is: the USB stack (`subsys/usb`) with functions fixed at build time, CDC ACM
and the DWC2 driver on the U5's HS PHY (261127-134824-04), USB only in debug
and slot builds, powered while connected and keeping the CPU out of Stop 2
(261127-153346-01); the FIT encoder, which encodes from the start; PFS on
the eMMC. The core's FIFO is 952 words (GHWCFG3 read on the watch), not the
1024 of the reference manual.

## Decision
- **Medium**: a FAT16 volume of 128 MiB in 4 KiB clusters, no partition
  table, computed as it is read (`lib/vfat`): boot sector, two FATs and the
  root directory from the list of files, each file's clusters contiguous,
  long names with 8.3 aliases. Nothing is stored.
- **Files**: one per finished workout this firmware reads, oldest first,
  named `YYYY-MM-DD-HHMM-sport.fit` in the watch's local time of the start
  (the GNSS's UTC when it gave one), `-2` and on for a second one in the same
  minute; dated likewise. Unfinished workouts, the one recording among them,
  are left out. The bytes are those of `sport_store_export_fit()`, what
  `workouts.py` downloads.
- **Encoding as read**: `sport/fit_stream.c` sizes each file once (one pass,
  marks every 32 KiB: the encoder's state and the journal's position), then
  reads carry on from where the last ended or from the nearest mark, the
  trailing CRC from a pass from the start, kept. A cache of 16 blocks of
  4 KiB serves re-reads. Sizes and marks are kept across plug-ins while a
  workout's summary is unchanged. While sizing, the drive says it is
  becoming ready.
- **When**: whenever the watch is plugged in and **Settings > System > USB
  Drive** is on (the default; release builds included). No host configuring
  the device within 10 s (a charger), or the host ejecting the drive, and the
  drive gives the USB up until the next plug-in, so the CPU returns to
  Stop 2. A workout saved or deleted meanwhile takes the medium away for 5 s
  once the host has not read for 3 s, then brings it back changed.
- **Composite**: the drive is a function of the same device as the developer
  access (`1209:0002`), after its two serial ports (interface 4, endpoints
  0x85 and 0x03), or alone in builds without it. `services/usb_power` keeps
  the USB up while either wants it. FIFOs: 128 words on IN endpoints 1 to 5.
- **Bulk-only**: no endpoint is ever halted; missing data is sent as zeros,
  unwanted data taken, the residue tells.

## Consequences
Release builds carry USB, the drive alone (code 1672 KiB of 2176, RAM +106 KiB
of static buffers: the drive's two 16 KiB transfer buffers, a 64 KiB block
cache, the marks being sized). Whoever plugs the watch in can copy its tracks,
as with any watch that shows a drive; the setting turns it off. With the USB
up the watch draws 19.0 mA, the CPU kept out of Stop 2 (0.78 mA with it off),
from the computer's supply while plugged in; a charger or an eject gives it up.

Verified on Linux (2026-11-29, the watch on the build host, a slot debug
build): the device enumerates with the drive as interface 4, the kernel's
usb-storage takes it, `sda` is 128 MiB, write-protected, labelled UNA WATCH;
`fsck.fat` finds the volume clean; the files decode with fitdecode and fitparse
and are the bytes `workouts.py get` downloads (SHA-256 equal). A walk recorded
and saved while the drive was attached and read: the drive listed the finished
workouts only meanwhile, went away for 6 s and came back with the new file;
deleting a workout took it away likewise. An eject (`eject /dev/sda`) leaves no
medium until `usbdrive insert` or the next plug-in. A full read of the volume
takes 42 s (3 MB/s).

Windows, not tried, by reading the descriptors against what it expects: a
device of class EF/02/01 gets the composite driver (usbccgp), which makes each
interface association a function and each interface outside one a function of
its own, so the drive's interface 4 (08/06/50) gets usbstor, the ports usbser.
usbstor takes bulk-only with LUN 0 (GET MAX LUN answers 0), a serial number
of 12 hexadecimal digits, READ FORMAT CAPACITIES, MODE SENSE with the write
protection (it mounts read-only), a removable medium polled with TEST UNIT
READY, and FAT16 without a partition table on a removable medium. Its string
0xEE request (Microsoft OS descriptors) is stalled, which it accepts. `lsusb -v`
parses the configuration without a warning. Android and ChromeOS run Linux's
usb-storage.

**Known issue: macOS does not show the drive.** On the Mac (2026-11-28 and
29, an Apple silicon Mac through a Studio Display's hub), the device with the
drive is never configured: the device appears by name in `ioreg`
(IOUSBHostDevice !registered, !matched) and neither the serial ports nor a disk
come up. Traced on the watch (each setup request as a boot trace breadcrumb):
macOS resets the bus, sets the address, reads the device descriptor, the three
strings and the configuration descriptor twice (9 bytes, then all 164; both
data stages and their status stages completed), then sends nothing more: no
SET_CONFIGURATION, no stall seen, for minutes. The same with the drive's
interface of vendor class, and with it reduced to a bare interface without
endpoints (150 bytes); with the drive's function left out of the configuration,
everything else of it built in, macOS configures the device. Linux configures
the same descriptors. Not tried yet: the device's release number of the build
(`CONFIG_USB_DEVICE_BCD`, now 1.03 with both functions and 1.02 with the drive
alone, in case macOS keeps what it learnt of 1209:0002 at 1.00), a release
build with the drive alone on a Mac, the drive as interface 0, a device of
class 0, and a trace of what macOS sends after the configuration when it works.
Until then, on a Mac the workouts come off with `workouts.py get` over the
developer access (debug builds, which have it), or later over Bluetooth.
