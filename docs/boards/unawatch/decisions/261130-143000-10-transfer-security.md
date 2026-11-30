# Transfers only on the watch's say-so, and over Bluetooth only from a bonded device

- Status: Accepted
- Date: 2026-11-30 14:30 UTC
- Decided by: maintainer (encrypted, bonded Bluetooth links only; USB transfers only while the
  user allows them on the watch); agent (how)

## Context
Anyone near the watch can connect to it over Bluetooth, and anyone with a cable over USB. A map
is only data, but a stranger should not be able to write to the watch's storage. The phone that
runs Gadgetbridge is bonded; Chrome on that phone shares its link.

## Decision
- Transfers are allowed only while the **Maps** app's **Load maps** screen is open; it times out
  after 10 minutes without a transfer, and leaving it cancels a transfer and disconnects the
  browser. Outside it, every link answers NotAllowed.
- Bluetooth: the characteristics need an encrypted link (the chip enforces it), and the service
  checks the peer is bonded. While the screen is open the watch advertises the service, so that a
  browser's chooser lists it even while the phone is connected, and it is pairable, so that a
  computer can bond, confirmed on the watch by numeric comparison as for a phone. A connection
  that speaks to the maps service is marked as not the phone: it never replaces the phone's link.
- USB: the vendor interface is always in the configuration and answers only while the screen is
  open; the screen brings the USB up, if plugged in, even with the USB drive turned off.

## Consequences
Chrome on Android reaches the watch over the link Gadgetbridge already holds (Android keeps one
link per device and shares its encryption between its GATT clients); a desktop must bond first.
With the phone and a chest strap connected, the chip has no room for a third connection and only
USB works; leaving the Sport app normally lets the strap go.
