/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "clar.h"
#include "ppg_synth.h"

#include <math.h>
#include <stdio.h>
#include <string.h>

#include <pbl/ppg/ppg.h>

#define MAX_BEATS   200
#define ACC_RATE_HZ 25

typedef struct {
  uint32_t rate_mhz;
  int beats;
  double mean_ms;
  // Respiratory sinus arrhythmia amplitude (at 0.25 Hz) and random beat-to-beat variation.
  double rsa_ms;
  double jitter_ms;
  double dc;
  double perfusion;
  // Noise standard deviation relative to the pulse amplitude, wander relative to dc.
  double noise;
  double wander;
  // Beat left out (0: none); beat after which a sharp artefact comes (0: none).
  int missed_beat;
  int artefact_beat;
  // Shaking from motion_from_s to motion_to_s.
  int motion_from_s;
  int motion_to_s;
  // At discontinuity_s the DC level is multiplied by discontinuity_gain.
  int discontinuity_s;
  double discontinuity_gain;
  uint64_t seed;
} Scenario;

typedef struct {
  double rr[MAX_BEATS];
  double t[MAX_BEATS + 1];
  int n_rr;
  uint16_t taken[512];
  double taken_t[512];
  int n_taken;
  PPGHrvStats stats;
  bool stats_ok;
} Run;

static PPGHrv s_hrv;
static Run s_run;

static Scenario prv_rest(uint32_t rate_mhz) {
  return (Scenario){
    .rate_mhz = rate_mhz,
    .beats = 150,
    .mean_ms = 857.0,
    .rsa_ms = 25.0,
    .jitter_ms = 27.0,
    .dc = 600000.0,
    .perfusion = 0.01,
    .noise = 0.02,
    .wander = 0.01,
    .seed = 5,
  };
}

static void prv_run(const Scenario *sc, Run *run) {
  const double fs = sc->rate_mhz / 1000.0;
  const int per_s = (int)lrint(fs);
  SynthRng rng = {sc->seed};
  int32_t ppg[32];
  PPGAccelSample acc[ACC_RATE_HZ];
  double end;
  double gain = 1.0;
  long k = 0;

  memset(run, 0, sizeof(*run));
  run->t[0] = 1.0;
  for (int i = 0; i < sc->beats; i++) {
    run->rr[i] = sc->mean_ms + sc->rsa_ms * sin(2.0 * SYNTH_PI * 0.25 * run->t[i]) +
                 sc->jitter_ms * synth_gauss(&rng);
    run->t[i + 1] = run->t[i] + run->rr[i] / 1000.0;
  }
  run->n_rr = sc->beats;
  end = run->t[sc->beats] + 1.0;

  ppg_hrv_init(&s_hrv, sc->rate_mhz);
  for (int sec = 0; sec < end; sec++) {
    const bool moving = (sec >= sc->motion_from_s) && (sec < sc->motion_to_s);
    int split = per_s;

    for (int i = 0; i < ACC_RATE_HZ; i++) {
      const double w = 2.0 * SYNTH_PI * 3.0 * (sec + (double)i / ACC_RATE_HZ);
      const double a = moving ? 400.0 : 0.0;

      acc[i].x = (int16_t)lrint(a * sin(w) + 3.0 * synth_gauss(&rng));
      acc[i].y = (int16_t)lrint(0.5 * a * cos(w) + 3.0 * synth_gauss(&rng));
      acc[i].z = (int16_t)lrint(-1000.0 + 3.0 * synth_gauss(&rng));
    }

    for (int i = 0; i < per_s; i++, k++) {
      const double t = k / fs;
      double pulse = 0.0;
      double dc;

      if ((sc->discontinuity_s > 0) && (t >= sc->discontinuity_s) && (gain == 1.0)) {
        gain = sc->discontinuity_gain;
        split = i;
      }
      for (int b = 0; b <= sc->beats; b++) {
        if ((b != sc->missed_beat || b == 0) && (t > run->t[b] - 0.3) && (t < run->t[b] + 0.9)) {
          pulse += synth_pulse_time(t - run->t[b]);
        }
      }
      if (sc->artefact_beat > 0) {
        // A sharp dip in the counts halfway to the next beat, like a knock on the sensor.
        pulse += 1.5 * synth_bump(t, run->t[sc->artefact_beat] + 0.45, 0.04);
      }
      dc = sc->dc * gain * (1.0 + sc->wander * sin(2.0 * SYNTH_PI * 0.1 * t));
      ppg[i] = synth_counts(dc, sc->perfusion, pulse,
                            gain * sc->dc * sc->perfusion * sc->noise * synth_gauss(&rng));
      if (moving) {
        ppg[i] += (int32_t)lrint(gain * sc->dc * sc->perfusion * sin(2.0 * SYNTH_PI * 3.0 * t));
      }
    }

    ppg_hrv_push_accel(&s_hrv, acc, ACC_RATE_HZ);
    ppg_hrv_push(&s_hrv, ppg, split);
    if (split < per_s) {
      ppg_hrv_discontinuity(&s_hrv);
      ppg_hrv_push(&s_hrv, &ppg[split], per_s - split);
    }

    while (run->n_taken < 512) {
      uint16_t ibi[4];
      const size_t got = ppg_hrv_take_intervals(&s_hrv, ibi, 4);

      if (got == 0) {
        break;
      }
      for (size_t j = 0; (j < got) && (run->n_taken < 512); j++) {
        run->taken_t[run->n_taken] = sec + 1;
        run->taken[run->n_taken++] = ibi[j];
      }
    }
  }
  run->stats_ok = ppg_hrv_stats(&s_hrv, &run->stats);
}

