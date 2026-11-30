/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

/**
 * @defgroup lib_ppg PPG algorithms
 * @ingroup lib
 * @brief Heart rate, heart rate variability and (experimental) SpO2 from an optical sensor.
 *
 * Sensor independent: the driver feeds raw samples at a fixed rate and reads estimates back. All
 * state lives in caller-provided structures; nothing is allocated. Samples are the sensor's raw
 * counts, with any DC level; more light reflected means a larger count. When the driver changes
 * the LED current, the exposure or the gain, it calls the matching @c _discontinuity() function
 * so the step is not taken for a pulse.
 *
 * Heart rate:
 *
 * @code{.c}
 * static PPGHeartRate s_hr;
 * ppg_hr_init(&s_hr, 20000);
 * // per FIFO batch
 * ppg_hr_push_accel(&s_hr, accel, num_accel, 25000);
 * ppg_hr_push(&s_hr, green, num_green);
 * PPGHeartRateResult r;
 * if (ppg_hr_get(&s_hr, &r)) {
 *   // r.bpm, r.quality
 * }
 * @endcode
 * @{
 */

/** @brief Highest supported PPG sample rate, in mHz. */
#define PPG_MAX_RATE_MHZ 25000U
/** @brief Length of the heart rate analysis window, in seconds. */
#define PPG_HR_WINDOW_S 8U
/** @brief Samples in the heart rate analysis window at the highest rate. */
#define PPG_HR_WINDOW_MAX ((PPG_HR_WINDOW_S * PPG_MAX_RATE_MHZ) / 1000U)
/** @brief FFT length of the heart rate spectrum (zero padded window). */
#define PPG_HR_FFT_LEN 512U
/** @brief Lowest heart rate reported, in beats per minute. */
#define PPG_HR_MIN_BPM 30U
/** @brief Highest heart rate reported, in beats per minute. */
#define PPG_HR_MAX_BPM 220U

/** @brief One accelerometer sample, in mG, in any fixed orientation. */
typedef struct {
  int16_t x;
  int16_t y;
  int16_t z;
} PPGAccelSample;

/** @brief A heart rate estimate. */
typedef struct {
  /** Beats per minute; 0 when there is none. */
  uint16_t bpm;
  /** Signal quality and confidence, 0 (none) to 100. */
  uint8_t quality;
  /** True if the wearer was moving enough during the window to affect the estimate. */
  bool motion;
} PPGHeartRateResult;

/** @cond INTERNAL_HIDDEN */
/* Spectrum bins kept, from 0 Hz: enough for the second harmonic of most heart rates. */
#define PPG_HR_SPEC_BINS 160U
/* Resampled accelerometer samples waiting for their PPG samples. */
#define PPG_HR_ACC_FIFO 64U
/* Taps per accelerometer axis of the adaptive motion canceller. */
#define PPG_HR_NLMS_TAPS 4U

typedef struct {
  float b0, b1, b2, a1, a2;
} PPGBiquad;

typedef struct {
  float z1, z2;
} PPGBiquadState;
/** @endcond */

/** @brief Heart rate estimator state. Opaque: use the functions. */
typedef struct {
  /** @cond INTERNAL_HIDDEN */
  uint32_t rate_mhz;
  uint32_t acc_rate_mhz;
  float fs;
  uint16_t window_len;
  uint16_t pos;
  uint16_t count;
  uint16_t since_estimate;
  uint16_t settle;
  int32_t ref;
  float ref_scale;
  bool ref_valid;
  PPGBiquad hp;
  PPGBiquad lp;
  PPGBiquadState ppg_bp[3];
  PPGBiquadState acc_bp[3][2];
  float acc_phase;
  float acc_sum[3];
  uint16_t acc_sum_n;
  int16_t acc_hold[3];
  int16_t fifo[PPG_HR_ACC_FIFO][3];
  uint8_t fifo_head;
  uint8_t fifo_count;
  bool acc_seen;
  bool acc_primed;
  float nlms_x[3][PPG_HR_NLMS_TAPS];
  float nlms_w[3][PPG_HR_NLMS_TAPS];
  float ppg[PPG_HR_WINDOW_MAX];
  int16_t acc[PPG_HR_WINDOW_MAX][3];
  float fft[PPG_HR_FFT_LEN];
  float ppg_pow[PPG_HR_SPEC_BINS];
  float acc_pow[PPG_HR_SPEC_BINS];
  float tracked_bpm;
  uint8_t lost;
  PPGHeartRateResult result;
  bool result_new;
  /** @endcond */
} PPGHeartRate;

