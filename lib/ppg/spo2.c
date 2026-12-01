/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// SpO2 from the ratio of ratios of red and infrared. EXPERIMENTAL and UNCALIBRATED.
//
// Each channel is band-passed to its pulse (AC) and divided by its slowly tracked level (DC), so
// the window holds AC/DC of both and an LED change only needs the filters restarted. R is the
// least-squares slope of red AC/DC against infrared AC/DC over the window: for pulses of the
// same shape it is the ratio of their amplitudes, like a ratio of RMS values, but noise that is
// not in both channels does not raise it. The percentage is the textbook line 110 - 25 R, not a
// calibration of any sensor against a reference oximeter.

#include "ppg_internal.h"

#include <math.h>
#include <string.h>

#define HP_HZ    0.5f
#define LP_HZ    4.0f
#define DC_TAU_S 2.0f
#define SETTLE_S 1.0f
// Accelerometer deviation (mG over the axes) taking all the quality away, and how long it counts.
#define MOTION_FULL_MG 200.0f
#define MOTION_TAU_S   4.0f
// Correlation of the red and infrared pulses mapping to no and to full quality.
#define CORR_LOW  0.7f
#define CORR_HIGH 0.95f
// Infrared perfusion index (peak to peak, %) of full quality.
#define PERFUSION_FULL_PCT 0.2f

void ppg_spo2_init(PPGSpO2 *spo2, uint32_t rate_mhz) {
  memset(spo2, 0, sizeof(*spo2));
  spo2->fs = ppg_rate_hz(rate_mhz);
  spo2->rate_mhz = (uint32_t)(spo2->fs * 1000.0f + 0.5f);
  spo2->window_len = (uint16_t)((float)PPG_SPO2_WINDOW_S * spo2->fs + 0.5f);
  if (spo2->window_len > PPG_SPO2_WINDOW_MAX) {
    spo2->window_len = PPG_SPO2_WINDOW_MAX;
  }
  ppg_biquad_highpass(&spo2->hp, HP_HZ, spo2->fs);
  ppg_biquad_lowpass(&spo2->lp, LP_HZ, spo2->fs);
  spo2->dc_alpha = 1.0f / (DC_TAU_S * spo2->fs);
  spo2->motion_decay = expf(-1.0f / (MOTION_TAU_S * spo2->fs));
  spo2->settle = (uint16_t)(SETTLE_S * spo2->fs);
}

void ppg_spo2_push_accel(PPGSpO2 *spo2, const PPGAccelSample *acc, size_t n) {
  for (size_t i = 0; i < n; i++) {
    spo2->motion =
        fmaxf(spo2->motion, ppg_accel_deviation(spo2->acc_mean, &spo2->acc_valid, &acc[i]));
  }
}

static void prv_estimate(PPGSpO2 *spo2) {
  PPGSpO2Result *r = &spo2->result;
  const size_t len = spo2->window_len;
  float srr = 0.0f;
  float sii = 0.0f;
  float sri = 0.0f;
  float ratio;
  float corr;
  float perfusion;
  float quality;

  for (size_t i = 0; i < len; i++) {
    srr += spo2->red[i] * spo2->red[i];
    sii += spo2->ir[i] * spo2->ir[i];
    sri += spo2->red[i] * spo2->ir[i];
  }
  memset(r, 0, sizeof(*r));
  spo2->result_new = true;
  if ((srr <= 0.0f) || (sii <= 0.0f) || (sri <= 0.0f)) {
    return;
  }
  ratio = sri / sii;
  corr = sri / sqrtf(srr * sii);
  // Peak to peak of a sine with the infrared's RMS, in percent of its DC.
  perfusion = 100.0f * 2.8284271f * sqrtf(sii / (float)len);

  quality = ppg_clampf((corr - CORR_LOW) / (CORR_HIGH - CORR_LOW), 0.0f, 1.0f);
  quality *= ppg_clampf(perfusion / PERFUSION_FULL_PCT, 0.0f, 1.0f);
  quality *= 1.0f - ppg_clampf(spo2->motion / MOTION_FULL_MG, 0.0f, 1.0f);

  r->r_milli = (uint16_t)lrintf(ppg_clampf(1000.0f * ratio, 0.0f, 65535.0f));
  r->percent_uncalibrated = (uint8_t)lrintf(ppg_clampf(110.0f - 25.0f * ratio, 70.0f, 100.0f));
  r->quality = (uint8_t)lrintf(100.0f * quality);
}

void ppg_spo2_push(PPGSpO2 *spo2, const int32_t *red, const int32_t *ir, size_t n) {
  const uint16_t period = (uint16_t)lrintf(spo2->fs);

  for (size_t i = 0; i < n; i++) {
    const int32_t raw[2] = {red[i], ir[i]};
    float rel[2];

    if (!spo2->ref_valid) {
      spo2->ref[0] = red[i];
      spo2->ref[1] = ir[i];
      spo2->dc[0] = 0.0f;
      spo2->dc[1] = 0.0f;
      spo2->ref_valid = true;
    }
    for (size_t c = 0; c < 2U; c++) {
      const float v = (float)((int64_t)raw[c] - spo2->ref[c]);
      const float y = ppg_bandpass_run(&spo2->hp, &spo2->lp, spo2->bp[c], v);
      const float level = (float)spo2->ref[c] + spo2->dc[c];

      spo2->dc[c] += spo2->dc_alpha * (v - spo2->dc[c]);
      rel[c] = (level > 1.0f) ? (y / level) : 0.0f;
    }
    if (spo2->settle > 0U) {
      spo2->settle--;
      rel[0] = 0.0f;
      rel[1] = 0.0f;
    }

    spo2->red[spo2->pos] = rel[0];
    spo2->ir[spo2->pos] = rel[1];
    spo2->pos = (uint16_t)((spo2->pos + 1U) % spo2->window_len);
    if (spo2->count < spo2->window_len) {
      spo2->count++;
    }
    spo2->motion *= spo2->motion_decay;
    if (spo2->since_estimate < UINT16_MAX) {
      spo2->since_estimate++;
    }
    if ((spo2->count == spo2->window_len) && (spo2->since_estimate >= period)) {
      prv_estimate(spo2);
      spo2->since_estimate = 0;
    }
  }
}

void ppg_spo2_discontinuity(PPGSpO2 *spo2) {
  spo2->ref_valid = false;
  memset(spo2->bp, 0, sizeof(spo2->bp));
  spo2->settle = (uint16_t)(SETTLE_S * spo2->fs);
}

bool ppg_spo2_get(PPGSpO2 *spo2, PPGSpO2Result *result) {
  const bool fresh = spo2->result_new;

  *result = spo2->result;
  spo2->result_new = false;
  return fresh;
}
