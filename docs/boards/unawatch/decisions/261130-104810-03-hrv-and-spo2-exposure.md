# HRV through the HRM manager, SpO2 only in the shell

- Status: Accepted
- Date: 2026-11-30 10:48 UTC
- Decided by: agent

## Context
PebbleOS's HRM manager has features for heart rate, HRV (beat-to-beat
intervals, `HRMFeature_HRV` with `CONFIG_HRM_HRV`, also broadcast as health
service events) and SpO2 (`HRMFeature_SpO2`, with background measurements,
Settings entries and readings in Health). The port's SpO2 is a ratio of
ratios through a textbook line, not calibrated against a reference oximeter
on this sensor, and which LED slots are red is not confirmed. Its HRV is
computed from 25 Hz samples, and is only meaningful at rest with a good
signal.

## Decision
- HRV: the driver serves `HRMFeature_HRV`, reporting each accepted interval
  with the heart rate's quality as its confidence. `CONFIG_HRM_HRV` is on for
  the watch. RMSSD and SDNN, which PebbleOS has no API for, are in the shell:
  `ppg run hrv [min]` samples, `ppg hrv` prints them with their quality.
- SpO2: a new hidden `CONFIG_HRM_SPO2` says the driver measures SpO2 for the
  manager. The GH3X2X selects it; the PAH8316 does not. Without it the
  manager never asks for SpO2 (for apps either) and Settings does not offer
  it. The PAH8316's SpO2 runs only from `ppg spo2 [s]`, while the sensor is
  otherwise idle, and prints itself as experimental and uncalibrated, with
  the ratio and each channel's level; below a quality of 50 it gives no
  percentage.

## Consequences
Nothing on the watch's screen shows an SpO2 value. A calibration (against a
fingertip oximeter, at rest, over a range of saturations) and confirmation of
the red slots would be needed before `CONFIG_HRM_SPO2` could be selected.
