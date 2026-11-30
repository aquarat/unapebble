# A PAH8316 driver written from the sensor's bus

- Status: Accepted
- Date: 2026-11-30 10:48 UTC
- Decided by: agent

## Context
Decision 261130-104810-01 rules out PixArt's driver. To learn the chip, that
driver was linked into a private tether experiment (outside the repository)
whose `pah_plat` hooks recorded each register access, the batches it
delivered and its log, then run on the watch on the desk: each of its three
PPG profiles in its always-run mode, the heart rate one for 60 s, and its
auto and touch-only modes. Each start sequence came out the same in two runs.
What was seen is in hardware.md, section 2.7.2.

## Decision
`drivers/hrm/pah8316.c` is an HRM driver of PebbleOS's existing interface
(`pbl/drivers/hrm.h`), defined in the board file as the GH3X2X is:

- The reset, stop and three start sequences are tables of the observed
  writes and delays (`pah8316_profiles.c`). The fourteen bank 4 registers the
  starts read and rewrite are read and rewritten the same way, keeping the
  bits the writes left alone.
- PF13 and PG10 are `regulator-fixed` supplies in the devicetree, driven off as
  the devices come up at boot. The driver turns them on only from
  `hrm_enable()` to `hrm_disable()` (and for the shell's SpO2), keeping them
  off at least 20 ms between, and checks the product ID at init with them on
  for about 50 ms.
- The data-ready interrupt queues work on the system work queue, which reads
  the FIFO in one transfer and normalises each sample to `count * 256 / DAC`,
  as PixArt's driver does: the chip sets the LED current itself and reports
  it with each sample, so the host writes nothing while it runs.
- Heart rate runs on the heart rate profile (20 Hz, the two photodiodes
  summed); when HRV is wanted, on the HRV profile (25 Hz, one channel), which
  feeds both the heart rate and the interval estimators.
- The PPG runs whenever the manager has the sensor on, not in PixArt's
  touch-gated auto mode, whose transition to the PPG was not observed.

## Consequences
The driver reports no off-wrist state: the touch value's threshold for skin
is unknown until the watch is worn. Off the wrist the heart rate estimator
finds no pulse and reports no reading, and the HRM manager's unserved
timeout turns the sensor off as it does for a reading that never becomes
confident. `ppg status` shows the touch value, for the maintainer to measure.
Whether PixArt's driver adjusts anything on a wrist (gain, exposure limits)
that the desk did not show is open.
