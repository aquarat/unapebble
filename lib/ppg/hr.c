/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Heart rate from the spectrum of the band-passed PPG over an 8 s window.
//
// Each sample is taken relative to the level at the start (or at the last discontinuity) and
// divided by it, so a change of LED current scales nothing. It is band-passed, then an adaptive
// (NLMS) filter fed with the band-passed accelerometer axes removes what of it the motion
// explains: a linear filter of the accelerometer only has the motion's frequencies, so the pulse
// survives. Once a second the window's spectrum is searched for peaks between 30 and 220 bpm,
// scored by their power plus that of their second harmonic, lowered where the accelerometer
// spectrum (or the harmonic of its dominant frequency) has power, and weighted by closeness to
// the tracked rate.

#include "ppg_internal.h"

#include <math.h>
#include <stdlib.h>
#include <string.h>

// Pass band of the pulse.
#define HP_HZ 0.5f
#define LP_HZ 4.0f
// Output held at zero after a discontinuity while the filters settle.
#define SETTLE_S 0.5f
// Step size of the motion canceller, and its regularization (in g^2), which keeps it from
// adapting to accelerometer noise when the wearer is still.
#define NLMS_MU  0.02f
#define NLMS_EPS 0.006f
// Band-passed accelerometer RMS where motion starts to count, where it counts fully, and where
// the result reports it.
#define MOTION_MIN_MG  30.0f
#define MOTION_FULL_MG 200.0f
#define MOTION_FLAG_MG 60.0f
// Largest suppression of a peak at a motion frequency.
#define MOTION_PENALTY 0.8f
// Relative accelerometer power assumed at the harmonic of the dominant motion frequency.
#define MOTION_HARMONIC_REL 0.6f
#define MAX_CANDIDATES      6
// Tracking: closeness weight width (widening while no estimate is good), smoothing, and how long
// the tracked rate is reported, then kept, without a good estimate.
#define TRACK_SIGMA_BPM  12.0f
#define TRACK_SIGMA_LOST 3.0f
#define TRACK_FLOOR      0.25f
#define TRACK_ALPHA      0.5f
#define LOST_REPORT_S    5U
#define LOST_DROP_S      15U
// Fraction of the in-band power in the chosen peak and its harmonic mapping to no and to full
// confidence.
#define PROMINENCE_LOW  0.3f
#define PROMINENCE_HIGH 0.75f
// Lowest quality an estimate needs to update the tracked rate or be reported alone.
#define GOOD_QUALITY 25U

typedef struct {
  float bpm;
  float score;
  float peak;
  float harmonic;
} Candidate;

void ppg_hr_init(PPGHeartRate *hr, uint32_t rate_mhz) {
  memset(hr, 0, sizeof(*hr));
  hr->fs = ppg_rate_hz(rate_mhz);
  hr->rate_mhz = (uint32_t)(hr->fs * 1000.0f + 0.5f);
  hr->window_len = (uint16_t)((float)PPG_HR_WINDOW_S * hr->fs + 0.5f);
  if (hr->window_len > PPG_HR_WINDOW_MAX) {
    hr->window_len = PPG_HR_WINDOW_MAX;
  }
  ppg_biquad_highpass(&hr->hp, HP_HZ, hr->fs);
  ppg_biquad_lowpass(&hr->lp, LP_HZ, hr->fs);
  hr->settle = (uint16_t)(SETTLE_S * hr->fs);
}

static void prv_fifo_put(PPGHeartRate *hr, const int16_t a[3]) {
  uint8_t i;

  if (hr->fifo_count == PPG_HR_ACC_FIFO) {
    hr->fifo_head = (uint8_t)((hr->fifo_head + 1U) % PPG_HR_ACC_FIFO);
    hr->fifo_count--;
  }
  i = (uint8_t)((hr->fifo_head + hr->fifo_count) % PPG_HR_ACC_FIFO);
  memcpy(hr->fifo[i], a, sizeof(hr->fifo[i]));
  hr->fifo_count++;
}

