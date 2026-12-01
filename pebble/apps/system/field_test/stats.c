/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "stats.h"

#include <string.h>

#define HRV_GAP 0x8000U

bool ft_diff_add(FtDiff *d, uint16_t a, uint16_t b) {
  if (a == 0 || b == 0) {
    return false;
  }
  const int32_t diff = (int32_t)a - (int32_t)b;
  d->n++;
  d->sum += diff;
  d->sum_abs += (uint32_t)(diff < 0 ? -diff : diff);
  return true;
}

uint32_t ft_diff_mad_x10(const FtDiff *d) {
  return d->n ? (d->sum_abs * 10U + d->n / 2U) / d->n : 0;
}

int32_t ft_diff_bias_x10(const FtDiff *d) {
  if (d->n == 0) {
    return 0;
  }
  const int32_t num = d->sum * 10;
  const int32_t half = (int32_t)d->n / 2;
  return (num >= 0 ? num + half : num - half) / (int32_t)d->n;
}

void ft_series_init(FtSeries *s, uint16_t *storage, uint16_t cap) {
  *s = (FtSeries){.v = storage, .cap = cap};
}

void ft_series_add(FtSeries *s, uint16_t value) {
  if (s->n >= s->cap) {
    s->dropped++;
    return;
  }
  uint16_t i = s->n;
  while (i > 0 && s->v[i - 1] > value) {
    s->v[i] = s->v[i - 1];
    i--;
  }
  s->v[i] = value;
  s->n++;
}

uint16_t ft_series_median(const FtSeries *s) {
  return s->n ? s->v[(s->n - 1) / 2] : 0;
}

uint16_t ft_series_min(const FtSeries *s) {
  return s->n ? s->v[0] : 0;
}

uint16_t ft_series_max(const FtSeries *s) {
  return s->n ? s->v[s->n - 1] : 0;
}

void ft_hrv_init(FtHrv *h) {
  memset(h, 0, sizeof(*h));
  h->gap = true;
}

void ft_hrv_break(FtHrv *h) {
  h->gap = true;
}

bool ft_hrv_add(FtHrv *h, uint16_t ms) {
  bool ok = ms >= FT_HRV_MIN_MS && ms <= FT_HRV_MAX_MS;

  if (ok && !h->gap && h->last_ms) {
    const uint32_t step = ms > h->last_ms ? ms - h->last_ms : h->last_ms - ms;
    ok = step * 100U <= (uint32_t)h->last_ms * FT_HRV_MAX_STEP_PCT;
  }
  if (!ok) {
    h->rejected++;
    // The next one in range starts a new run: it is not compared with the last accepted (an
    // artefact accepted first would otherwise reject everything after it), nor adjacent to it
    h->gap = true;
    return false;
  }
  if (h->n >= FT_HRV_MAX) {
    return false;
  }
  h->ms[h->n++] = (uint16_t)(ms | (h->gap ? HRV_GAP : 0));
  h->last_ms = ms;
  h->gap = false;
  return true;
}

uint32_t ft_isqrt(uint64_t v) {
  uint64_t r = 0;
  uint64_t bit = 1ULL << 62;

  while (bit > v) {
    bit >>= 2;
  }
  while (bit) {
    if (v >= r + bit) {
      v -= r + bit;
      r = (r >> 1) + bit;
    } else {
      r >>= 1;
    }
    bit >>= 2;
  }
  return (uint32_t)r;
}

void ft_hrv_stats(const FtHrv *h, FtHrvStats *out) {
  uint64_t sum = 0;
  uint64_t sq = 0;
  uint64_t ssd = 0;
  uint16_t succ = 0;

  memset(out, 0, sizeof(*out));
  const uint32_t total = (uint32_t)h->n + h->rejected;
  out->rejected_pct = total ? (uint8_t)((h->rejected * 100U + total / 2U) / total) : 0;
  out->intervals = h->n;
  if (h->n == 0) {
    return;
  }
  for (uint16_t i = 0; i < h->n; i++) {
    sum += h->ms[i] & ~HRV_GAP;
  }
  const uint32_t mean = (uint32_t)((sum + h->n / 2U) / h->n);
  for (uint16_t i = 0; i < h->n; i++) {
    const int32_t d = (int32_t)(h->ms[i] & ~HRV_GAP) - (int32_t)mean;
    sq += (uint64_t)((int64_t)d * d);
    if (i > 0 && !(h->ms[i] & HRV_GAP)) {
      const int32_t s = (int32_t)(h->ms[i] & ~HRV_GAP) - (int32_t)(h->ms[i - 1] & ~HRV_GAP);
      ssd += (uint64_t)((int64_t)s * s);
      succ++;
    }
  }
  out->mean_ms = (uint16_t)mean;
  out->sdnn_ms = (uint16_t)ft_isqrt(h->n > 1 ? sq / (h->n - 1U) : 0);
  out->rmssd_ms = (uint16_t)(succ ? ft_isqrt(ssd / succ) : 0);
  out->successive = succ;
}

uint16_t ft_rr1024_to_ms(uint16_t rr) {
  return (uint16_t)(((uint32_t)rr * 1000U + 512U) / 1024U);
}

int32_t ft_error_pct_x10(int32_t measured, int32_t truth) {
  if (truth == 0) {
    return 0;
  }
  const int64_t num = (int64_t)(measured - truth) * 1000;
  const int64_t half = truth / 2;
  return (int32_t)((num >= 0) == (truth > 0) ? (num + half) / truth : (num - half) / truth);
}

int16_t ft_angle_diff(int32_t a, int32_t b) {
  int32_t d = (a - b) % 360;

  if (d < -180) {
    d += 360;
  } else if (d >= 180) {
    d -= 360;
  }
  return (int16_t)d;
}

FtAxis ft_axis_dominant(int32_t x, int32_t y, int32_t z) {
  const int32_t ax = x < 0 ? -x : x;
  const int32_t ay = y < 0 ? -y : y;
  const int32_t az = z < 0 ? -z : z;

  if (ax >= ay && ax >= az) {
    return x >= 0 ? FtAxis_XPos : FtAxis_XNeg;
  }
  if (ay >= az) {
    return y >= 0 ? FtAxis_YPos : FtAxis_YNeg;
  }
  return z >= 0 ? FtAxis_ZPos : FtAxis_ZNeg;
}

bool ft_axis_matches(FtAxis axis, int32_t x, int32_t y, int32_t z) {
  const int32_t c[] = {x, -x, y, -y, z, -z};
  const int64_t len2 = (int64_t)x * x + (int64_t)y * y + (int64_t)z * z;
  const int32_t v = c[axis];

  // v >= 0.9 |g|, squared: 100 v^2 >= 81 |g|^2
  return len2 > 0 && v > 0 && (int64_t)v * v * 100 >= len2 * 81;
}

const char *ft_axis_name(FtAxis axis) {
  static const char *const names[] = {"+x", "-x", "+y", "-y", "+z", "-z"};
  return names[axis];
}
