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
#define MAX_SECONDS 120

typedef struct {
  uint32_t rate_mhz;
  int seconds;
  double bpm0;
  // Heart rate from step_s on (0: no step).
  double bpm1;
  int step_s;
  // Swing of the rate with breathing (0.25 Hz).
  double rsa_bpm;
  bool pulse;
  double dc;
  double perfusion;
  // Noise standard deviation, relative to the pulse amplitude (dc * perfusion).
  double noise;
  // Baseline wander amplitude, relative to dc.
  double wander;
  // Motion: frequency, artefact amplitude in the PPG relative to the pulse, accelerometer
  // amplitude in mG, and whether the accelerometer is fed.
  double motion_hz;
  double motion_ppg;
  double motion_mg;
  bool feed_accel;
  // Feed each second's accelerometer samples after its PPG samples instead of before.
  bool accel_late;
  // At discontinuity_s the DC level (and so the pulse) is multiplied by discontinuity_gain.
  int discontinuity_s;
  double discontinuity_gain;
  uint64_t seed;
} Scenario;

typedef struct {
  int n;
  int t[MAX_SECONDS];
  PPGHeartRateResult r[MAX_SECONDS];
} Run;

static PPGHeartRate s_hr;
static Run s_run;

static double prv_true_bpm(const Scenario *sc, double t) {
  return ((sc->step_s > 0) && (t >= sc->step_s)) ? sc->bpm1 : sc->bpm0;
}

static void prv_run(const Scenario *sc, Run *run) {
  const double fs = sc->rate_mhz / 1000.0;
  const int per_s = (int)lrint(fs);
  SynthRng rng = {sc->seed ? sc->seed : 1};
  double phase = 0.0;
  double gain = 1.0;
  int32_t ppg[32];
  PPGAccelSample acc[ACC_RATE_HZ];
  long k = 0;

  memset(run, 0, sizeof(*run));
  ppg_hr_init(&s_hr, sc->rate_mhz);

  for (int sec = 0; sec < sc->seconds; sec++) {
    int split = per_s;

    for (int i = 0; i < ACC_RATE_HZ; i++) {
      const double t = sec + (double)i / ACC_RATE_HZ;
      const double w = 2.0 * SYNTH_PI * sc->motion_hz * t;

      acc[i].x = (int16_t)lrint(sc->motion_mg * sin(w) + 3.0 * synth_gauss(&rng));
      acc[i].y = (int16_t)lrint(0.6 * sc->motion_mg * sin(w + 1.1) +
                                0.3 * sc->motion_mg * sin(2.0 * w) + 3.0 * synth_gauss(&rng));
      acc[i].z = (int16_t)lrint(-1000.0 + 0.4 * sc->motion_mg * cos(w) + 3.0 * synth_gauss(&rng));
    }

    for (int i = 0; i < per_s; i++, k++) {
      const double t = k / fs;
      const double amp = sc->dc * sc->perfusion;
      const double w = 2.0 * SYNTH_PI * sc->motion_hz * t;
      double dc;
      double pulse = 0.0;
      double other;

      if ((sc->discontinuity_s > 0) && (t >= sc->discontinuity_s) && (gain == 1.0)) {
        gain = sc->discontinuity_gain;
        split = i;
      }
      dc = sc->dc * gain *
           (1.0 + sc->wander * sin(2.0 * SYNTH_PI * 0.12 * t) +
            0.5 * sc->wander * sin(2.0 * SYNTH_PI * 0.04 * t + 1.0));
      // Respiratory sinus arrhythmia: the rate swings around its mean with breathing.
      phase += (prv_true_bpm(sc, t) + sc->rsa_bpm * sin(2.0 * SYNTH_PI * 0.25 * t)) / 60.0 / fs;
      if (sc->pulse) {
        pulse = synth_pulse_phase(phase - floor(phase));
      }
      // The artefact's coupling to the accelerometer drifts by 30% over 20 s.
      other = gain * amp *
              (sc->motion_ppg * (1.0 + 0.3 * sin(2.0 * SYNTH_PI * 0.05 * t)) *
                   (sin(w + 0.7) + 0.3 * sin(2.0 * w + 0.2)) +
               sc->noise * synth_gauss(&rng));
      ppg[i] = synth_counts(dc, sc->perfusion, pulse, other);
    }

    if (sc->feed_accel && !sc->accel_late) {
      ppg_hr_push_accel(&s_hr, acc, ACC_RATE_HZ, ACC_RATE_HZ * 1000);
    }
    ppg_hr_push(&s_hr, ppg, split);
    if (split < per_s) {
      ppg_hr_discontinuity(&s_hr);
      ppg_hr_push(&s_hr, &ppg[split], per_s - split);
    }
    if (sc->feed_accel && sc->accel_late) {
      ppg_hr_push_accel(&s_hr, acc, ACC_RATE_HZ, ACC_RATE_HZ * 1000);
    }

    if (ppg_hr_get(&s_hr, &run->r[run->n])) {
      run->t[run->n] = sec + 1;
      run->n++;
    }
  }
}

static Scenario prv_rest(uint32_t rate_mhz, double bpm) {
  return (Scenario){
    .rate_mhz = rate_mhz,
    .seconds = 40,
    .bpm0 = bpm,
    .pulse = true,
    .dc = 500000.0,
    .perfusion = 0.01,
    .rsa_bpm = 3.0,
    .noise = 0.3,
    .wander = 0.02,
    .feed_accel = true,
    .seed = 7,
  };
}