/**
 * @brief Initialize, or reset, a heart rate estimator.
 *
 * @param hr Estimator.
 * @param rate_mhz PPG sample rate in mHz, at most @ref PPG_MAX_RATE_MHZ (20000 for 20 Hz).
 */
void ppg_hr_init(PPGHeartRate *hr, uint32_t rate_mhz);

/**
 * @brief Feed accelerometer samples covering about the same time as the next ppg_hr_push().
 *
 * They are resampled to the PPG rate. Optional: without them there is no motion handling.
 *
 * @param hr Estimator.
 * @param acc Samples.
 * @param n Number of samples.
 * @param rate_mhz Their sample rate in mHz.
 */
void ppg_hr_push_accel(PPGHeartRate *hr, const PPGAccelSample *acc, size_t n, uint32_t rate_mhz);

/**
 * @brief Feed PPG samples of the green channel.
 *
 * @param hr Estimator.
 * @param samples Raw counts.
 * @param n Number of samples.
 */
void ppg_hr_push(PPGHeartRate *hr, const int32_t *samples, size_t n);

/**
 * @brief Mark a step in the signal: the LED current, exposure or gain changed before the next
 * sample.
 *
 * @param hr Estimator.
 */
void ppg_hr_discontinuity(PPGHeartRate *hr);

/**
 * @brief Get the latest estimate, made about once a second once the window has filled.
 *
 * @param hr Estimator.
 * @param[out] result The estimate.
 * @return true if an estimate was made since the last call.
 */
bool ppg_hr_get(PPGHeartRate *hr, PPGHeartRateResult *result);

/** @brief Beat-to-beat intervals kept for the HRV statistics. */
#define PPG_HRV_MAX_INTERVALS 128U

/** @brief HRV statistics over the accepted beat-to-beat intervals. */
typedef struct {
  /** Number of accepted intervals the statistics use. */
  uint16_t intervals;
  /** Mean interval, in ms. */
  uint16_t mean_ms;
  /** Standard deviation of the intervals, in ms. */
  uint16_t sdnn_ms;
  /** Root mean square of successive differences, in ms. */
  uint16_t rmssd_ms;
  /** Fraction of detected intervals rejected as artefacts, in percent. */
  uint8_t rejected_pct;
  /** Quality of the statistics, 0 to 100; below 50 they should not be shown. */
  uint8_t quality;
} PPGHrvStats;

/** @brief HRV estimator state. Opaque: use the functions. */
typedef struct {
  /** @cond INTERNAL_HIDDEN */
  uint32_t rate_mhz;
  float fs;
  uint32_t n;
  int32_t ref;
  float ref_scale;
  bool ref_valid;
  PPGBiquad hp;
  PPGBiquad lp;
  PPGBiquadState bp[3];
  float y[2];
  float d[2];
  uint16_t settle;
  uint16_t refractory;
  float env;
  float env_decay;
  bool armed;
  bool have_cand;
  uint32_t cand_n;
  float cand_frac;
  float cand_d;
  bool have_beat;
  uint32_t beat_n;
  float beat_frac;
  float acc_mean[3];
  bool acc_valid;
  uint32_t motion_until;
  uint16_t recent[5];
  uint8_t recent_count;
  uint8_t recent_pos;
  uint16_t ibi[PPG_HRV_MAX_INTERVALS];
  uint8_t ibi_meta[PPG_HRV_MAX_INTERVALS];
  uint16_t ibi_count;
  uint16_t ibi_pos;
  uint8_t pending_rejects;
  bool pending_break;
  uint16_t new_ibi[16];
  uint8_t new_count;
  /** @endcond */
} PPGHrv;

/**
 * @brief Initialize, or reset, an HRV estimator.
 *
 * @param hrv Estimator.
 * @param rate_mhz PPG sample rate in mHz, at most @ref PPG_MAX_RATE_MHZ.
 */
void ppg_hrv_init(PPGHrv *hrv, uint32_t rate_mhz);

/**
 * @brief Feed accelerometer samples; movement makes the intervals of that time unusable.
 *
 * @param hrv Estimator.
 * @param acc Samples, in mG.
 * @param n Number of samples.
 */
void ppg_hrv_push_accel(PPGHrv *hrv, const PPGAccelSample *acc, size_t n);

/**
 * @brief Feed PPG samples of the green channel.
 *
 * @param hrv Estimator.
 * @param samples Raw counts.
 * @param n Number of samples.
 */
void ppg_hrv_push(PPGHrv *hrv, const int32_t *samples, size_t n);

/** @brief Mark a step in the signal, as ppg_hr_discontinuity(). */
void ppg_hrv_discontinuity(PPGHrv *hrv);

