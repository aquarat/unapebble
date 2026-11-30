/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "route.h"

#include <errno.h>
#include <string.h>

#include <pbl/crc/crc.h>

// Matches this much farther than the nearest still count, so that the earliest of overlapping
// stretches wins: the start of a loop rather than its end.
#define TIE_M 10

static uint32_t prv_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

int sport_route_parse(SportRoute *r, const uint8_t *data, size_t len, uint16_t max_points) {
  MapsUrteHeader hdr;

  if (len < sizeof(hdr)) {
    return -EINVAL;
  }
  memcpy(&hdr, data, sizeof(hdr));
  if (memcmp(hdr.magic, MAPS_URTE_MAGIC, 4) != 0 || hdr.version != MAPS_URTE_VERSION ||
      hdr.header_size != MAPS_URTE_HEADER_SIZE || hdr.file_size != len || hdr.num_points < 2 ||
      hdr.num_points > MAPS_URTE_MAX_POINTS ||
      len != MAPS_URTE_HEADER_SIZE + (size_t)hdr.num_points * sizeof(MapsUrtePoint)) {
    return -EINVAL;
  }
  if (hdr.num_points > max_points) {
    return -EFBIG;
  }
  if (pbl_crc32(0, &data[MAPS_CRC_START], len - MAPS_CRC_START) != hdr.crc32) {
    return -EBADMSG;
  }

  memcpy(r->name, hdr.name, MAPS_NAME_LEN);
  r->name[MAPS_NAME_LEN] = '\0';
  r->count = (uint16_t)hdr.num_points;

  const uint8_t *p = &data[MAPS_URTE_HEADER_SIZE];
  int32_t min_lat = INT32_MAX;
  int32_t max_lat = INT32_MIN;

  for (uint16_t i = 0; i < r->count; i++, p += sizeof(MapsUrtePoint)) {
    const int32_t lat = (int32_t)prv_le32(p);
    const int32_t lon = (int32_t)prv_le32(&p[4]);
    min_lat = lat < min_lat ? lat : min_lat;
    max_lat = lat > max_lat ? lat : max_lat;
    r->points[i] = sport_geo_project(lat, lon);
  }

  r->m_per_unit_q16 = sport_geo_m_per_unit_q16((int32_t)(((int64_t)min_lat + max_lat) / 2));
  r->min_x = r->max_x = r->points[0].x;
  r->min_y = r->max_y = r->points[0].y;
  r->along_dm[0] = 0;
  for (uint16_t i = 1; i < r->count; i++) {
    const SportGeoPoint q = r->points[i];
    const uint64_t units = sport_geo_dist(r->points[i - 1], q);
    r->along_dm[i] = r->along_dm[i - 1] + (uint32_t)((units * r->m_per_unit_q16 * 10U) >> 16);
    r->min_x = q.x < r->min_x ? q.x : r->min_x;
    r->max_x = q.x > r->max_x ? q.x : r->max_x;
    r->min_y = q.y < r->min_y ? q.y : r->min_y;
    r->max_y = q.y > r->max_y ? q.y : r->max_y;
  }

  return 0;
}

uint32_t sport_route_length_dm(const SportRoute *r) {
  return r->count > 0 ? r->along_dm[r->count - 1] : 0;
}

void sport_route_follow_init(SportRouteFollow *f) {
  *f = (SportRouteFollow){};
}

static uint32_t prv_units(uint64_t d2) {
  uint64_t d = 0;
  uint64_t v = d2;
  uint64_t bit = 1ULL << 62;

  while (bit > v) {
    bit >>= 2;
  }
  while (bit != 0) {
    if (v >= d + bit) {
      v -= d + bit;
      d = (d >> 1) + bit;
    } else {
      d >>= 1;
    }
    bit >>= 2;
  }
  return d > UINT32_MAX ? UINT32_MAX : (uint32_t)d;
}

