/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "mapdraw.h"

#include <stdio.h>

// Crossings of a row kept; more are left out.
#define MAX_CROSSINGS 128
#define SCREEN_LIMIT  16000

const uint16_t g_sport_map_scales_m[SPORT_MAP_NUM_SCALES] = {1, 2, 4, 8, 16, 32, 64};

static int64_t prv_div_floor(int64_t a, int64_t b) {
  int64_t q = a / b;

  if ((a % b != 0) && ((a < 0) != (b < 0))) {
    q--;
  }
  return q;
}

static int16_t prv_sat(int64_t v) {
  if (v > SCREEN_LIMIT) {
    return SCREEN_LIMIT;
  }
  if (v < -SCREEN_LIMIT) {
    return -SCREEN_LIMIT;
  }
  return (int16_t)v;
}

void sport_map_view_init(SportMapView *v, SportGeoPoint centre, int16_t w, int16_t h,
                         uint16_t m_per_px) {
  const uint32_t q16 = sport_geo_m_per_unit_q16(sport_geo_lat_e7(centre.y));
  uint64_t upp = q16 > 0 ? (((uint64_t)m_per_px << 16) + q16 / 2) / q16 : 1;

  *v = (SportMapView){
    .centre = centre,
    .w = w,
    .h = h,
    .cx = w / 2,
    .cy = h / 2,
    .upp = upp > 0 ? (uint32_t)upp : 1,
    .m_per_px = m_per_px,
  };
}

void sport_map_view_point(const SportMapView *v, SportGeoPoint p, int16_t *x, int16_t *y) {
  *x = prv_sat(v->cx + prv_div_floor((int64_t)p.x - v->centre.x, v->upp));
  *y = prv_sat(v->cy + prv_div_floor((int64_t)p.y - v->centre.y, v->upp));
}

uint8_t sport_map_pick_level(const SportMapInfo *info, const SportMapView *v) {
  for (uint8_t i = 0; i < info->num_levels; i++) {
    const uint64_t tile = 1ULL << (SPORT_GEO_WORLD_BITS - info->levels[i].zoom);
    if (tile / v->upp >= 128) {
      return i;
    }
  }
  return info->num_levels > 0 ? info->num_levels - 1 : 0;
}

bool sport_map_view_tiles(const SportMapInfo *info, uint8_t level, const SportMapView *v,
                          int32_t *col0, int32_t *row0, int32_t *col1, int32_t *row1) {
  const SportMapLevel *l = &info->levels[level];
  const int64_t tile = 1LL << (SPORT_GEO_WORLD_BITS - l->zoom);
  const int64_t minx = (int64_t)v->centre.x - (int64_t)v->cx * v->upp;
  const int64_t maxx = (int64_t)v->centre.x + (int64_t)(v->w - v->cx) * v->upp;
  const int64_t miny = (int64_t)v->centre.y - (int64_t)v->cy * v->upp;
  const int64_t maxy = (int64_t)v->centre.y + (int64_t)(v->h - v->cy) * v->upp;
  int64_t c0 = prv_div_floor(minx, tile) - l->x0;
  int64_t c1 = prv_div_floor(maxx, tile) - l->x0;
  int64_t r0 = prv_div_floor(miny, tile) - l->y0;
  int64_t r1 = prv_div_floor(maxy, tile) - l->y0;

  if (c1 < 0 || r1 < 0 || c0 >= l->cols || r0 >= l->rows) {
    return false;
  }
  *col0 = (int32_t)(c0 < 0 ? 0 : c0);
  *row0 = (int32_t)(r0 < 0 ? 0 : r0);
  *col1 = (int32_t)(c1 >= l->cols ? l->cols - 1 : c1);
  *row1 = (int32_t)(r1 >= l->rows ? l->rows - 1 : r1);
  return true;
}

