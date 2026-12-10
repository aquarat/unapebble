# Installing PebbleOS on a UNA Watch

This guide puts PebbleOS on your UNA Watch, and UNA's own firmware back if you
want it. You need no programming and no special tools: you copy one file to
the watch over USB. It takes about ten minutes.

## Before you start

**This is experimental, unofficial firmware.** It is not made or supported by
UNA Watch Ltd or Core Devices. Please know this first:

- **It was written by AI.** The part that makes PebbleOS run on the UNA Watch,
  and this documentation, were written almost entirely by AI coding agents,
  directed by the maintainer. Expect mistakes.
- **There is no warranty.** The firmware is provided "as is". Nobody promises
  that it works, or that it won't damage your watch, its battery or your data,
  and you install it at your own risk. The
  [licence](https://github.com/aquarat/unapebble/blob/main/LICENSE) has the
  full terms (sections 7 and 8).
- **Not a medical or safety device.** Don't rely on its heart rate, location,
  alarms or notifications for anything important.
- **What replaces what.** PebbleOS replaces UNA's firmware, so UNA's apps and
  the UNA phone app don't work with the watch until you put UNA's firmware
  back.
- **Phones.** Android works, with the free app Gadgetbridge
  ([what works](phone.md)). iPhones have not been tried.
- **Not everything is tested.** Heart rate, GPS and step counting have been
  tried on a desk, not outdoors. The firmware also controls how the battery
  charges. The [status table](https://github.com/aquarat/unapebble/blob/main/docs/boards/unawatch/index.md#status) has the details.
- **How far this install has been tested.** An early version was installed on
  a watch this way. The current firmware has run on a watch too, but started
  with a developer tool; installing it as described here has not been
  confirmed yet.
- **The way back.** The install does not touch the watch's bootloader, the
  small program that starts first and installs firmware. If PebbleOS does not
  start, you can still open the bootloader's menu and put UNA's firmware back.

You need:

- a UNA Watch, **charged to at least half**: the bootloader installs nothing
  when the battery is nearly empty
- its USB cable (some other cables only charge and carry no data)
- a computer with Windows, macOS or Linux

## 1. Download two files

1. **PebbleOS.** Open the
   [releases page](https://github.com/aquarat/unapebble/releases) and pick the
   newest version. If there is no numbered version yet, take
   [UNA Watch firmware (latest main)](https://github.com/aquarat/unapebble/releases/tag/unawatch-latest),
   the newest development build. Under **Assets**, download the file whose
   name starts with **`unapebble_unawatch_`** and ends with **`.ota`**.

   You don't need the other files. In particular, `unapebble_tether_….ota` is
   a tool for developers, not PebbleOS.

2. **UNA's own firmware, for the way back.** Open
   [UNA's latest release](https://github.com/UNAWatch/una-kernel-public/releases/latest)
   and download `UnaWatch-Kernel_<version>.ota`. Keep it on your computer;
   don't copy it to the watch now.

## 2. Open the bootloader menu

1. Turn the watch off.
2. Press and hold the **power button (top right)**. Keep holding it, and no
   other button, while the watch turns on, for **at least 4 seconds**, until a
   menu appears.

If the watch starts normally instead, the button was released too early: turn
it off and try again.

## 3. Copy the file to the watch

1. With the menu on the screen, connect the watch to your computer. The watch
   says "USB connected", and a drive appears on the computer, like a USB
   stick.
2. If the drive already has a file ending in `.ota`, delete that file: the
   bootloader installs the first one it finds. **Leave everything else**,
   above all the file ending in `.gld`, which is UNA's firmware for the
   bootloader's factory reset.
3. Copy the `unapebble_unawatch_….ota` file to the drive. Put it directly on
   the drive, not in a folder.
4. Wait until the copy has finished, then **eject the drive**:
   - Windows: right-click the drive in File Explorer, then **Eject**
   - macOS: the eject symbol next to the drive in Finder
   - Linux: the eject symbol next to the drive in the file manager
5. Unplug the cable. The menu appears again.

## 4. Install

Choose **Continue** in the menu. The watch installs the file, showing its
progress, deletes it from the drive and starts PebbleOS. Don't press anything
while it installs.

The first start prepares the watch's storage and can take a minute: the
screen shows **Setting up storage** with a bar that fills up. Leave the watch
alone meanwhile, and don't press any buttons. Then a watchface appears.

## 5. First steps

The buttons work as on a Pebble:

| Button | Does |
| --- | --- |
| Top right (also power) | **Select**: opens the menu from the watchface, and picks an item |
| Bottom right | **Back** |
| Top left, bottom left | **Up** and **Down** |

- **Connect your phone**, which also sets the time:
  [Connecting the watch to an Android phone](phone.md).
- **Record a run, walk or ride:** [GPS workouts](workouts.md).
- **Turn the watch off:** **Settings > System > Shut Down**.

## Updating

Download the new `.ota` and repeat steps 2 to 4. Your settings, apps and
workouts are kept.

When PebbleOS is running and you plug the watch into a computer, it can show a
drive named **UNA WATCH**. That one holds your recorded workouts and is
read-only. Updates go on the drive that appears from the bootloader menu.

## Going back to UNA's firmware

Repeat steps 2 to 4 with UNA's file, `UnaWatch-Kernel_<version>.ota`. The
bootloader accepts any version, older ones included.

## If something goes wrong

**The bootloader menu does not appear.** Start from a watch that is off, hold
only the power button, and don't let go before the menu is there.

**No drive appears on the computer.** The bootloader menu must be on the
watch's screen. Try the cable that came with the watch, then another USB port.

**The watch starts without installing anything.** Check that:

- the battery is charged
- the file is directly on the drive, not in a folder or still in a `.zip`
- its name ends in `.ota`, in lowercase letters
- it is the only `.ota` file on the drive. A Mac can add a hidden file
  whose name starts with `._` and also ends in `.ota`. To remove such
  files, open Terminal, type `dot_clean -m ` with a space at the end, drag the
  drive into the window and press Return. Then eject the drive.
- the download is complete: see "Checking the download" below

**The watch shows "Setting up storage".** It is preparing its storage, at
the first start only: wait until the watchface appears, without pressing
anything. Stopping it, by holding a button or letting the battery run out,
starts it again from the beginning at the next start.

**PebbleOS does not start, or keeps restarting.** Hold the power button as the
watch restarts, until the bootloader menu appears, and put UNA's firmware back
as above.

**The watch is frozen.** Hold **Back** (bottom right) and **Select** (top
right) together for 5 seconds: it restarts.

**The screen stays blank.** Plug the watch into a charger for a few minutes,
then hold the power button.

**Still stuck, or found a bug?**
[Open an issue](https://github.com/aquarat/unapebble/issues). Say which file
you installed, what you did and what the watch shows; a photo helps. Issues
are public, so leave out your email address and other personal details.

## Checking the download

This is optional. It shows that the file arrived complete. Each release has a
file `SHA256SUMS`, which opens in any text editor and lists a long code for
each file. Run the command for your computer in the folder with the download,
with your file's name, and compare the result with the code in the list:

| | |
| --- | --- |
| Windows (Command Prompt) | `certutil -hashfile unapebble_unawatch_….ota SHA256` |
| macOS (Terminal) | `shasum -a 256 unapebble_unawatch_….ota` |
| Linux | `sha256sum unapebble_unawatch_….ota` |