void ppg_hr_push_accel(PPGHeartRate *hr, const PPGAccelSample *acc, size_t n, uint32_t rate_mhz) {
  float step;

  if (rate_mhz == 0U) {
    return;
  }
  if (rate_mhz != hr->acc_rate_mhz) {
    hr->acc_rate_mhz = rate_mhz;
    hr->acc_phase = 0.0f;
    hr->acc_sum_n = 0;
    memset(hr->acc_sum, 0, sizeof(hr->acc_sum));
  }
  // PPG samples per accelerometer sample. Each PPG sample gets the mean of the accelerometer
  // samples in its period, or the last one when there are none (upsampling).
  step = (float)hr->rate_mhz / (float)rate_mhz;

  for (size_t i = 0; i < n; i++) {
    hr->acc_sum[0] += (float)acc[i].x;
    hr->acc_sum[1] += (float)acc[i].y;
    hr->acc_sum[2] += (float)acc[i].z;
    hr->acc_sum_n++;
    hr->acc_phase += step;
    while (hr->acc_phase >= 1.0f) {
      hr->acc_phase -= 1.0f;
      if (hr->acc_sum_n > 0U) {
        for (size_t j = 0; j < 3U; j++) {
          hr->acc_hold[j] = (int16_t)lrintf(hr->acc_sum[j] / (float)hr->acc_sum_n);
          hr->acc_sum[j] = 0.0f;
        }
        hr->acc_sum_n = 0;
      }
      prv_fifo_put(hr, hr->acc_hold);
    }
  }
  hr->acc_seen = true;
}

// Band-passes the next accelerometer sample (in mG) and returns whether there is one.
static bool prv_next_accel(PPGHeartRate *hr, float u[3]) {
  int16_t a[3];

  if (!hr->acc_seen) {
    return false;
  }
  if (hr->fifo_count > 0U) {
    memcpy(a, hr->fifo[hr->fifo_head], sizeof(a));
    hr->fifo_head = (uint8_t)((hr->fifo_head + 1U) % PPG_HR_ACC_FIFO);
    hr->fifo_count--;
  } else {
    memcpy(a, hr->acc_hold, sizeof(a));
  }
  for (size_t j = 0; j < 3U; j++) {
    PPGBiquadState *s = hr->acc_bp[j];

    if (!hr->acc_primed) {
      // Start the high-pass at rest on gravity, so it does not ring.
      s[0].z1 = -hr->hp.b0 * (float)a[j];
      s[0].z2 = hr->hp.b2 * (float)a[j];
    }
    u[j] = ppg_biquad_run(&hr->lp, &s[1], ppg_biquad_run(&hr->hp, &s[0], (float)a[j]));
  }
  hr->acc_primed = true;
  return true;
}

// Removes from y what a short filter of the accelerometer axes u (mG) predicts of it.
static float prv_cancel_motion(PPGHeartRate *hr, float y, const float u[3]) {
  float yhat = 0.0f;
  float power = 0.0f;
  float e;
  float g;

  for (size_t j = 0; j < 3U; j++) {
    float *x = hr->nlms_x[j];

    memmove(&x[1], &x[0], (PPG_HR_NLMS_TAPS - 1U) * sizeof(x[0]));
    x[0] = u[j] * 0.001f;
    for (size_t t = 0; t < PPG_HR_NLMS_TAPS; t++) {
      yhat += hr->nlms_w[j][t] * x[t];
      power += x[t] * x[t];
    }
  }
  e = y - yhat;
  g = NLMS_MU * e / (NLMS_EPS + power);
  for (size_t j = 0; j < 3U; j++) {
    for (size_t t = 0; t < PPG_HR_NLMS_TAPS; t++) {
      hr->nlms_w[j][t] += g * hr->nlms_x[j][t];
    }
  }
  return e;
}

// Hann-windowed, mean-removed copy of a window channel into the FFT buffer, oldest first.
static void prv_load(PPGHeartRate *hr, int axis) {
  const size_t len = hr->window_len;
  float mean = 0.0f;

  for (size_t i = 0; i < len; i++) {
    const size_t k = (hr->pos + i) % len;

    hr->fft[i] = (axis < 0) ? hr->ppg[k] : (float)hr->acc[k][axis];
    mean += hr->fft[i];
  }
  mean /= (float)len;
  for (size_t i = 0; i < len; i++) {
    const float w = 0.5f - 0.5f * cosf(2.0f * PPG_PI * (float)i / (float)(len - 1U));

    hr->fft[i] = (hr->fft[i] - mean) * w;
  }
  memset(&hr->fft[len], 0, (PPG_HR_FFT_LEN - len) * sizeof(hr->fft[0]));
}

static float prv_sum(const float *p, int from, int to) {
  float s = 0.0f;

  if (from < 1) {
    from = 1;
  }
  if (to > (int)PPG_HR_SPEC_BINS - 1) {
    to = (int)PPG_HR_SPEC_BINS - 1;
  }
  for (int k = from; k <= to; k++) {
    s += p[k];
  }
  return s;
}

