/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "geo.h"
#include "mapfile.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//! The map screen's maths, apart from the graphics: the view, which level and tiles it shows,
//! tile coordinates to the screen, clipping lines, filling polygons, the scale bar.

//! Scales the map screen steps through, metres a pixel.
#define SPORT_MAP_NUM_SCALES 7
extern const uint16_t g_sport_map_scales_m[SPORT_MAP_NUM_SCALES];
//! Scale a map screen starts at, an index of the above.
#define SPORT_MAP_DEFAULT_SCALE 2

typedef struct SportMapView {
  //! World point at the screen's centre.
  SportGeoPoint centre;
  //! Screen size and centre, pixels.
  int16_t w;
  int16_t h;
  int16_t cx;
  int16_t cy;
  //! World units a pixel.
  uint32_t upp;
  //! Metres a pixel.
  uint16_t m_per_px;
} SportMapView;

//! A view of @p w × @p h pixels centred on @p centre, at @p m_per_px at that latitude.
void sport_map_view_init(SportMapView *v, SportGeoPoint centre, int16_t w, int16_t h,
                         uint16_t m_per_px);

//! A world point on the screen, saturated to ±16000.
void sport_map_view_point(const SportMapView *v, SportGeoPoint p, int16_t *x, int16_t *y);

//! The level to draw at the view's scale: the most detailed whose tiles are at least 128 pixels
//! wide, else the least detailed.
uint8_t sport_map_pick_level(const SportMapInfo *info, const SportMapView *v);

//! Tiles of a level the view covers, as the level's columns and rows, clamped to the level.
//! Returns false if it covers none.
bool sport_map_view_tiles(const SportMapInfo *info, uint8_t level, const SportMapView *v,
                          int32_t *col0, int32_t *row0, int32_t *col1, int32_t *row1);

//! Converts a tile's coordinates to the screen.
typedef struct SportMapTileXform {
  //! Screen position of the tile's (0, 0), ×256.
  int64_t ox_q8;
  int64_t oy_q8;
  //! Pixels a tile unit, ×2^16.
  int64_t scale_q16;
} SportMapTileXform;

void sport_map_tile_xform(SportMapTileXform *t, const SportMapInfo *info, uint8_t level,
                          int32_t col, int32_t row, const SportMapView *v);

void sport_map_xform_point(const SportMapTileXform *t, SportMapXY in, int16_t *x, int16_t *y);

//! Clip segment (x0, y0)-(x1, y1) to [xmin, xmax] × [ymin, ymax]. Returns false if nothing is
//! left.
bool sport_map_clip_segment(int32_t *x0, int32_t *y0, int32_t *x1, int32_t *y1, int32_t xmin,
                            int32_t ymin, int32_t xmax, int32_t ymax);

//! Called for each span [x0, x1] of row y.
typedef void (*SportMapSpanFn)(void *ctx, int16_t y, int16_t x0, int16_t x1);

//! Fill rings of screen points, even-odd, within rows [0, h) and columns [0, w): the pixels
//! whose centres are inside.
void sport_map_fill(const int16_t *xs, const int16_t *ys, const uint16_t *ring_len,
                    uint8_t num_rings, int16_t w, int16_t h, SportMapSpanFn fn, void *ctx);

//! The longest round distance under @p max_px pixels at @p m_per_px, in metres or, with
//! @p miles, in feet below a tenth of a mile and in miles above. Writes the bar's pixels and its
//! label.
void sport_map_scale_bar(uint16_t m_per_px, int16_t max_px, bool miles, int16_t *px, char *label,
                         size_t label_len);