void sport_map_tile_xform(SportMapTileXform *t, const SportMapInfo *info, uint8_t level,
                          int32_t col, int32_t row, const SportMapView *v) {
  const SportMapLevel *l = &info->levels[level];
  const unsigned shift = SPORT_GEO_WORLD_BITS - l->zoom;
  const int64_t ox = ((int64_t)l->x0 + col) << shift;
  const int64_t oy = ((int64_t)l->y0 + row) << shift;
  const int64_t unit = 1LL << (shift - l->extent_bits);

  t->ox_q8 = (int64_t)v->cx * 256 + prv_div_floor((ox - v->centre.x) * 256, v->upp);
  t->oy_q8 = (int64_t)v->cy * 256 + prv_div_floor((oy - v->centre.y) * 256, v->upp);
  t->scale_q16 = (unit << 16) / v->upp;
}

void sport_map_xform_point(const SportMapTileXform *t, SportMapXY in, int16_t *x, int16_t *y) {
  *x = prv_sat((t->ox_q8 + ((in.x * t->scale_q16) >> 8)) >> 8);
  *y = prv_sat((t->oy_q8 + ((in.y * t->scale_q16) >> 8)) >> 8);
}

enum {
  OUT_LEFT = 1,
  OUT_RIGHT = 2,
  OUT_TOP = 4,
  OUT_BOTTOM = 8,
};

static int prv_outcode(int64_t x, int64_t y, int32_t xmin, int32_t ymin, int32_t xmax,
                       int32_t ymax) {
  int code = 0;

  if (x < xmin) {
    code |= OUT_LEFT;
  } else if (x > xmax) {
    code |= OUT_RIGHT;
  }
  if (y < ymin) {
    code |= OUT_TOP;
  } else if (y > ymax) {
    code |= OUT_BOTTOM;
  }
  return code;
}

bool sport_map_clip_segment(int32_t *px0, int32_t *py0, int32_t *px1, int32_t *py1, int32_t xmin,
                            int32_t ymin, int32_t xmax, int32_t ymax) {
  int64_t x0 = *px0;
  int64_t y0 = *py0;
  int64_t x1 = *px1;
  int64_t y1 = *py1;
  int c0 = prv_outcode(x0, y0, xmin, ymin, xmax, ymax);
  int c1 = prv_outcode(x1, y1, xmin, ymin, xmax, ymax);

  for (int i = 0; i < 8; i++) {
    if ((c0 | c1) == 0) {
      *px0 = (int32_t)x0;
      *py0 = (int32_t)y0;
      *px1 = (int32_t)x1;
      *py1 = (int32_t)y1;
      return true;
    }
    if ((c0 & c1) != 0) {
      return false;
    }

    const int c = c0 != 0 ? c0 : c1;
    int64_t x;
    int64_t y;
    if (c & OUT_TOP) {
      x = x0 + (x1 - x0) * (ymin - y0) / (y1 - y0);
      y = ymin;
    } else if (c & OUT_BOTTOM) {
      x = x0 + (x1 - x0) * (ymax - y0) / (y1 - y0);
      y = ymax;
    } else if (c & OUT_RIGHT) {
      y = y0 + (y1 - y0) * (xmax - x0) / (x1 - x0);
      x = xmax;
    } else {
      y = y0 + (y1 - y0) * (xmin - x0) / (x1 - x0);
      x = xmin;
    }
    if (c == c0) {
      x0 = x;
      y0 = y;
      c0 = prv_outcode(x0, y0, xmin, ymin, xmax, ymax);
    } else {
      x1 = x;
      y1 = y;
      c1 = prv_outcode(x1, y1, xmin, ymin, xmax, ymax);
    }
  }
  return false;
}

