/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/services/maps.h>

//! Reading a map file (UMAP, docs/boards/unawatch/maps-format.md): its header and levels, where a
//! tile is, and the features of a tile. Pure: the bytes come through a read function.

//! Read @p len bytes at @p offset into @p buf. Returns 0, or a negative errno.
typedef int (*SportMapReadFn)(void *ctx, uint32_t offset, void *buf, size_t len);

typedef struct SportMapLevel {
  uint8_t zoom;
  uint8_t extent_bits;
  uint16_t x0;
  uint16_t y0;
  uint16_t cols;
  uint16_t rows;
  uint32_t index_offset;
} SportMapLevel;

typedef struct SportMapInfo {
  uint32_t file_size;
  uint32_t crc32;
  uint8_t flags;
  uint8_t num_levels;
  int32_t min_lat_e7, min_lon_e7, max_lat_e7, max_lon_e7;
  char name[MAPS_NAME_LEN + 1];
  SportMapLevel levels[MAPS_UMAP_MAX_LEVELS];
} SportMapInfo;

//! Read and check the header and the level table.
//! @return 0, or -EINVAL for a file that is not a map this reads, or the read's errno.
int sport_map_load(SportMapInfo *info, SportMapReadFn read, void *ctx);

//! Where tile (@p col, @p row) of level @p level is: @p len 0 for an empty tile.
//! @return 0, -ENOENT outside the level, -EINVAL for a damaged index, or the read's errno.
int sport_map_tile_range(const SportMapInfo *info, uint8_t level, int32_t col, int32_t row,
                         uint32_t *offset, uint32_t *len, SportMapReadFn read, void *ctx);

//! A point of a feature, in the tile's coordinates.
typedef struct SportMapXY {
  int32_t x;
  int32_t y;
} SportMapXY;

typedef enum SportMapSection {
  SportMapSection_Polygons,
  SportMapSection_Lines,
  SportMapSection_Points,
  SportMapSectionCount,
} SportMapSection;

//! Rings a polygon keeps; more are read and left out.
#define SPORT_MAP_MAX_RINGS 16

typedef struct SportMapFeature {
  uint8_t cls;
  uint8_t geom;
  //! Points read into the caller's buffer; a polygon's rings one after the other.
  uint16_t num_points;
  uint8_t num_rings;
  //! Points of each ring.
  uint16_t ring_len[SPORT_MAP_MAX_RINGS];
  //! More points or rings than the buffers took: what is there is a part.
  bool truncated;
  const char *name;
  uint8_t name_len;
} SportMapFeature;

typedef struct SportMapReader {
  const uint8_t *p;
  const uint8_t *end;
  uint32_t left;
  int32_t cx;
  int32_t cy;
  bool error;
} SportMapReader;

//! Start reading a section of a tile's bytes. Returns false for a damaged tile.
bool sport_map_section(SportMapReader *r, const uint8_t *tile, size_t len, SportMapSection s);

//! The next feature of the section, its points in @p pts, at most @p max_pts.
//! @return 1 for a feature, 0 at the end, -EINVAL for damaged bytes.
int sport_map_next(SportMapReader *r, SportMapFeature *f, SportMapXY *pts, uint16_t max_pts);
