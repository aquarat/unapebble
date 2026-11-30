/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Synthetic PPG and accelerometer traces for the PPG algorithm tests.

#pragma once

#include <math.h>
#include <stdint.h>

#define SYNTH_PI 3.14159265358979323846

typedef struct {
  uint64_t s;
} SynthRng;

static inline double synth_uniform(SynthRng *r) {
  // xorshift64*
  r->s ^= r->s >> 12;
  r->s ^= r->s << 25;
  r->s ^= r->s >> 27;
  return (double)((r->s * 2685821657736338717ULL) >> 11) / 9007199254740992.0;
}

static inline double synth_gauss(SynthRng *r) {
  const double u1 = synth_uniform(r) + 1e-12;
  const double u2 = synth_uniform(r);

  return sqrt(-2.0 * log(u1)) * cos(2.0 * SYNTH_PI * u2);
}

static inline double synth_bump(double x, double mu, double sigma) {
  const double d = (x - mu) / sigma;

  return exp(-0.5 * d * d);
}

// Blood volume pulse over one beat, phase u in [0, 1): a systolic wave and a smaller reflected
// wave after the dicrotic notch, wrapped so that consecutive beats join. Peak about 1.
static inline double synth_pulse_phase(double u) {
  double v = 0.0;

  for (int m = -1; m <= 1; m++) {
    v += synth_bump(u + m, 0.20, 0.10) + 0.45 * synth_bump(u + m, 0.50, 0.10);
  }
  return v;
}

// A pulse of fixed duration, t seconds after the beat: a systolic wave rising in about 120 ms
// and falling more slowly, a dicrotic notch at about 60% of the peak, and the reflected wave.
// The steepest upslope is 90 ms after the beat whatever the interval, so beat-to-beat intervals
// are exact.
static inline double synth_pulse_time(double t) {
  return synth_bump(t, 0.15, (t < 0.15) ? 0.06 : 0.12) + 0.35 * synth_bump(t, 0.40, 0.08);
}

// Raw counts of a reflective sensor: more blood absorbs more light, so the pulse lowers them.
static inline int32_t synth_counts(double dc, double perfusion, double pulse, double other) {
  return (int32_t)lrint(dc * (1.0 - perfusion * pulse) + other);
}
