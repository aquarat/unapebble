/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "ppg_internal.h"

#include <math.h>

// Time constant of the accelerometer's tracked mean, in samples.
#define ACC_MEAN_SAMPLES 32.0f

float ppg_rate_hz(uint32_t rate_mhz) {
  if (rate_mhz < 1000U) {
    rate_mhz = 1000U;
  } else if (rate_mhz > PPG_MAX_RATE_MHZ) {
    rate_mhz = PPG_MAX_RATE_MHZ;
  }
  return (float)rate_mhz / 1000.0f;
}

static void prv_biquad(PPGBiquad *bq, float fc, float fs, bool high) {
  const float w0 = 2.0f * PPG_PI * fc / fs;
  const float c = cosf(w0);
  // Q = 1/sqrt(2): alpha = sin(w0) / (2 Q).
  const float alpha = sinf(w0) * 0.70710678f;
  const float a0 = 1.0f + alpha;
  const float b1 = high ? -(1.0f + c) : (1.0f - c);

  bq->b0 = fabsf(b1) * 0.5f / a0;
  bq->b1 = b1 / a0;
  bq->b2 = bq->b0;
  bq->a1 = -2.0f * c / a0;
  bq->a2 = (1.0f - alpha) / a0;
}

void ppg_biquad_lowpass(PPGBiquad *bq, float fc, float fs) {
  prv_biquad(bq, fc, fs, false);
}

void ppg_biquad_highpass(PPGBiquad *bq, float fc, float fs) {
  prv_biquad(bq, fc, fs, true);
}

void ppg_fft(float *z, size_t n) {
  // Bit-reversed reordering.
  for (size_t i = 1, j = 0; i < n; i++) {
    size_t bit = n >> 1;

    for (; (j & bit) != 0U; bit >>= 1) {
      j ^= bit;
    }
    j ^= bit;
    if (i < j) {
      float t = z[2 * i];
      z[2 * i] = z[2 * j];
      z[2 * j] = t;
      t = z[2 * i + 1];
      z[2 * i + 1] = z[2 * j + 1];
      z[2 * j + 1] = t;
    }
  }

  for (size_t len = 2; len <= n; len <<= 1) {
    const size_t half = len / 2;
    const float step = -2.0f * PPG_PI / (float)len;

    for (size_t k = 0; k < half; k++) {
      const float wr = cosf(step * (float)k);
      const float wi = sinf(step * (float)k);

      for (size_t a = k; a < n; a += len) {
        const size_t b = a + half;
        const float tr = wr * z[2 * b] - wi * z[2 * b + 1];
        const float ti = wr * z[2 * b + 1] + wi * z[2 * b];

        z[2 * b] = z[2 * a] - tr;
        z[2 * b + 1] = z[2 * a + 1] - ti;
        z[2 * a] += tr;
        z[2 * a + 1] += ti;
      }
    }
  }
}

void ppg_real_power(float *x, size_t n, float *power, size_t bins) {
  const size_t m = n / 2;

  // The even samples are the real parts and the odd ones the imaginary parts of m points; their
  // spectra are separated again below.
  ppg_fft(x, m);

  for (size_t k = 0; (k < bins) && (k < m); k++) {
    const size_t j = (k == 0U) ? 0U : (m - k);
    const float zr = x[2 * k];
    const float zi = x[2 * k + 1];
    const float cr = x[2 * j];
    const float ci = -x[2 * j + 1];
    // Spectra of the even samples (e) and of the odd ones (o).
    const float er = 0.5f * (zr + cr);
    const float ei = 0.5f * (zi + ci);
    const float or_ = 0.5f * (zi - ci);
    const float oi = -0.5f * (zr - cr);
    const float ang = -2.0f * PPG_PI * (float)k / (float)n;
    const float wr = cosf(ang);
    const float wi = sinf(ang);
    const float xr = er + wr * or_ - wi * oi;
    const float xi = ei + wr * oi + wi * or_;

    power[k] += xr * xr + xi * xi;
  }
}

uint16_t ppg_median_u16(const uint16_t *v, size_t n) {
  uint16_t s[16];

  if (n == 0U) {
    return 0;
  }
  if (n > 16U) {
    n = 16U;
  }
  for (size_t i = 0; i < n; i++) {
    uint16_t x = v[i];
    size_t j = i;

    for (; (j > 0U) && (s[j - 1] > x); j--) {
      s[j] = s[j - 1];
    }
    s[j] = x;
  }
  return s[n / 2];
}

float ppg_accel_deviation(float mean[3], bool *valid, const PPGAccelSample *s) {
  const float a[3] = {(float)s->x, (float)s->y, (float)s->z};
  float dev = 0.0f;

  if (!*valid) {
    for (size_t i = 0; i < 3U; i++) {
      mean[i] = a[i];
    }
    *valid = true;
  }
  for (size_t i = 0; i < 3U; i++) {
    dev += fabsf(a[i] - mean[i]);
    mean[i] += (a[i] - mean[i]) / ACC_MEAN_SAMPLES;
  }
  return dev;
}

uint32_t ppg_variation_ppm(const int32_t *samples, size_t n) {
  if (n < 3U) {
    return 0U;
  }

  int64_t sum = 0;
  for (size_t i = 0; i < n; i++) {
    sum += samples[i];
  }
  const float mean = (float)sum / (float)n;
  if (mean <= 0.0f) {
    return 0U;
  }

  // Least squares on the samples less their mean, against x centred on the middle, so that the
  // sums stay small enough for floats
  const float xc = (float)(n - 1U) / 2.0f;
  float sxx = 0.0f, sxy = 0.0f;
  for (size_t i = 0; i < n; i++) {
    const float x = (float)i - xc;
    const float y = (float)((int64_t)samples[i] * (int64_t)n - sum) / (float)n;
    sxx += x * x;
    sxy += x * y;
  }
  const float slope = sxy / sxx;
  float ss = 0.0f;
  for (size_t i = 0; i < n; i++) {
    const float x = (float)i - xc;
    const float y = (float)((int64_t)samples[i] * (int64_t)n - sum) / (float)n;
    const float d = y - slope * x;
    ss += d * d;
  }

  return (uint32_t)(1e6f * sqrtf(ss / (float)n) / mean);
}