typedef struct {
  double mean;
  double sdnn;
  double rmssd;
} Truth;

// Statistics of the true intervals over the last `last` beats.
static Truth prv_truth(const Run *run, int last) {
  const int from = run->n_rr - last;
  Truth tr = {0};
  int pairs = 0;

  for (int i = from; i < run->n_rr; i++) {
    tr.mean += run->rr[i];
  }
  tr.mean /= last;
  for (int i = from; i < run->n_rr; i++) {
    tr.sdnn += (run->rr[i] - tr.mean) * (run->rr[i] - tr.mean);
    if (i > from) {
      tr.rmssd += (run->rr[i] - run->rr[i - 1]) * (run->rr[i] - run->rr[i - 1]);
      pairs++;
    }
  }
  tr.sdnn = sqrt(tr.sdnn / (last - 1));
  tr.rmssd = sqrt(tr.rmssd / pairs);
  return tr;
}

// Tolerances. At 25 Hz a beat placed to the nearest sample is off by up to 20 ms (12 ms RMS),
// which adds about 17 ms RMS to each interval and, in quadrature, takes a true RMSSD of 40 ms to
// about 50 (49 measured with interpolation turned off, 58 at 20 Hz). Sub-sample timing leaves
// about 5 ms RMS per interval, i.e. a few ms on RMSSD; 5 ms (12%) is well under what sampling
// alone would cost and well under the variation between people.
#define TOL_MEAN_MS  2.0
#define TOL_SDNN_MS  3.0
#define TOL_RMSSD_MS 5.0

static void prv_check_stats(const Run *run, const char *what) {
  const double tol_mean = TOL_MEAN_MS;
  const double tol_sd = TOL_SDNN_MS;
  const double tol_rmssd = TOL_RMSSD_MS;
  const Truth tr = prv_truth(run, run->stats.intervals);

  printf(
      "%s: %u intervals, %u%% rejected, quality %u; mean %u (%.1f) sdnn %u (%.1f) "
      "rmssd %u (%.1f)\n",
      what, run->stats.intervals, run->stats.rejected_pct, run->stats.quality, run->stats.mean_ms,
      tr.mean, run->stats.sdnn_ms, tr.sdnn, run->stats.rmssd_ms, tr.rmssd);
  cl_assert(run->stats_ok);
  cl_assert(fabs(run->stats.mean_ms - tr.mean) <= tol_mean);
  cl_assert(fabs(run->stats.sdnn_ms - tr.sdnn) <= tol_sd);
  cl_assert(fabs(run->stats.rmssd_ms - tr.rmssd) <= tol_rmssd);
}