void sport_map_fill(const int16_t *xs, const int16_t *ys, const uint16_t *ring_len,
                    uint8_t num_rings, int16_t w, int16_t h, SportMapSpanFn fn, void *ctx) {
  int32_t xing[MAX_CROSSINGS];
  int32_t ymin = INT32_MAX;
  int32_t ymax = INT32_MIN;
  size_t total = 0;

  for (uint8_t r = 0; r < num_rings; r++) {
    total += ring_len[r];
  }
  for (size_t i = 0; i < total; i++) {
    ymin = ys[i] < ymin ? ys[i] : ymin;
    ymax = ys[i] > ymax ? ys[i] : ymax;
  }
  if (total < 3) {
    return;
  }
  if (ymin < 0) {
    ymin = 0;
  }
  if (ymax > h - 1) {
    ymax = h - 1;
  }

  for (int32_t y = ymin; y <= ymax; y++) {
    // Rows are sampled at their centres, doubled to stay in integers
    const int64_t y2 = 2 * (int64_t)y + 1;
    size_t n = 0;
    size_t base = 0;

    for (uint8_t r = 0; r < num_rings; r++) {
      const uint16_t len = ring_len[r];
      for (uint16_t i = 0; i < len; i++) {
        const size_t a = base + i;
        const size_t b = base + (i + 1 == len ? 0 : i + 1);
        int64_t ya = 2 * (int64_t)ys[a];
        int64_t yb = 2 * (int64_t)ys[b];
        int64_t xa = xs[a];
        int64_t xb = xs[b];
        if (ya == yb) {
          continue;
        }
        if (ya > yb) {
          int64_t t = ya;
          ya = yb;
          yb = t;
          t = xa;
          xa = xb;
          xb = t;
        }
        if (y2 < ya || y2 >= yb || n >= MAX_CROSSINGS) {
          continue;
        }
        // Doubled x of the crossing
        xing[n++] = (int32_t)(2 * xa + prv_div_floor((y2 - ya) * 2 * (xb - xa), yb - ya));
      }
      base += len;
    }

    // Insertion sort: rows cross few edges
    for (size_t i = 1; i < n; i++) {
      const int32_t v = xing[i];
      size_t j = i;
      while (j > 0 && xing[j - 1] > v) {
        xing[j] = xing[j - 1];
        j--;
      }
      xing[j] = v;
    }

    for (size_t i = 0; i + 1 < n; i += 2) {
      // Pixels whose centre 2x + 1 lies in [a, b)
      int64_t x0 = prv_div_floor((int64_t)xing[i], 2);
      int64_t x1 = prv_div_floor((int64_t)xing[i + 1], 2) - 1;
      if (x0 < 0) {
        x0 = 0;
      }
      if (x1 > w - 1) {
        x1 = w - 1;
      }
      if (x0 <= x1) {
        fn(ctx, (int16_t)y, (int16_t)x0, (int16_t)x1);
      }
    }
  }
}

typedef struct ScaleStep {
  uint32_t mm;
  const char *label;
} ScaleStep;

static const ScaleStep s_metric[] = {
  {5000, "5 m"},     {10000, "10 m"},   {20000, "20 m"},     {50000, "50 m"},
  {100000, "100 m"}, {200000, "200 m"}, {500000, "500 m"},   {1000000, "1 km"},
  {2000000, "2 km"}, {5000000, "5 km"}, {10000000, "10 km"}, {20000000, "20 km"},
};

static const ScaleStep s_imperial[] = {
  {6096, "20 ft"},    {15240, "50 ft"},   {30480, "100 ft"},  {60960, "200 ft"},
  {152400, "500 ft"}, {160934, "0.1 mi"}, {321869, "0.2 mi"}, {804672, "0.5 mi"},
  {1609344, "1 mi"},  {3218688, "2 mi"},  {8046720, "5 mi"},  {16093440, "10 mi"},
};

void sport_map_scale_bar(uint16_t m_per_px, int16_t max_px, bool miles, int16_t *px, char *label,
                         size_t label_len) {
  const ScaleStep *steps = miles ? s_imperial : s_metric;
  const size_t n =
      miles ? sizeof(s_imperial) / sizeof(s_imperial[0]) : sizeof(s_metric) / sizeof(s_metric[0]);
  const uint32_t mm_per_px = (uint32_t)m_per_px * 1000U;
  size_t best = 0;

  for (size_t i = 0; i < n; i++) {
    if (steps[i].mm / mm_per_px <= (uint32_t)max_px) {
      best = i;
    }
  }
  *px = (int16_t)(steps[best].mm / mm_per_px);
  if (*px < 1) {
    *px = 1;
  }
  snprintf(label, label_len, "%s", steps[best].label);
}