static float prv_accel_rms(const PPGHeartRate *hr) {
  float s = 0.0f;

  for (size_t i = 0; i < hr->window_len; i++) {
    for (size_t j = 0; j < 3U; j++) {
      s += (float)hr->acc[i][j] * (float)hr->acc[i][j];
    }
  }
  return sqrtf(s / (float)hr->window_len);
}

static void prv_estimate(PPGHeartRate *hr) {
  const float bin_bpm = 60.0f * hr->fs / (float)PPG_HR_FFT_LEN;
  const int kmin = (int)ceilf((float)PPG_HR_MIN_BPM / bin_bpm);
  const int hw = (int)ceilf((float)PPG_HR_FFT_LEN / (float)hr->window_len);
  int kmax = (int)floorf((float)PPG_HR_MAX_BPM / bin_bpm);
  const float *p = hr->ppg_pow;
  const float *a = hr->acc_pow;
  Candidate cand[MAX_CANDIDATES];
  size_t ncand = 0;
  const Candidate *best = NULL;
  float total;
  float amax = 0.0f;
  int kdom = -1;
  float rms = 0.0f;
  float strength = 0.0f;
  float prominence;
  float sigma;
  float quality;
  float delta = 0.0f;
  PPGHeartRateResult *r = &hr->result;

  if (kmax > (int)PPG_HR_SPEC_BINS - 2) {
    kmax = (int)PPG_HR_SPEC_BINS - 2;
  }

  memset(hr->ppg_pow, 0, sizeof(hr->ppg_pow));
  prv_load(hr, -1);
  ppg_real_power(hr->fft, PPG_HR_FFT_LEN, hr->ppg_pow, PPG_HR_SPEC_BINS);

  memset(hr->acc_pow, 0, sizeof(hr->acc_pow));
  if (hr->acc_seen) {
    for (int j = 0; j < 3; j++) {
      prv_load(hr, j);
      ppg_real_power(hr->fft, PPG_HR_FFT_LEN, hr->acc_pow, PPG_HR_SPEC_BINS);
    }
    rms = prv_accel_rms(hr);
    strength = ppg_clampf((rms - MOTION_MIN_MG) / (MOTION_FULL_MG - MOTION_MIN_MG), 0.0f, 1.0f);
    for (int k = kmin; k <= kmax; k++) {
      if (a[k] > amax) {
        amax = a[k];
        kdom = k;
      }
    }
  }

  total = prv_sum(p, kmin, (int)PPG_HR_SPEC_BINS - 1);
  sigma = TRACK_SIGMA_BPM + TRACK_SIGMA_LOST * (float)hr->lost;

  for (int k = kmin; (k <= kmax) && (total > 0.0f); k++) {
    Candidate c;
    float lm;
    float l0;
    float lp;
    float den;
    float kf;
    int k2;
    float mrel = 0.0f;
    float weight = 1.0f;
    size_t at;

    if (!((p[k] > p[k - 1]) && (p[k] >= p[k + 1]))) {
      continue;
    }
    // Parabola through the log powers: a Gaussian fits a windowed peak well.
    lm = logf(p[k - 1] + 1e-30f);
    l0 = logf(p[k] + 1e-30f);
    lp = logf(p[k + 1] + 1e-30f);
    den = lm - 2.0f * l0 + lp;
    kf = (float)k;
    if (den < 0.0f) {
      kf += ppg_clampf(0.5f * (lm - lp) / den, -0.5f, 0.5f);
    }
    c.bpm = kf * bin_bpm;
    c.peak = prv_sum(p, k - hw, k + hw);
    k2 = (int)lrintf(2.0f * kf);
    c.harmonic = (k2 + hw < (int)PPG_HR_SPEC_BINS) ? prv_sum(p, k2 - hw, k2 + hw) : 0.0f;
    // A pulse's fundamental is at least as strong as its harmonic; without this cap, half of a
    // strong peak would score on that peak's power.
    c.harmonic = fminf(c.harmonic, c.peak);

    if (amax > 0.0f) {
      for (int j = k - 1; j <= k + 1; j++) {
        mrel = fmaxf(mrel, a[j] / amax);
      }
      if ((kdom > 0) && (abs(k - 2 * kdom) <= hw)) {
        mrel = fmaxf(mrel, MOTION_HARMONIC_REL);
      }
    }
    if (hr->tracked_bpm > 0.0f) {
      const float d = (c.bpm - hr->tracked_bpm) / sigma;

      weight = TRACK_FLOOR + (1.0f - TRACK_FLOOR) * expf(-0.5f * d * d);
    }
    c.score = (c.peak + 0.5f * c.harmonic) * (1.0f - MOTION_PENALTY * strength * mrel) * weight;

    // Keep the strongest few, by score.
    at = ncand;
    while ((at > 0U) && (cand[at - 1].score < c.score)) {
      if (at < MAX_CANDIDATES) {
        cand[at] = cand[at - 1];
      }
      at--;
    }
    if (at < MAX_CANDIDATES) {
      cand[at] = c;
      if (ncand < MAX_CANDIDATES) {
        ncand++;
      }
    }
  }

  r->motion = rms >= MOTION_FLAG_MG;
  if (ncand == 0U) {
    quality = 0.0f;
  } else {
    best = &cand[0];
    prominence = fminf(1.0f, (best->peak + best->harmonic) / total);
    quality =
        ppg_clampf((prominence - PROMINENCE_LOW) / (PROMINENCE_HIGH - PROMINENCE_LOW), 0.0f, 1.0f);
    quality *= 1.0f - 0.5f * strength;
    if (hr->tracked_bpm > 0.0f) {
      delta = (best->bpm - hr->tracked_bpm) / 15.0f;
      quality *= 0.5f + 0.5f * expf(-0.5f * delta * delta);
    } else {
      quality *= 0.8f;
    }
    quality *= 100.0f;
  }

  if ((best != NULL) && (quality >= (float)GOOD_QUALITY)) {
    if (hr->tracked_bpm > 0.0f) {
      hr->tracked_bpm += TRACK_ALPHA * (best->bpm - hr->tracked_bpm);
    } else {
      hr->tracked_bpm = best->bpm;
    }
    hr->lost = 0;
  } else if (hr->lost < UINT8_MAX) {
    hr->lost++;
    if (hr->lost > LOST_DROP_S) {
      hr->tracked_bpm = 0.0f;
    }
  }

  r->quality = (uint8_t)lrintf(quality);
  if ((hr->tracked_bpm > 0.0f) && (hr->lost <= LOST_REPORT_S)) {
    r->bpm = (uint16_t)lrintf(hr->tracked_bpm);
  } else {
    r->bpm = 0;
  }
  hr->result_new = true;
}

