# A screen for the first boot's format, a fed watchdog, and test builds

- Status: Accepted
- Date: 2026-12-10 13:45 UTC
- Decided by: maintainer (installing should be easy for the public; a long
  format must show that it is in progress and ask the user to wait; test
  images as prereleases on Forgejo and GitHub); agent (how)

## Context
A user reported a boot loop after installing `v4.47.0-una.1` through the
bootloader, a path the maintainer's watch had not taken: it boots the
firmware from the tether slot, and its file system was formatted long ago.
The cause is not known (hypotheses in 261126-232719-15).

At a watch's first boot the firmware formats its 16 MiB file system on the
eMMC, about 30 s (261127-123202-01). Meanwhile:

- the screen stayed black: the boot splash was drawn only with pblboot and on
  QEMU, and UNA's bootloader does not draw it. A user can take that for a
  hang and hold a button or retry.
- the format ran as one call holding the PFS lock. The task watchdog is
  suspended for the boot's first 30 s only; a thread waiting for the lock
  after that goes unfed and the watchdog resets the watch.
- an interrupted format starts again from the beginning at the next boot, so
  any of these repeated looks like a boot loop.

Testing a fix or a report on a watch needed images built by hand.

## Decision
- The format erases a sector at a time and writes its page headers 64 pages
  at a time, feeding every task watchdog channel after each step. This is
  better than suspending the watchdog: a format that stops making progress
  still trips it. After each step it calls `pbl_fs_pfs_format_progress()`, a
  weak hook.
- `CONFIG_SERVICE_BOOT_SPLASH_DRAW` says whether the firmware draws the
  splash; the UNA Watch turns it on. The splash implements the hook: during a
  format it shows "Setting up storage", the bar filled with the format's
  steps, and "This can take a minute. Please don't press buttons." The text
  is a bitmap from `tools/una/splash_text.py`, since the fonts load after the
  format.
- `CONFIG_FS_PFS_FORMAT_AT_BOOT` formats at every boot, for test builds
  only, to recreate a first boot.
- A lightweight `test-*` tag makes both CIs publish a prerelease, never
  latest, with the release's files and `tools/una/test_images.sh`'s traced,
  first-boot and Lab images. Lightweight, because `tools/gitinfo.py` accepts
  annotated tags in the `v` form only.

## Consequences
The first boot shows what it is doing and how far it is; the install guide
says to wait. Whether the splash draws well beside the format on a watch
(it and the display thread run only when the format waits for the card), and
how long the format takes there, need the first-boot test image on a watch.
The boot loop's cause is still to be found with the traced and Lab images.
Test tags are deleted once done with, with their prereleases.
