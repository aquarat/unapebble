/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Beat-to-beat intervals from the band-passed PPG.
//
// The signal is inverted (more blood, less reflected light) and band-passed; a beat is the
// steepest upslope of the pulse: the largest local maximum of the (central) difference over an
// upslope, above a fraction of the envelope of past beats and at least a refractory period after
// the previous beat, taken once the difference turns negative. The envelope is raised by beats
// but never lowered by them, so the smaller upslope of the reflected wave after the dicrotic
// notch stays under the threshold. A parabola through the three differences around the maximum
// places the beat between samples: at 25 Hz whole samples alone would add about 12 ms RMS of
// error to each beat. Intervals out of 300..2000 ms, during motion, or more than 20% from the
// median of the recent ones are rejected; the statistics only take successive differences of
// intervals with no rejection or discontinuity between them.

#include "ppg_internal.h"

#include <math.h>
#include <string.h>

#define HP_HZ 0.5f
#define LP_HZ 5.0f
// Filter settling after the start and after a discontinuity.
#define SETTLE_START_S 2.0f
#define SETTLE_STEP_S  1.0f
#define REFRACTORY_S   0.3f
// Detection threshold, as a fraction of the envelope of the upslope maxima; time constant of the
// envelope's decay, and how far a beat pulls it.
#define THRESHOLD  0.6f
#define ENV_TAU_S  5.0f
#define ENV_GAIN   0.5f
#define MIN_IBI_MS 300.0f
#define MAX_IBI_MS 2000.0f
#define MEDIAN_TOL 0.2f
#define MEDIAN_MIN 3U
// Accelerometer deviation (mG over the axes) that makes intervals unusable, and for how long.
#define MOTION_MG      80.0f
#define MOTION_GUARD_S 1.0f
#define STATS_MIN      30U
// Interval metadata: rejected intervals before this one, and a discontinuity before it.
#define META_REJECTS 0x7FU
#define META_BREAK   0x80U

void ppg_hrv_init(PPGHrv *hrv, uint32_t rate_mhz) {
  memset(hrv, 0, sizeof(*hrv));
  hrv->fs = ppg_rate_hz(rate_mhz);
  hrv->rate_mhz = (uint32_t)(hrv->fs * 1000.0f + 0.5f);
  ppg_biquad_highpass(&hrv->hp, HP_HZ, hrv->fs);
  ppg_biquad_lowpass(&hrv->lp, fminf(LP_HZ, 0.4f * hrv->fs), hrv->fs);
  hrv->settle = (uint16_t)(SETTLE_START_S * hrv->fs);
  hrv->refractory = (uint16_t)ceilf(REFRACTORY_S * hrv->fs);
  hrv->env_decay = expf(-1.0f / (ENV_TAU_S * hrv->fs));
  hrv->armed = true;
  hrv->pending_break = true;
}

void ppg_hrv_push_accel(PPGHrv *hrv, const PPGAccelSample *acc, size_t n) {
  const uint32_t guard = (uint32_t)(MOTION_GUARD_S * hrv->fs);

  for (size_t i = 0; i < n; i++) {
    if (ppg_accel_deviation(hrv->acc_mean, &hrv->acc_valid, &acc[i]) > MOTION_MG) {
      // The samples cover about the time of the next PPG samples.
      hrv->motion_until = hrv->n + (uint32_t)i + guard;
    }
  }
}

static void prv_reject(PPGHrv *hrv) {
  if ((hrv->pending_rejects & META_REJECTS) != META_REJECTS) {
    hrv->pending_rejects++;
  }
}

static void prv_accept(PPGHrv *hrv, uint16_t ms) {
  hrv->ibi[hrv->ibi_pos] = ms;
  hrv->ibi_meta[hrv->ibi_pos] = hrv->pending_rejects | (hrv->pending_break ? META_BREAK : 0U);
  hrv->ibi_pos = (uint16_t)((hrv->ibi_pos + 1U) % PPG_HRV_MAX_INTERVALS);
  if (hrv->ibi_count < PPG_HRV_MAX_INTERVALS) {
    hrv->ibi_count++;
  }
  hrv->pending_rejects = 0;
  hrv->pending_break = false;

  if (hrv->new_count == sizeof(hrv->new_ibi) / sizeof(hrv->new_ibi[0])) {
    memmove(&hrv->new_ibi[0], &hrv->new_ibi[1], sizeof(hrv->new_ibi) - sizeof(hrv->new_ibi[0]));
    hrv->new_count--;
  }
  hrv->new_ibi[hrv->new_count++] = ms;
}

