/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "track.h"

#include <string.h>

static void prv_set_break(SportTrack *t, uint16_t i, bool on) {
  if (on) {
    t->breaks[i / 32] |= 1U << (i % 32);
  } else {
    t->breaks[i / 32] &= ~(1U << (i % 32));
  }
}

bool sport_track_is_break(const SportTrack *t, uint16_t i) {
  return i < t->count && (t->breaks[i / 32] & (1U << (i % 32))) != 0;
}

void sport_track_init(SportTrack *t, SportGeoPoint *points, uint32_t *breaks, uint16_t capacity,
                      uint32_t tolerance) {
  *t = (SportTrack){
    .points = points,
    .breaks = breaks,
    .capacity = capacity,
    .tolerance = tolerance > 0 ? tolerance : 1,
  };
  sport_track_clear(t);
}

void sport_track_clear(SportTrack *t) {
  t->count = 0;
  t->gap = true;
  memset(t->breaks, 0, SPORT_TRACK_BREAK_WORDS(t->capacity) * sizeof(uint32_t));
}

void sport_track_break(SportTrack *t) {
  t->gap = true;
}

// Drop points within the tolerance of their neighbours' line, never two neighbours in one pass,
// never a segment's first or last point.
static uint16_t prv_thin_pass(SportTrack *t) {
  const uint64_t tol2 = (uint64_t)t->tolerance * t->tolerance;
  uint16_t out = 0;
  bool dropped_last = false;

  for (uint16_t i = 0; i < t->count; i++) {
    const bool first = sport_track_is_break(t, i);
    const bool last = (i + 1 == t->count) || sport_track_is_break(t, i + 1);
    bool drop = false;

    if (!first && !last && !dropped_last && out > 0) {
      drop = sport_geo_seg_dist2(t->points[i], t->points[out - 1], t->points[i + 1], NULL) <= tol2;
    }
    if (drop) {
      dropped_last = true;
      continue;
    }
    dropped_last = false;
    t->points[out] = t->points[i];
    prv_set_break(t, out, first);
    out++;
  }
  for (uint16_t i = out; i < t->count; i++) {
    prv_set_break(t, i, false);
  }

  const uint16_t removed = t->count - out;
  t->count = out;
  return removed;
}

static void prv_thin(SportTrack *t) {
  const uint16_t target = t->capacity - t->capacity / 4;

  while (t->count > target) {
    t->tolerance *= 2;
    t->thinned++;
    // Passes at this tolerance until nothing more goes
    while (t->count > target && prv_thin_pass(t) > 0) {
    }
    if (t->tolerance > SPORT_GEO_WORLD / 4) {
      break;
    }
  }
  // Still full (every point a segment's end): keep the newest half
  if (t->count >= t->capacity) {
    const uint16_t drop = t->count / 2;
    memmove(t->points, &t->points[drop], (t->count - drop) * sizeof(t->points[0]));
    for (uint16_t i = 0; i < t->count - drop; i++) {
      prv_set_break(t, i, sport_track_is_break(t, i + drop) || i == 0);
    }
    for (uint16_t i = t->count - drop; i < t->count; i++) {
      prv_set_break(t, i, false);
    }
    t->count -= drop;
  }
}

bool sport_track_add(SportTrack *t, SportGeoPoint p) {
  if (t->count > 0 && !t->gap && sport_geo_dist(t->points[t->count - 1], p) < t->tolerance) {
    return false;
  }
  if (t->count >= t->capacity) {
    prv_thin(t);
  }

  t->points[t->count] = p;
  prv_set_break(t, t->count, t->gap || t->count == 0);
  t->count++;
  t->gap = false;

  if (t->count >= t->capacity) {
    prv_thin(t);
  }
  return true;
}
