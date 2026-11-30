/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "geo.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//! The breadcrumb: the track so far, decimated to fit a fixed buffer, so that a long ride fits.
//! A point is kept only once it is @ref tolerance from the last; when the buffer fills, the
//! tolerance doubles and the points that lie within it of the line through their neighbours go,
//! until a quarter of the buffer is free. The shape stays within the tolerance of the track.

typedef struct SportTrack {
  SportGeoPoint *points;
  uint16_t capacity;
  uint16_t count;
  //! World units.
  uint32_t tolerance;
  //! Times the buffer was thinned.
  uint16_t thinned;
  //! A gap (no fix, a pause) before the next point: it starts a new segment.
  bool gap;
  //! Points that start a segment, a bit each; same capacity.
  uint32_t *breaks;
} SportTrack;

//! Words of the breaks bitmap for @p capacity points.
#define SPORT_TRACK_BREAK_WORDS(capacity) (((capacity) + 31) / 32)

//! Set up on caller-owned buffers of @p capacity points (at least 8).
void sport_track_init(SportTrack *track, SportGeoPoint *points, uint32_t *breaks, uint16_t capacity,
                      uint32_t tolerance);

void sport_track_clear(SportTrack *track);

//! Add a position. Returns true if it was kept.
bool sport_track_add(SportTrack *track, SportGeoPoint p);

//! The next point starts a new segment: the track is not drawn across a gap.
void sport_track_break(SportTrack *track);

//! Whether point @p i starts a segment.
bool sport_track_is_break(const SportTrack *track, uint16_t i);
