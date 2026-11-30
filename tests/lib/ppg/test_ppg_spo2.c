/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "clar.h"
#include "ppg_synth.h"

#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pbl/ppg/ppg.h>

#define ACC_RATE_HZ 25

typedef struct {
  uint32_t rate_mhz;
  int seconds;
  bool pulse;
  double red_dc;
  double ir_dc;
  // AC/DC of the pulse in each channel: R is their ratio.
  double red_perfusion;
  double ir_perfusion;
  // Noise standard deviation relative to each channel's pulse amplitude; wander relative to dc.
  double noise;
  double wander;
  double motion_mg;
  int discontinuity_s;
  double discontinuity_gain;
  uint64_t seed;
} Scenario;

static PPGSpO2 s_spo2;

// Runs a scenario and returns its last estimate.
static PPGSpO2Result prv_run(const Scenario *sc, int *estimates) {
  const double fs = sc->rate_mhz / 1000.0;
  const int per_s = (int)lrint(fs);
  SynthRng rng = {sc->seed ? sc->seed : 1};
  int32_t red[32];
  int32_t ir[32];
  PPGAccelSample acc[ACC_RATE_HZ];
  PPGSpO2Result last = {0};
  double phase = 0.0;
  double gain = 1.0;
  long k = 0;

  *estimates = 0;
  ppg_spo2_init(&s_spo2, sc->rate_mhz);
  for (int sec = 0; sec < sc->seconds; sec++) {
    PPGSpO2Result r;
    int split = per_s;

    for (int i = 0; i < ACC_RATE_HZ; i++) {
      const double w = 2.0 * SYNTH_PI * 1.5 * (sec + (double)i / ACC_RATE_HZ);

      acc[i].x = (int16_t)lrint(sc->motion_mg * sin(w) + 3.0 * synth_gauss(&rng));
      acc[i].y = (int16_t)lrint(3.0 * synth_gauss(&rng));
      acc[i].z = (int16_t)lrint(-1000.0 + 3.0 * synth_gauss(&rng));
    }
    for (int i = 0; i < per_s; i++, k++) {
      const double t = k / fs;
      const double wander = 1.0 + sc->wander * sin(2.0 * SYNTH_PI * 0.1 * t);
      double pulse = 0.0;

      if ((sc->discontinuity_s > 0) && (t >= sc->discontinuity_s) && (gain == 1.0)) {
        gain = sc->discontinuity_gain;
        split = i;
      }
      phase += 70.0 / 60.0 / fs;
      if (sc->pulse) {
        pulse = synth_pulse_phase(phase - floor(phase));
      }
      red[i] = synth_counts(sc->red_dc * gain * wander, sc->red_perfusion, pulse,
                            gain * sc->red_dc * sc->red_perfusion * sc->noise * synth_gauss(&rng));
      ir[i] = synth_counts(sc->ir_dc * wander, sc->ir_perfusion, pulse,
                           sc->ir_dc * sc->ir_perfusion * sc->noise * synth_gauss(&rng));
    }

    ppg_spo2_push_accel(&s_spo2, acc, ACC_RATE_HZ);
    ppg_spo2_push(&s_spo2, red, ir, split);
    if (split < per_s) {
      ppg_spo2_discontinuity(&s_spo2);
      ppg_spo2_push(&s_spo2, &red[split], &ir[split], per_s - split);
    }
    if (ppg_spo2_get(&s_spo2, &r)) {
      last = r;
      (*estimates)++;
    }
  }
  return last;
}

static Scenario prv_rest(double r) {
  return (Scenario){
    .rate_mhz = 25000,
    .seconds = 20,
    .pulse = true,
    .red_dc = 300000.0,
    .ir_dc = 900000.0,
    .red_perfusion = 0.004 * r,
    .ir_perfusion = 0.004,
    .noise = 0.05,
    .wander = 0.01,
    .seed = 9,
  };
}

static void prv_expect(const Scenario *sc, double r, int percent, int min_quality) {
  int n;
  const PPGSpO2Result res = prv_run(sc, &n);

  printf("R %.2f: r_milli %u, %u%%, quality %u\n", r, res.r_milli, res.percent_uncalibrated,
         res.quality);
  cl_assert(n > 0);
  cl_assert(fabs(res.r_milli - 1000.0 * r) <= 20.0 * r);
  // R within 2% moves the percentage by at most 25 * 0.02 * R, under 1 for R <= 2.
  cl_assert(abs(res.percent_uncalibrated - percent) <= 1);
  cl_assert(res.quality >= min_quality);
}

void test_ppg_spo2__ratio_of_ratios(void) {
  Scenario sc = prv_rest(0.5);

  // 110 - 25 * 0.5 = 97.5
  prv_expect(&sc, 0.5, 98, 80);
  sc = prv_rest(1.0);
  prv_expect(&sc, 1.0, 85, 80);
  sc = prv_rest(1.4);
  prv_expect(&sc, 1.4, 75, 80);
  // 110 - 25 * 2 = 60: clamped.
  sc = prv_rest(2.0);
  prv_expect(&sc, 2.0, 70, 80);
  sc = prv_rest(0.3);
  prv_expect(&sc, 0.3, 100, 80);
}

void test_ppg_spo2__20hz(void) {
  Scenario sc = prv_rest(0.8);

  sc.rate_mhz = 20000;
  prv_expect(&sc, 0.8, 90, 80);
}

void test_ppg_spo2__first_estimate_when_window_fills(void) {
  Scenario sc = prv_rest(0.5);
  int n;

  sc.seconds = 10;
  prv_run(&sc, &n);
  cl_assert_equal_i(n, 3);
}

void test_ppg_spo2__no_pulse_low_quality(void) {
  Scenario sc = prv_rest(0.5);
  int n;
  PPGSpO2Result res;

  sc.pulse = false;
  sc.noise = 1.0;
  res = prv_run(&sc, &n);
  printf("no pulse: quality %u\n", res.quality);
  cl_assert(res.quality < 20);
}

void test_ppg_spo2__motion_lowers_quality(void) {
  Scenario sc = prv_rest(0.5);
  int n;
  PPGSpO2Result res;

  sc.motion_mg = 300.0;
  res = prv_run(&sc, &n);
  printf("motion: quality %u\n", res.quality);
  cl_assert(res.quality < 20);
}

void test_ppg_spo2__discontinuity(void) {
  Scenario sc = prv_rest(0.5);

  // The red LED current goes up 1.8 times: AC/DC, and so R, are unchanged.
  sc.discontinuity_s = 15;
  sc.discontinuity_gain = 1.8;
  prv_expect(&sc, 0.5, 98, 50);
}
