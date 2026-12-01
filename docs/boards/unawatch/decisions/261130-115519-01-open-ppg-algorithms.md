# Open heart rate, HRV and SpO2 algorithms in lib/ppg

- Status: Accepted
- Date: 2026-11-30 11:55 UTC
- Decided by: agent

## Context
Decision 261130-104810-01 rules out PixArt's algorithms. The driver needs a
heart rate with a quality for the HRM manager (which calls 80 of 100
accurate), beat-to-beat intervals, and an SpO2 estimate it can keep off the
UI. The watch's Cortex-M33 has a single-precision FPU; the samples come in
one-second batches at 20 or 25 Hz, the accelerometer at 25 Hz through the
HRM manager.

## Decision
`lib/ppg` (Apache-2.0, `pbl/ppg/ppg.h`), sensor independent, all state in
caller-provided structures (about 6 KiB for heart rate, 0.6 KiB HRV,
1.8 KiB SpO2), single-precision floats:

- **Heart rate**: each sample divided by the level at the start, a 0.5 to
  4 Hz band-pass; the accelerometer's band-passed axes, resampled to the PPG
  rate, feed an adaptive filter (4 taps an axis) that subtracts what motion
  explains. Once a second, over 8 s: Hann window, 512-point spectrum, peaks
  in 30 to 220 bpm scored by power and second harmonic, less where the
  accelerometer has power or at twice the motion's frequency, weighted by
  closeness to the tracked rate. Quality from the chosen peak's share of the
  band, motion and agreement with tracking.
- **HRV**: beats at the steepest point of the pulse's upslope, timed between
  samples by a parabola, a 300 ms refractory period; intervals outside 300
  to 2000 ms, during motion, or more than 20% from the median of the last 5
  rejected. Mean, SDNN and RMSSD (from adjacent accepted intervals only),
  given from 30 intervals.
- **SpO2**: per channel AC over DC; R the least-squares slope of red's
  against infrared's over 8 s; 110 - 25 R, clamped to 70 to 100, named
  uncalibrated everywhere.

Tests run on synthetic traces (pulse shapes with a dicrotic notch, baseline
wander, noise, steps, arm swing at a cadence) and on a recorded one.

## Consequences
Synthetic heart rates come within 1 bpm, and within 5 bpm at 150 bpm with an
arm swing at 2.7 Hz of twice the pulse; RMSSD within 5 ms at 25 Hz. None of
this says how they do on a wrist, which needs recordings against a chest
strap. The quality measures how clear the spectrum's peak is, not whether
there is a pulse: on the recorded trace of a sensor with nothing on it, it
reaches 100 (decision 261130-115519-02).