static void prv_interval(PPGHrv *hrv, float ms) {
  uint16_t med;

  if (hrv->motion_until > hrv->beat_n) {
    prv_reject(hrv);
    return;
  }
  if ((ms < MIN_IBI_MS) || (ms > MAX_IBI_MS)) {
    prv_reject(hrv);
    return;
  }
  hrv->recent[hrv->recent_pos] = (uint16_t)lrintf(ms);
  hrv->recent_pos =
      (uint8_t)((hrv->recent_pos + 1U) % (sizeof(hrv->recent) / sizeof(hrv->recent[0])));
  if (hrv->recent_count < sizeof(hrv->recent) / sizeof(hrv->recent[0])) {
    hrv->recent_count++;
  }
  if (hrv->recent_count < MEDIAN_MIN) {
    // Nothing to compare with yet: neither kept nor counted as rejected.
    hrv->pending_break = true;
    return;
  }
  med = ppg_median_u16(hrv->recent, hrv->recent_count);
  if (fabsf(ms - (float)med) > MEDIAN_TOL * (float)med) {
    prv_reject(hrv);
    return;
  }
  prv_accept(hrv, (uint16_t)lrintf(ms));
}

static void prv_beat(PPGHrv *hrv, uint32_t n, float frac) {
  if (hrv->have_beat) {
    const float samples = (float)(n - hrv->beat_n) + (frac - hrv->beat_frac);

    prv_interval(hrv, samples * 1000.0f / hrv->fs);
  }
  hrv->have_beat = true;
  hrv->beat_n = n;
  hrv->beat_frac = frac;
}

void ppg_hrv_push(PPGHrv *hrv, const int32_t *samples, size_t n) {
  for (size_t i = 0; i < n; i++, hrv->n++) {
    float y;
    float dp;
    const float dc = hrv->d[0];
    const float dm = hrv->d[1];

    if (!hrv->ref_valid) {
      hrv->ref = samples[i];
      hrv->ref_scale = 1.0f / fmaxf(fabsf((float)samples[i]), 1.0f);
      hrv->ref_valid = true;
    }
    // Inverted: blood volume up.
    y = (float)(hrv->ref - (int64_t)samples[i]) * hrv->ref_scale;
    y = ppg_bandpass_run(&hrv->hp, &hrv->lp, hrv->bp, y);
    // Central difference: less noisy than the first difference, one sample later, which the
    // intervals do not see.
    dp = 0.5f * (y - hrv->y[1]);
    hrv->y[1] = hrv->y[0];
    hrv->y[0] = y;
    hrv->d[1] = dc;
    hrv->d[0] = dp;
    hrv->env *= hrv->env_decay;

    if (hrv->settle > 0U) {
      hrv->settle--;
      // Learn the envelope over the last second of settling.
      if (hrv->settle < (uint16_t)hrv->fs) {
        hrv->env = fmaxf(hrv->env, dp);
      }
      continue;
    }

    // The upslope's largest local maximum of the difference is the beat; it is taken once the
    // difference turns negative, past the systolic peak.
    if (hrv->armed && (dc > dm) && (dc >= dp) && (dc > THRESHOLD * hrv->env) &&
        (!hrv->have_cand || (dc > hrv->cand_d)) &&
        (!hrv->have_beat || ((hrv->n - 1U - hrv->beat_n) >= hrv->refractory))) {
      const float den = dm - 2.0f * dc + dp;

      hrv->cand_frac = 0.0f;
      if (den < 0.0f) {
        hrv->cand_frac = ppg_clampf(0.5f * (dm - dp) / den, -0.5f, 0.5f);
      }
      hrv->cand_n = hrv->n - 1U;
      hrv->cand_d = dc;
      hrv->have_cand = true;
    }
    if (dp < 0.0f) {
      if (hrv->have_cand) {
        prv_beat(hrv, hrv->cand_n, hrv->cand_frac);
        // Raised by beats, never lowered by them: a weaker wave taken by mistake must not make
        // the next one easier to take.
        hrv->env = fmaxf(hrv->env, ENV_GAIN * hrv->cand_d + (1.0f - ENV_GAIN) * hrv->env);
        hrv->have_cand = false;
        hrv->armed = false;
      } else {
        hrv->armed = true;
      }
    }
  }
}