// Largest |bpm - truth| and lowest quality over the estimates from `from` s on.
static void prv_check(const Run *run, int from, int to, double truth, double tol, int min_quality,
                      const char *what) {
  double worst = 0.0;
  int lowest = 100;
  int counted = 0;

  for (int i = 0; i < run->n; i++) {
    if ((run->t[i] < from) || (run->t[i] > to)) {
      continue;
    }
    worst = fmax(worst, fabs(run->r[i].bpm - truth));
    lowest = (run->r[i].quality < lowest) ? run->r[i].quality : lowest;
    counted++;
  }
  printf("%s: %d estimates, worst error %.1f bpm, lowest quality %d\n", what, counted, worst,
         lowest);
  cl_assert(counted > 0);
  cl_assert(worst <= tol);
  cl_assert(lowest >= min_quality);
}

void test_ppg_hr__first_estimate_when_window_fills(void) {
  Scenario sc = prv_rest(25000, 75);

  sc.seconds = 12;
  prv_run(&sc, &s_run);
  // One estimate a second from the eighth second on.
  cl_assert_equal_i(s_run.n, 5);
  cl_assert_equal_i(s_run.t[0], 8);
}

void test_ppg_hr__steady_rates(void) {
  static const uint32_t rates[] = {20000, 25000};
  static const double bpms[] = {45, 60, 75, 120, 180};
  char what[64];

  for (size_t i = 0; i < sizeof(rates) / sizeof(rates[0]); i++) {
    for (size_t j = 0; j < sizeof(bpms) / sizeof(bpms[0]); j++) {
      Scenario sc = prv_rest(rates[i], bpms[j]);

      sc.seed = 11 + i * 10 + j;
      prv_run(&sc, &s_run);
      snprintf(what, sizeof(what), "%u mHz %.0f bpm", (unsigned)rates[i], bpms[j]);
      prv_check(&s_run, 10, MAX_SECONDS, bpms[j], 2.0, 40, what);
    }
  }
}

void test_ppg_hr__without_accelerometer(void) {
  Scenario sc = prv_rest(25000, 75);

  sc.feed_accel = false;
  prv_run(&sc, &s_run);
  prv_check(&s_run, 10, MAX_SECONDS, 75, 2.0, 60, "no accel");
  cl_assert(!s_run.r[s_run.n - 1].motion);
}

void test_ppg_hr__step_tracked(void) {
  Scenario sc = prv_rest(25000, 60);
  double worst = 0.0;

  sc.seconds = 60;
  sc.bpm1 = 90;
  sc.step_s = 25;
  prv_run(&sc, &s_run);
  prv_check(&s_run, 10, 25, 60, 2.0, 60, "before step");
  // Within 12 s of the step it follows the new rate; in between it moves from one to the other
  // without overshooting.
  for (int i = 0; i < s_run.n; i++) {
    if ((s_run.t[i] > 25) && (s_run.t[i] < 37)) {
      cl_assert(s_run.r[i].bpm >= 58);
      cl_assert(s_run.r[i].bpm <= 92);
    } else if (s_run.t[i] >= 37) {
      worst = fmax(worst, fabs(s_run.r[i].bpm - 90.0));
    }
  }
  printf("after step: worst error %.1f bpm\n", worst);
  cl_assert(worst <= 2.0);
}

// Arm swing at 2.7 Hz (a cadence of 162 per minute) in both the accelerometer and, twice as
// strong as the pulse, the PPG, while the heart beats at 150 bpm.
static void prv_motion(uint32_t rate_mhz, bool accel_late) {
  Scenario sc = prv_rest(rate_mhz, 150);
  int near_cadence = 0;
  int good = 0;
  int counted = 0;

  sc.seconds = 90;
  sc.motion_hz = 2.7;
  sc.motion_ppg = 2.0;
  sc.motion_mg = 300.0;
  sc.accel_late = accel_late;
  prv_run(&sc, &s_run);
  for (int j = 0; j < s_run.n; j++) {
    if (s_run.t[j] < 15) {
      continue;
    }
    counted++;
    cl_assert(s_run.r[j].motion);
    // Strong motion halves the confidence at most.
    cl_assert(s_run.r[j].quality <= 50);
    good += fabs(s_run.r[j].bpm - 150.0) <= 5.0;
    near_cadence += fabs(s_run.r[j].bpm - 162.0) <= 4.0;
  }
  printf("motion %u mHz%s: %d/%d within 5 bpm, %d near cadence (162 bpm)\n", (unsigned)rate_mhz,
         accel_late ? " accel late" : "", good, counted, near_cadence);
  cl_assert_equal_i(near_cadence, 0);
  cl_assert(good * 10 >= counted * 9);
}

void test_ppg_hr__motion_at_cadence(void) {
  prv_motion(20000, false);
  prv_motion(25000, false);
}

void test_ppg_hr__motion_accel_after_ppg(void) {
  // A driver feeding the accelerometer after the PPG gives the canceller samples one batch old.
  prv_motion(25000, true);
}

void test_ppg_hr__no_pulse_low_quality(void) {
  Scenario sc = prv_rest(25000, 75);
  int worst = 0;

  sc.pulse = false;
  sc.noise = 1.0;
  sc.seed = 3;
  prv_run(&sc, &s_run);
  for (int i = 0; i < s_run.n; i++) {
    worst = (s_run.r[i].quality > worst) ? s_run.r[i].quality : worst;
  }
  printf("no pulse: highest quality %d\n", worst);
  cl_assert(s_run.n > 0);
  cl_assert(worst < 25);
  cl_assert_equal_i(s_run.r[s_run.n - 1].bpm, 0);
}

void test_ppg_hr__discontinuity(void) {
  Scenario sc = prv_rest(25000, 75);

  sc.seconds = 50;
  sc.discontinuity_s = 20;
  sc.discontinuity_gain = 1.7;
  prv_run(&sc, &s_run);
  prv_check(&s_run, 10, MAX_SECONDS, 75, 2.0, 50, "discontinuity");
}
