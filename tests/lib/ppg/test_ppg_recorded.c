/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The PPG algorithms on traces recorded on a UNA Watch's PAH8316

#include "desk_trace.h"
#include "ppg_synth.h"

#include <stdio.h>

#include <pbl/ppg/ppg.h>

#include <clar.h>

#define BATCH 20U

void test_ppg_recorded__initialize(void) {
}

// With nothing on the sensor each second varies by the noise alone, well below the 300 ppm the
// PAH8316 driver takes for a pulse (CONFIG_HRM_PAH8316_MIN_PULSE_PPM)
void test_ppg_recorded__desk_has_no_pulse(void) {
  const size_t n = sizeof(s_desk_trace) / sizeof(s_desk_trace[0]);
  uint32_t worst = 0;

  for (size_t i = 0; i + BATCH <= n; i += BATCH) {
    const uint32_t ppm = ppg_variation_ppm(&s_desk_trace[i], BATCH);
    cl_assert(ppm > 0);
    worst = (ppm > worst) ? ppm : worst;
  }
  printf("desk: worst variation %u ppm\n", (unsigned int)worst);
  cl_assert(worst < 150);
}

// A weak pulse at the wrist, 0.3% of the light, on the desk's noise: well above the threshold
void test_ppg_recorded__weak_pulse_on_desk_noise(void) {
  const size_t n = sizeof(s_desk_trace) / sizeof(s_desk_trace[0]);
  uint32_t least = UINT32_MAX;

  for (size_t i = 0; i + BATCH <= n; i += BATCH) {
    int32_t s[BATCH];
    for (size_t k = 0; k < BATCH; k++) {
      const double t = (double)(i + k) / 20.0;
      const double pulse = synth_pulse_phase(fmod(t * 70.0 / 60.0, 1.0));
      s[k] = synth_counts((double)s_desk_trace[i + k], 0.003, pulse, 0.0);
    }
    const uint32_t ppm = ppg_variation_ppm(s, BATCH);
    least = (ppm < least) ? ppm : least;
  }
  printf("weak pulse: least variation %u ppm\n", (unsigned int)least);
  cl_assert(least > 600);
}

// The variation of a known signal: a sine of amplitude A on level L, over whole periods, has an
// RMS of A / sqrt(2); a straight ramp has none
void test_ppg_recorded__variation_of_known_signals(void) {
  int32_t s[100];

  for (size_t i = 0; i < 100; i++) {
    s[i] = (int32_t)lrint(1000000.0 + 1000.0 * sin(2.0 * SYNTH_PI * (double)i / 20.0));
  }
  const uint32_t ppm = ppg_variation_ppm(s, 100);
  cl_assert(ppm > 690 && ppm < 725);

  for (size_t i = 0; i < 100; i++) {
    s[i] = 2000000 + 1000 * (int32_t)i;
  }
  cl_assert(ppg_variation_ppm(s, 100) < 2);
  cl_assert_equal_i(ppg_variation_ppm(s, 2), 0);
}

// What the heart rate estimator makes of the desk trace on its own, printed for the record. The
// sensor's noise is not white: a peak of the spectrum stands out, and the estimator's quality can
// reach 100. Its quality measures how clear the peak is, not whether there is a pulse; the
// driver's variation gate (above) is what rejects a sensor with nothing on it.
void test_ppg_recorded__desk_estimates(void) {
  static PPGHeartRate hr;
  const size_t n = sizeof(s_desk_trace) / sizeof(s_desk_trace[0]);
  unsigned int best = 0, count = 0;

  ppg_hr_init(&hr, DESK_TRACE_RATE_MHZ);
  for (size_t i = 0; i + BATCH <= n; i += BATCH) {
    PPGHeartRateResult r;
    ppg_hr_push(&hr, &s_desk_trace[i], BATCH);
    if (ppg_hr_get(&hr, &r)) {
      count++;
      best = (r.quality > best) ? r.quality : best;
    }
  }
  printf("desk: %u estimates, best quality %u\n", count, best);
  cl_assert(count > 20);
}