typedef struct Match {
  uint16_t segment;
  uint32_t t_q16;
  uint64_t d2;
} Match;

// The nearest segment in [lo, hi), the earliest of those within TIE_M of it.
static Match prv_search(const SportRoute *r, SportGeoPoint p, uint16_t lo, uint16_t hi) {
  Match best = {.d2 = UINT64_MAX};
  const uint64_t tie = sport_geo_m_to_units(TIE_M, r->m_per_unit_q16);

  for (uint16_t i = lo; i < hi; i++) {
    uint32_t t;
    const uint64_t d2 = sport_geo_seg_dist2(p, r->points[i], r->points[i + 1], &t);
    if (d2 < best.d2) {
      best = (Match){.segment = i, .t_q16 = t, .d2 = d2};
    }
  }
  if (best.d2 == UINT64_MAX) {
    return best;
  }

  // The earliest within the tie distance of the best
  const uint64_t d = prv_units(best.d2);
  const uint64_t lim = (d + tie) * (d + tie);
  for (uint16_t i = lo; i < best.segment; i++) {
    uint32_t t;
    const uint64_t d2 = sport_geo_seg_dist2(p, r->points[i], r->points[i + 1], &t);
    if (d2 <= lim) {
      return (Match){.segment = i, .t_q16 = t, .d2 = d2};
    }
  }
  return best;
}

SportRouteEvent sport_route_follow(SportRouteFollow *f, const SportRoute *r, SportGeoPoint p) {
  const uint16_t segments = r->count > 1 ? r->count - 1 : 0;
  const uint32_t reacquire = sport_geo_m_to_units(SPORT_ROUTE_REACQUIRE_M, r->m_per_unit_q16);
  SportRouteEvent event = SportRouteEvent_None;
  Match m = {.d2 = UINT64_MAX};

  if (segments == 0) {
    return event;
  }

  if (f->matched) {
    const uint16_t lo = f->segment > SPORT_ROUTE_BEHIND ? f->segment - SPORT_ROUTE_BEHIND : 0;
    const uint16_t hi = (uint32_t)f->segment + SPORT_ROUTE_AHEAD < segments
                            ? f->segment + SPORT_ROUTE_AHEAD
                            : segments;
    m = prv_search(r, p, lo, hi);
  }
  if (!f->matched || prv_units(m.d2) > reacquire) {
    // Ahead of the last match first, then the whole route
    Match g = {.d2 = UINT64_MAX};
    if (f->matched) {
      g = prv_search(r, p, f->segment, segments);
    }
    if (g.d2 == UINT64_MAX || prv_units(g.d2) > reacquire) {
      Match all = prv_search(r, p, 0, segments);
      if (all.d2 < g.d2) {
        g = all;
      }
    }
    if (g.d2 < m.d2) {
      m = g;
    }
  }

  f->matched = true;
  f->segment = m.segment;
  const uint32_t a = r->along_dm[m.segment];
  const uint32_t b = r->along_dm[m.segment + 1];
  f->along_dm = a + (uint32_t)(((uint64_t)(b - a) * m.t_q16) >> 16);
  f->to_go_dm = sport_route_length_dm(r) - f->along_dm;
  f->off_m = sport_geo_units_to_m(prv_units(m.d2), r->m_per_unit_q16);

  if (!f->off_course) {
    f->far_s = f->off_m > SPORT_ROUTE_OFF_M ? f->far_s + 1 : 0;
    if (f->far_s >= SPORT_ROUTE_OFF_S) {
      f->off_course = true;
      f->near_s = 0;
      event = SportRouteEvent_OffCourse;
    }
  } else {
    f->near_s = f->off_m < SPORT_ROUTE_ON_M ? f->near_s + 1 : 0;
    if (f->near_s >= SPORT_ROUTE_ON_S) {
      f->off_course = false;
      f->far_s = 0;
      event = SportRouteEvent_OnCourse;
    }
  }

  return event;
}