// With every beat found, the intervals taken are the true ones from some beat on: the largest
// and RMS error of each interval at the best alignment.
static void prv_interval_errors(const Run *run, double *worst, double *rms) {
  *worst = 1e9;
  for (int off = 0; off < 6; off++) {
    double w = 0.0;
    double s = 0.0;
    int n = 0;

    for (int i = 0; (i < run->n_taken) && (i + off < run->n_rr); i++, n++) {
      const double e = run->taken[i] - run->rr[i + off];

      w = fmax(w, fabs(e));
      s += e * e;
    }
    if (w < *worst) {
      *worst = w;
      *rms = sqrt(s / n);
    }
  }
}

void test_ppg_hrv__known_series_25hz(void) {
  Scenario sc = prv_rest(25000);
  double worst;
  double rms;

  prv_run(&sc, &s_run);
  prv_check_stats(&s_run, "25 Hz");
  prv_interval_errors(&s_run, &worst, &rms);
  printf("25 Hz: interval error %.1f ms RMS, %.1f ms worst\n", rms, worst);
  // Without sub-sample timing the error would be about 40 / sqrt(6) = 16 ms RMS.
  cl_assert(rms <= 8.0);
  cl_assert(worst <= 25.0);
  cl_assert_equal_i(s_run.stats.intervals, PPG_HRV_MAX_INTERVALS);
  cl_assert(s_run.stats.rejected_pct <= 2);
  cl_assert(s_run.stats.quality >= 80);
  cl_assert(s_run.n_taken >= sc.beats - 6);
}

void test_ppg_hrv__known_series_20hz(void) {
  Scenario sc = prv_rest(20000);

  prv_run(&sc, &s_run);
  prv_check_stats(&s_run, "20 Hz");
  cl_assert(s_run.stats.rejected_pct <= 2);
}

void test_ppg_hrv__too_few_intervals(void) {
  Scenario sc = prv_rest(25000);

  sc.beats = 25;
  prv_run(&sc, &s_run);
  cl_assert(!s_run.stats_ok);
  cl_assert(s_run.stats.intervals < 30);
}

void test_ppg_hrv__artefacts_rejected(void) {
  Scenario sc = prv_rest(25000);
  double mean = 0.0;

  sc.missed_beat = 60;
  sc.artefact_beat = 100;
  prv_run(&sc, &s_run);
  prv_check_stats(&s_run, "artefacts");
  cl_assert(s_run.stats.rejected_pct >= 1);
  for (int i = 0; i < s_run.n_taken; i++) {
    mean += s_run.taken[i];
  }
  mean /= s_run.n_taken;
  for (int i = 0; i < s_run.n_taken; i++) {
    cl_assert(fabs(s_run.taken[i] - mean) < 0.2 * mean);
  }
}

void test_ppg_hrv__motion_rejected(void) {
  Scenario sc = prv_rest(25000);
  int during = 0;

  sc.motion_from_s = 40;
  sc.motion_to_s = 60;
  prv_run(&sc, &s_run);
  for (int i = 0; i < s_run.n_taken; i++) {
    during += (s_run.taken_t[i] > 41) && (s_run.taken_t[i] <= 60);
  }
  printf("motion: %d intervals kept while moving, %u%% rejected\n", during,
         s_run.stats.rejected_pct);
  cl_assert_equal_i(during, 0);
  cl_assert(s_run.stats.rejected_pct >= 10);
}

void test_ppg_hrv__discontinuity(void) {
  Scenario sc = prv_rest(25000);

  sc.discontinuity_s = 60;
  sc.discontinuity_gain = 0.6;
  prv_run(&sc, &s_run);
  prv_check_stats(&s_run, "discontinuity");
  for (int i = 0; i < s_run.n_taken; i++) {
    cl_assert(s_run.taken[i] > 700);
    cl_assert(s_run.taken[i] < 1020);
  }
}