void ppg_hr_push(PPGHeartRate *hr, const int32_t *samples, size_t n) {
  const uint16_t period = (uint16_t)lrintf(hr->fs);

  for (size_t i = 0; i < n; i++) {
    float u[3] = {0.0f, 0.0f, 0.0f};
    float y;
    bool have_acc;

    if (!hr->ref_valid) {
      hr->ref = samples[i];
      hr->ref_scale = 1.0f / fmaxf(fabsf((float)samples[i]), 1.0f);
      hr->ref_valid = true;
    }
    y = (float)((int64_t)samples[i] - hr->ref) * hr->ref_scale;
    y = ppg_bandpass_run(&hr->hp, &hr->lp, hr->ppg_bp, y);

    have_acc = prv_next_accel(hr, u);
    if (have_acc) {
      y = prv_cancel_motion(hr, y, u);
    }
    if (hr->settle > 0U) {
      hr->settle--;
      y = 0.0f;
    }

    hr->ppg[hr->pos] = y;
    for (size_t j = 0; j < 3U; j++) {
      hr->acc[hr->pos][j] = (int16_t)lrintf(ppg_clampf(u[j], -32767.0f, 32767.0f));
    }
    hr->pos = (uint16_t)((hr->pos + 1U) % hr->window_len);
    if (hr->count < hr->window_len) {
      hr->count++;
    }
    if (hr->since_estimate < UINT16_MAX) {
      hr->since_estimate++;
    }
    if ((hr->count == hr->window_len) && (hr->since_estimate >= period)) {
      prv_estimate(hr);
      hr->since_estimate = 0;
    }
  }
}

void ppg_hr_discontinuity(PPGHeartRate *hr) {
  // The next sample becomes the new reference level; the filters restart from rest on it.
  hr->ref_valid = false;
  memset(hr->ppg_bp, 0, sizeof(hr->ppg_bp));
  hr->settle = (uint16_t)(SETTLE_S * hr->fs);
}

bool ppg_hr_get(PPGHeartRate *hr, PPGHeartRateResult *result) {
  const bool fresh = hr->result_new;

  *result = hr->result;
  hr->result_new = false;
  return fresh;
}
