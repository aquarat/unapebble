/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

//! Web Mercator positions for the map screen: the world is a square of 2^28 units a side, x
//! eastwards from 180° W, y southwards from 85.0511° N, as OpenStreetMap's tiles
//! (docs/boards/unawatch/maps-format.md). About 15 cm a unit at the equator.

#define SPORT_GEO_WORLD_BITS 28
#define SPORT_GEO_WORLD      (1 << SPORT_GEO_WORLD_BITS)

typedef struct SportGeoPoint {
  int32_t x;
  int32_t y;
} SportGeoPoint;

//! Project a position, in 1e-7 degrees.
SportGeoPoint sport_geo_project(int32_t lat_e7, int32_t lon_e7);

//! Latitude of a world y, in 1e-7 degrees.
int32_t sport_geo_lat_e7(int32_t y);

//! Metres a world unit spans at a latitude, ×2^16.
uint32_t sport_geo_m_per_unit_q16(int32_t lat_e7);

//! Distance in metres of a world distance, at the scale sport_geo_m_per_unit_q16() gave.
uint32_t sport_geo_units_to_m(uint32_t units, uint32_t m_per_unit_q16);

//! World units in @p m metres, at that scale.
uint32_t sport_geo_m_to_units(uint32_t m, uint32_t m_per_unit_q16);

//! Distance between two world points, in world units, saturating.
uint32_t sport_geo_dist(SportGeoPoint a, SportGeoPoint b);

//! Squared distance of @p p from segment [a, b], in world units², and where along the segment
//! the nearest point lies, 0 to 65536.
uint64_t sport_geo_seg_dist2(SportGeoPoint p, SportGeoPoint a, SportGeoPoint b, uint32_t *t_q16);
