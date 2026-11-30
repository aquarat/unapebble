/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "geo.h"

#include <math.h>
#include <stddef.h>

#define PI_D       3.14159265358979323846
#define EARTH_C_M  40075016.686
#define MAX_LAT_E7 850511287

static int32_t prv_clamp_world(double v) {
  if (v < 0.0) {
    return 0;
  }
  if (v > (double)(SPORT_GEO_WORLD - 1)) {
    return SPORT_GEO_WORLD - 1;
  }
  return (int32_t)v;
}

SportGeoPoint sport_geo_project(int32_t lat_e7, int32_t lon_e7) {
  if (lat_e7 > MAX_LAT_E7) {
    lat_e7 = MAX_LAT_E7;
  } else if (lat_e7 < -MAX_LAT_E7) {
    lat_e7 = -MAX_LAT_E7;
  }

  const double lat = (double)lat_e7 * 1e-7 * PI_D / 180.0;
  const double lon = (double)lon_e7 * 1e-7;
  const double x = (lon + 180.0) / 360.0 * SPORT_GEO_WORLD;
  const double y = (1.0 - log(tan(lat) + 1.0 / cos(lat)) / PI_D) / 2.0 * SPORT_GEO_WORLD;

  return (SportGeoPoint){.x = prv_clamp_world(x + 0.5), .y = prv_clamp_world(y + 0.5)};
}

int32_t sport_geo_lat_e7(int32_t y) {
  const double n = PI_D * (1.0 - 2.0 * (double)y / SPORT_GEO_WORLD);
  const double lat = atan(sinh(n)) * 180.0 / PI_D;

  return (int32_t)lround(lat * 1e7);
}

uint32_t sport_geo_m_per_unit_q16(int32_t lat_e7) {
  const double lat = (double)lat_e7 * 1e-7 * PI_D / 180.0;

  return (uint32_t)lround(EARTH_C_M * cos(lat) / SPORT_GEO_WORLD * 65536.0);
}

uint32_t sport_geo_units_to_m(uint32_t units, uint32_t m_per_unit_q16) {
  return (uint32_t)(((uint64_t)units * m_per_unit_q16 + 32768U) >> 16);
}

uint32_t sport_geo_m_to_units(uint32_t m, uint32_t m_per_unit_q16) {
  if (m_per_unit_q16 == 0) {
    return 0;
  }
  return (uint32_t)(((uint64_t)m << 16) / m_per_unit_q16);
}

static uint64_t prv_isqrt64(uint64_t v) {
  uint64_t r = (uint64_t)sqrt((double)v);

  // Correct the double's rounding
  while (r * r > v) {
    r--;
  }
  while ((r + 1) * (r + 1) <= v) {
    r++;
  }
  return r;
}

uint32_t sport_geo_dist(SportGeoPoint a, SportGeoPoint b) {
  const int64_t dx = (int64_t)a.x - b.x;
  const int64_t dy = (int64_t)a.y - b.y;
  const uint64_t d = prv_isqrt64((uint64_t)(dx * dx + dy * dy));

  return d > UINT32_MAX ? UINT32_MAX : (uint32_t)d;
}

uint64_t sport_geo_seg_dist2(SportGeoPoint p, SportGeoPoint a, SportGeoPoint b, uint32_t *t_q16) {
  const int64_t vx = (int64_t)b.x - a.x;
  const int64_t vy = (int64_t)b.y - a.y;
  const int64_t wx = (int64_t)p.x - a.x;
  const int64_t wy = (int64_t)p.y - a.y;
  const int64_t len2 = vx * vx + vy * vy;
  int64_t dot = wx * vx + wy * vy;
  uint32_t t = 0;

  if (len2 > 0 && dot > 0) {
    if (dot >= len2) {
      t = 65536;
    } else {
      // dot < len2 < 2^60: scale without overflow
      t = (uint32_t)((double)dot / (double)len2 * 65536.0);
    }
  }
  if (t_q16 != NULL) {
    *t_q16 = t;
  }

  const int64_t nx = a.x + (int64_t)(((double)vx * t) / 65536.0);
  const int64_t ny = a.y + (int64_t)(((double)vy * t) / 65536.0);
  const int64_t dx = p.x - nx;
  const int64_t dy = p.y - ny;

  return (uint64_t)(dx * dx + dy * dy);
}
