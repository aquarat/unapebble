# A slot image's forced developer access may still follow VBUS

- Status: Accepted
- Date: 2026-11-30 13:44 UTC
- Decided by: agent

## Context
Slot images force the USB developer access on (`CONFIG_DEV_USB_FORCE`), so that the host that
flashed one keeps its console whatever the toggle says, and `CONFIG_DEV_USB_FOLLOW_VBUS` depended
on it being off: on battery such an image kept the USB powered, about 18 mA and out of Stop 2
(the board page's power table). The field test's image (decision 261130-134442-01) is a slot image
meant to be worn unplugged, with power among its tests. The toggle could not be relied on either:
its settings file was named without the leading `/` the filesystem requires, so it was never kept
(nor the USB drive's).

## Decision
`CONFIG_DEV_USB_FOLLOW_VBUS` no longer depends on `!CONFIG_DEV_USB_FORCE`, and stays on by default
only without it. With both, the access ignores the toggle and is powered while plugged in. The
field test's image is built with both. The settings files are `/devusb` and `/usbdrive`.

## Consequences
- Other slot images keep the USB on unplugged, as before.
- On the desk, the field-test image's USB held off for 60 s by `power measure` came back, and the
  watch drew about 1 mA, 98% in Stop 2. An unplug and a plug-in with it have not been watched yet.
- The toggle is kept from now on: a toggle turned off earlier was never stored, so nothing
  changes for watches out there.
