/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "clar.h"
#include "ppg_internal.h"
#include "ppg_synth.h"

#include <math.h>
#include <stdio.h>

#define N 512

static float s_x[N];
static double s_ref[N];

// |DFT|^2 of s_ref, computed directly in double precision.
static double prv_dft_power(size_t k) {
  double re = 0.0;
  double im = 0.0;

  for (size_t n = 0; n < N; n++) {
    re += s_ref[n] * cos(2.0 * SYNTH_PI * k * n / N);
    im -= s_ref[n] * sin(2.0 * SYNTH_PI * k * n / N);
  }
  return re * re + im * im;
}

void test_ppg_common__real_power_matches_dft(void) {
  SynthRng rng = {42};
  float power[200] = {0};
  double peak = 0.0;
  double worst = 0.0;

  for (size_t n = 0; n < N; n++) {
    s_ref[n] = synth_gauss(&rng) + 3.0 * sin(2.0 * SYNTH_PI * 37.3 * n / N);
    s_x[n] = (float)s_ref[n];
  }
  ppg_real_power(s_x, N, power, 200);
  for (size_t k = 0; k < 200; k++) {
    const double want = prv_dft_power(k);

    peak = fmax(peak, want);
    worst = fmax(worst, fabs(power[k] - want));
  }
  // Single precision: errors well below a millionth of the peak.
  cl_assert(worst < 1e-5 * peak);
}

void test_ppg_common__real_power_accumulates(void) {
  float power[8] = {1, 1, 1, 1, 1, 1, 1, 1};

  for (size_t n = 0; n < N; n++) {
    s_x[n] = 1.0f;
  }
  ppg_real_power(s_x, N, power, 8);
  cl_assert(fabsf(power[0] - (1.0f + (float)N * N)) < 1.0f);
  for (size_t k = 1; k < 8; k++) {
    cl_assert(fabsf(power[k] - 1.0f) < 1e-3f);
  }
}

// Steady-state gain of a biquad at f, from the RMS of a sine run through it; the last 1000
// samples hold whole periods for the frequencies used.
static float prv_gain(const PPGBiquad *bq, float f, float fs) {
  PPGBiquadState s = {0};
  double sum = 0.0;

  for (int n = 0; n < 4000; n++) {
    const float y = ppg_biquad_run(bq, &s, sinf(2.0f * PPG_PI * f * (float)n / fs));

    if (n >= 3000) {
      sum += (double)y * y;
    }
  }
  return (float)sqrt(2.0 * sum / 1000.0);
}

void test_ppg_common__butterworth(void) {
  PPGBiquad lp;
  PPGBiquad hp;

  ppg_biquad_lowpass(&lp, 4.0f, 25.0f);
  ppg_biquad_highpass(&hp, 0.5f, 25.0f);
  cl_assert(fabsf(prv_gain(&lp, 4.0f, 25.0f) - 0.7071f) < 0.01f);
  cl_assert(fabsf(prv_gain(&lp, 0.5f, 25.0f) - 1.0f) < 0.01f);
  cl_assert(prv_gain(&lp, 10.0f, 25.0f) < 0.1f);
  cl_assert(fabsf(prv_gain(&hp, 0.5f, 25.0f) - 0.7071f) < 0.01f);
  cl_assert(fabsf(prv_gain(&hp, 5.0f, 25.0f) - 1.0f) < 0.01f);
  cl_assert(prv_gain(&hp, 0.1f, 25.0f) < 0.05f);
}

void test_ppg_common__state_sizes(void) {
  printf("state: heart rate %zu B, HRV %zu B, SpO2 %zu B\n", sizeof(PPGHeartRate), sizeof(PPGHrv),
         sizeof(PPGSpO2));
  cl_assert(sizeof(PPGHeartRate) <= 6144);
  cl_assert(sizeof(PPGHrv) <= 1024);
  cl_assert(sizeof(PPGSpO2) <= 2048);
}

void test_ppg_common__median(void) {
  const uint16_t v[] = {900, 450, 880, 2000, 860};

  cl_assert_equal_i(ppg_median_u16(v, 5), 880);
  cl_assert_equal_i(ppg_median_u16(v, 3), 880);
  cl_assert_equal_i(ppg_median_u16(v, 1), 900);
}