/**
 * @brief Take the intervals accepted since the last call, oldest first.
 *
 * @param hrv Estimator.
 * @param[out] ibi_ms Room for @p max intervals, in ms.
 * @param max Room in @p ibi_ms.
 * @return Number of intervals written.
 */
size_t ppg_hrv_take_intervals(PPGHrv *hrv, uint16_t *ibi_ms, size_t max);

/**
 * @brief Compute the statistics over the intervals kept.
 *
 * @param hrv Estimator.
 * @param[out] stats The statistics.
 * @return true if there are enough intervals (at least 30) for them to mean anything.
 */
bool ppg_hrv_stats(const PPGHrv *hrv, PPGHrvStats *stats);

/** @brief Length of the SpO2 analysis window, in seconds. */
#define PPG_SPO2_WINDOW_S 8U
/** @brief Samples per channel in the SpO2 window at the highest rate. */
#define PPG_SPO2_WINDOW_MAX ((PPG_SPO2_WINDOW_S * PPG_MAX_RATE_MHZ) / 1000U)

/**
 * @brief An SpO2 estimate. EXPERIMENTAL and UNCALIBRATED.
 *
 * The percentage comes from the ratio of ratios through the textbook line 110 - 25 R, not from a
 * calibration of this sensor against a reference oximeter. It is not a medical measurement.
 */
typedef struct {
  /** Ratio of ratios (AC/DC red over AC/DC infrared), times 1000. */
  uint16_t r_milli;
  /** Uncalibrated estimate in percent, clamped to 70..100; 0 when there is none. */
  uint8_t percent_uncalibrated;
  /** Quality, 0 to 100: pulse agreement between the channels, perfusion and stillness. */
  uint8_t quality;
} PPGSpO2Result;

/** @brief SpO2 estimator state. Opaque: use the functions. */
typedef struct {
  /** @cond INTERNAL_HIDDEN */
  uint32_t rate_mhz;
  uint16_t window_len;
  uint16_t pos;
  uint16_t count;
  uint16_t since_estimate;
  uint16_t settle;
  float fs;
  int32_t ref[2];
  bool ref_valid;
  float dc[2];
  float dc_alpha;
  PPGBiquad hp;
  PPGBiquad lp;
  PPGBiquadState bp[2][3];
  float red[PPG_SPO2_WINDOW_MAX];
  float ir[PPG_SPO2_WINDOW_MAX];
  float acc_mean[3];
  bool acc_valid;
  float motion;
  float motion_decay;
  PPGSpO2Result result;
  bool result_new;
  /** @endcond */
} PPGSpO2;

/**
 * @brief Initialize, or reset, an SpO2 estimator.
 *
 * @param spo2 Estimator.
 * @param rate_mhz Sample rate per channel in mHz, at most @ref PPG_MAX_RATE_MHZ.
 */
void ppg_spo2_init(PPGSpO2 *spo2, uint32_t rate_mhz);

/**
 * @brief Feed accelerometer samples; movement lowers the quality.
 *
 * @param spo2 Estimator.
 * @param acc Samples, in mG.
 * @param n Number of samples.
 */
void ppg_spo2_push_accel(PPGSpO2 *spo2, const PPGAccelSample *acc, size_t n);

/**
 * @brief Feed red and infrared samples taken together.
 *
 * @param spo2 Estimator.
 * @param red Raw counts of the red channel.
 * @param ir Raw counts of the infrared channel.
 * @param n Number of samples of each.
 */
void ppg_spo2_push(PPGSpO2 *spo2, const int32_t *red, const int32_t *ir, size_t n);

/** @brief Mark a step in either channel, as ppg_hr_discontinuity(). */
void ppg_spo2_discontinuity(PPGSpO2 *spo2);

/**
 * @brief Get the latest estimate, made about once a second once the window has filled.
 *
 * @param spo2 Estimator.
 * @param[out] result The estimate.
 * @return true if an estimate was made since the last call.
 */
bool ppg_spo2_get(PPGSpO2 *spo2, PPGSpO2Result *result);

/**
 * @brief How much samples vary about their straight line, relative to their level.
 *
 * The RMS of the residual of a least-squares line, over the mean, in millionths: a pulse's share
 * of the light, with the sensor's noise. With nothing on a sensor it is the noise alone, which a
 * driver can use to tell that there is no pulse to measure.
 *
 * @param samples Raw counts, at least 3.
 * @param n Number of samples.
 * @return The variation in ppm; 0 for fewer than 3 samples or a level of 0 or less.
 */
uint32_t ppg_variation_ppm(const int32_t *samples, size_t n);

/** @} */