void ppg_hrv_discontinuity(PPGHrv *hrv) {
  hrv->ref_valid = false;
  memset(hrv->bp, 0, sizeof(hrv->bp));
  memset(hrv->y, 0, sizeof(hrv->y));
  memset(hrv->d, 0, sizeof(hrv->d));
  hrv->have_beat = false;
  hrv->have_cand = false;
  hrv->armed = true;
  hrv->pending_break = true;
  hrv->settle = (uint16_t)(SETTLE_STEP_S * hrv->fs);
}

size_t ppg_hrv_take_intervals(PPGHrv *hrv, uint16_t *ibi_ms, size_t max) {
  const size_t n = (hrv->new_count < max) ? hrv->new_count : max;

  memcpy(ibi_ms, hrv->new_ibi, n * sizeof(ibi_ms[0]));
  memmove(&hrv->new_ibi[0], &hrv->new_ibi[n], (hrv->new_count - n) * sizeof(hrv->new_ibi[0]));
  hrv->new_count = (uint8_t)(hrv->new_count - n);
  return n;
}

bool ppg_hrv_stats(const PPGHrv *hrv, PPGHrvStats *stats) {
  const size_t n = hrv->ibi_count;
  const size_t first = (hrv->ibi_pos + PPG_HRV_MAX_INTERVALS - n) % PPG_HRV_MAX_INTERVALS;
  float mean = 0.0f;
  float var = 0.0f;
  float ssd = 0.0f;
  uint32_t pairs = 0;
  uint32_t rejected = 0;
  float rejected_frac;
  float quality;

  memset(stats, 0, sizeof(*stats));
  if (n == 0U) {
    return false;
  }
  for (size_t i = 0; i < n; i++) {
    const size_t k = (first + i) % PPG_HRV_MAX_INTERVALS;

    mean += (float)hrv->ibi[k];
    rejected += hrv->ibi_meta[k] & META_REJECTS;
  }
  mean /= (float)n;
  for (size_t i = 0; i < n; i++) {
    const size_t k = (first + i) % PPG_HRV_MAX_INTERVALS;
    const float d = (float)hrv->ibi[k] - mean;

    var += d * d;
    if ((i > 0U) && (hrv->ibi_meta[k] == 0U)) {
      const float s = (float)hrv->ibi[k] -
                      (float)hrv->ibi[(k + PPG_HRV_MAX_INTERVALS - 1U) % PPG_HRV_MAX_INTERVALS];

      ssd += s * s;
      pairs++;
    }
  }

  stats->intervals = (uint16_t)n;
  stats->mean_ms = (uint16_t)lrintf(mean);
  stats->sdnn_ms = (n > 1U) ? (uint16_t)lrintf(sqrtf(var / (float)(n - 1U))) : 0U;
  stats->rmssd_ms = (pairs > 0U) ? (uint16_t)lrintf(sqrtf(ssd / (float)pairs)) : 0U;
  rejected_frac = (float)rejected / (float)(rejected + n);
  stats->rejected_pct = (uint8_t)lrintf(100.0f * rejected_frac);

  // Confidence grows with the number of intervals (full at 90) and falls with the rejected
  // fraction (none at 50%) and with the successive differences that could not be used.
  quality = 0.5f + 0.5f * ppg_clampf(((float)n - (float)STATS_MIN) / 60.0f, 0.0f, 1.0f);
  quality *= ppg_clampf(1.0f - 2.0f * rejected_frac, 0.0f, 1.0f);
  quality *= (n > 1U) ? (float)pairs / (float)(n - 1U) : 0.0f;
  stats->quality = (uint8_t)lrintf(100.0f * quality);
  return n >= STATS_MIN;
}
