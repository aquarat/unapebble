# A WebUSB vendor interface for maps, after the drive, with its own switch

- Status: Accepted
- Date: 2026-11-30 14:30 UTC
- Decided by: maintainer (WebUSB beside Web Bluetooth; landing page
  `https://unapebble.aquarat.co.uk`; Windows without a driver; easy to turn off); agent (how)

## Context
The USB stack has BOS, Microsoft OS 2.0 and WebUSB support (`subsys/usb`, `tests/subsys/usb`).
The device is composite in debug builds (two serial ports, then the drive) and the drive alone in
release builds (261128-142600-01). macOS stopped configuring the debug device when the drive's
fifth interface was added, for reasons not found yet.

## Decision
- A vendor function `una_maps` (`pebble/services/maps/usb.c`): one interface, class 0xff,
  subclass 0x4d, protocol 0x01, "UNA Watch maps", a bulk OUT and a bulk IN endpoint carrying UMTX
  frames. Named to sort after the drive, so existing interface numbers stay: interface 5 (OUT
  0x04, IN 0x86) in debug builds, interface 1 (OUT 0x02, IN 0x82) in release builds.
- The device becomes USB 2.10 with a BOS: the WebUSB capability with the landing page, and a
  Microsoft OS 2.0 descriptor set whose function subset gives the interface the WinUSB GUID
  `{8b4f6c2a-1d6a-4e57-9a3c-6d6170730001}`. `bcdDevice` goes up for the new function set: 0x0107
  in debug builds, 0x0105 in release builds.
- `CONFIG_SERVICE_MAPS_USB` turns the function off; it is on for the UNA Watch.
- The debug device's IN endpoint 6 needs FIFO room: in `unawatch.dts` the receive FIFO goes from
  290 to 276 words (one 512-byte packet, not two) and IN 3, a serial port's notifications, from
  128 to 16 words.

## Consequences
Enumeration and the drive and serial ports with the smaller FIFOs are to be checked on the watch.
macOS may refuse this device too; then `CONFIG_SERVICE_MAPS_USB=n` restores the previous
descriptors. Linux needs a udev rule for Chrome to open the device; Windows binds WinUSB itself.
