/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/ppg/ppg.h>

#define PPG_PI 3.14159265f

static inline float ppg_clampf(float x, float lo, float hi) {
  return (x < lo) ? lo : ((x > hi) ? hi : x);
}

// Sample rate in Hz, with out-of-range rates clamped to 1 Hz..PPG_MAX_RATE_MHZ.
float ppg_rate_hz(uint32_t rate_mhz);

// Second order Butterworth sections (bilinear transform).
void ppg_biquad_lowpass(PPGBiquad *bq, float fc, float fs);
void ppg_biquad_highpass(PPGBiquad *bq, float fc, float fs);

// Transposed direct form II.
static inline float ppg_biquad_run(const PPGBiquad *bq, PPGBiquadState *s, float x) {
  const float y = bq->b0 * x + s->z1;

  s->z1 = bq->b1 * x - bq->a1 * y + s->z2;
  s->z2 = bq->b2 * x - bq->a2 * y;
  return y;
}

// The band-pass of the pulse: two high-pass sections at hp_hz, then a low-pass one at lp_hz.
// Coefficients come from ppg_biquad_highpass() and ppg_biquad_lowpass(); s holds three states.
static inline float ppg_bandpass_run(const PPGBiquad *hp, const PPGBiquad *lp, PPGBiquadState *s,
                                     float x) {
  x = ppg_biquad_run(hp, &s[0], x);
  x = ppg_biquad_run(hp, &s[1], x);
  return ppg_biquad_run(lp, &s[2], x);
}

// In-place radix-2 complex FFT of n points, interleaved real and imaginary parts.
void ppg_fft(float *z, size_t n);

// Power spectrum of n real samples (n a power of two) through an n/2 point complex FFT.
// x is overwritten; |X[k]|^2 is added to power[k] for k < bins, bins < n/2.
void ppg_real_power(float *x, size_t n, float *power, size_t bins);

// Median of n <= 16 values.
uint16_t ppg_median_u16(const uint16_t *v, size_t n);

// Accelerometer deviation from its slowly tracked mean (gravity and posture), in mG summed over
// the axes. mean and valid are the caller's state.
float ppg_accel_deviation(float mean[3], bool *valid, const PPGAccelSample *s);
