/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

// The field test's arithmetic: differences between two heart rates, medians, HRV statistics of
// beat-to-beat intervals, percentage errors and angles. No state outside the structures.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//! Two readings of one quantity compared where both are there: mean absolute difference and bias.
typedef struct FtDiff {
  uint32_t n;
  uint32_t sum_abs;
  int32_t sum;
} FtDiff;

//! Count a pair; a 0 in either (no reading) is left out. @return whether it counted.
bool ft_diff_add(FtDiff *d, uint16_t a, uint16_t b);
//! Mean absolute difference, in tenths; 0 without pairs.
uint32_t ft_diff_mad_x10(const FtDiff *d);
//! Mean of a - b, in tenths.
int32_t ft_diff_bias_x10(const FtDiff *d);

//! Values kept sorted, for their median, in storage the caller gives.
typedef struct FtSeries {
  uint16_t *v;
  uint16_t cap;
  uint16_t n;
  //! Values that did not fit.
  uint32_t dropped;
} FtSeries;

void ft_series_init(FtSeries *s, uint16_t *storage, uint16_t cap);
void ft_series_add(FtSeries *s, uint16_t value);
//! The median (the lower of the two middle values), 0 when empty.
uint16_t ft_series_median(const FtSeries *s);
uint16_t ft_series_min(const FtSeries *s);
uint16_t ft_series_max(const FtSeries *s);

//! Beat-to-beat intervals, in ms, with the gaps between runs of them.
#define FT_HRV_MAX    600
#define FT_HRV_MIN_MS 300
#define FT_HRV_MAX_MS 2000
//! An interval more than this many percent from the one before is an artefact.
#define FT_HRV_MAX_STEP_PCT 20

typedef struct FtHrv {
  //! Accepted intervals; bit 15 marks one that does not follow the one before it.
  uint16_t ms[FT_HRV_MAX];
  uint16_t n;
  uint16_t rejected;
  uint16_t last_ms;
  bool gap;
} FtHrv;

typedef struct FtHrvStats {
  uint16_t intervals;
  uint16_t mean_ms;
  uint16_t sdnn_ms;
  //! From adjacent accepted intervals only.
  uint16_t rmssd_ms;
  uint16_t successive;
  uint8_t rejected_pct;
} FtHrvStats;

void ft_hrv_init(FtHrv *h);
//! Add an interval: out of range, or too far from the one before in a run, it is rejected, and
//! the next in range starts a new run. @return whether it was accepted.
bool ft_hrv_add(FtHrv *h, uint16_t ms);
//! Mark a break: the next interval does not follow the last (a lost reading, a reconnection).
void ft_hrv_break(FtHrv *h);
void ft_hrv_stats(const FtHrv *h, FtHrvStats *out);

//! A strap's RR interval, 1/1024 s, in ms, rounded.
uint16_t ft_rr1024_to_ms(uint16_t rr);

//! (measured - truth) / truth, in tenths of a percent; 0 when truth is 0.
int32_t ft_error_pct_x10(int32_t measured, int32_t truth);

//! a - b in degrees, in -180..179.
int16_t ft_angle_diff(int32_t a, int32_t b);

//! Accelerometer axes.
typedef enum FtAxis {
  FtAxis_XPos,
  FtAxis_XNeg,
  FtAxis_YPos,
  FtAxis_YNeg,
  FtAxis_ZPos,
  FtAxis_ZNeg,
} FtAxis;

//! The axis gravity reads along: the largest component, and its sign.
FtAxis ft_axis_dominant(int32_t x, int32_t y, int32_t z);
//! Whether the reading lies within about 25 degrees of @p axis: that component is at least 90% of
//! the vector's length.
bool ft_axis_matches(FtAxis axis, int32_t x, int32_t y, int32_t z);
const char *ft_axis_name(FtAxis axis);

//! Integer square root.
uint32_t ft_isqrt(uint64_t v);
