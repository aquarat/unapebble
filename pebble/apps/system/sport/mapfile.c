/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "mapfile.h"

#include <errno.h>
#include <string.h>

// Points a line or a ring has at most, in a sane file.
#define MAX_FEATURE_POINTS 65535U

static uint32_t prv_le32(const uint8_t *p) {
  return (uint32_t)p[0] | ((uint32_t)p[1] << 8) | ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint16_t prv_le16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}

int sport_map_load(SportMapInfo *info, SportMapReadFn read, void *ctx) {
  uint8_t buf[MAPS_UMAP_HEADER_SIZE + MAPS_UMAP_MAX_LEVELS * MAPS_UMAP_LEVEL_SIZE];
  MapsUmapHeader hdr;
  int ret;

  ret = read(ctx, 0, buf, MAPS_UMAP_HEADER_SIZE);
  if (ret < 0) {
    return ret;
  }
  memcpy(&hdr, buf, sizeof(hdr));
  if (memcmp(hdr.magic, MAPS_UMAP_MAGIC, 4) != 0 || hdr.version != MAPS_UMAP_VERSION ||
      hdr.header_size != MAPS_UMAP_HEADER_SIZE || hdr.num_levels == 0 ||
      hdr.num_levels > MAPS_UMAP_MAX_LEVELS) {
    return -EINVAL;
  }
  const size_t table = (size_t)hdr.num_levels * MAPS_UMAP_LEVEL_SIZE;
  if (MAPS_UMAP_HEADER_SIZE + table > hdr.file_size) {
    return -EINVAL;
  }
  ret = read(ctx, MAPS_UMAP_HEADER_SIZE, &buf[MAPS_UMAP_HEADER_SIZE], table);
  if (ret < 0) {
    return ret;
  }

  *info = (SportMapInfo){
    .file_size = hdr.file_size,
    .crc32 = hdr.crc32,
    .flags = hdr.flags,
    .num_levels = hdr.num_levels,
    .min_lat_e7 = hdr.min_lat_e7,
    .min_lon_e7 = hdr.min_lon_e7,
    .max_lat_e7 = hdr.max_lat_e7,
    .max_lon_e7 = hdr.max_lon_e7,
  };
  memcpy(info->name, hdr.name, MAPS_NAME_LEN);

  for (uint8_t i = 0; i < hdr.num_levels; i++) {
    const uint8_t *p = &buf[MAPS_UMAP_HEADER_SIZE + i * MAPS_UMAP_LEVEL_SIZE];
    SportMapLevel *l = &info->levels[i];
    *l = (SportMapLevel){
      .zoom = p[0],
      .extent_bits = p[1],
      .x0 = prv_le16(&p[4]),
      .y0 = prv_le16(&p[6]),
      .cols = prv_le16(&p[8]),
      .rows = prv_le16(&p[10]),
      .index_offset = prv_le32(&p[12]),
    };
    const uint64_t index_end =
        (uint64_t)l->index_offset + ((uint64_t)l->cols * l->rows + 1) * sizeof(uint32_t);
    if (l->zoom > 20 || l->extent_bits < 4 || l->zoom + l->extent_bits > 28 || l->cols == 0 ||
        l->rows == 0 || (uint32_t)l->x0 + l->cols > (1U << l->zoom) ||
        (uint32_t)l->y0 + l->rows > (1U << l->zoom) || index_end > hdr.file_size) {
      return -EINVAL;
    }
  }

  return 0;
}

int sport_map_tile_range(const SportMapInfo *info, uint8_t level, int32_t col, int32_t row,
                         uint32_t *offset, uint32_t *len, SportMapReadFn read, void *ctx) {
  uint8_t buf[8];
  int ret;

  *len = 0;
  if (level >= info->num_levels) {
    return -ENOENT;
  }
  const SportMapLevel *l = &info->levels[level];
  if (col < 0 || row < 0 || col >= l->cols || row >= l->rows) {
    return -ENOENT;
  }

  const uint32_t i = (uint32_t)row * l->cols + (uint32_t)col;
  ret = read(ctx, l->index_offset + i * 4U, buf, sizeof(buf));
  if (ret < 0) {
    return ret;
  }

  const uint32_t a = prv_le32(buf);
  const uint32_t b = prv_le32(&buf[4]);
  if (b < a || b > info->file_size) {
    return -EINVAL;
  }
  *offset = a;
  *len = b - a;

  return 0;
}

static bool prv_varint(SportMapReader *r, uint32_t *out) {
  uint32_t v = 0;

  for (unsigned shift = 0; shift < 35; shift += 7) {
    if (r->p >= r->end) {
      r->error = true;
      return false;
    }
    const uint8_t b = *r->p++;
    v |= (uint32_t)(b & 0x7f) << shift;
    if ((b & 0x80) == 0) {
      *out = v;
      return true;
    }
  }
  r->error = true;
  return false;
}

static bool prv_point(SportMapReader *r, SportMapXY *out) {
  uint32_t zx;
  uint32_t zy;

  if (!prv_varint(r, &zx) || !prv_varint(r, &zy)) {
    return false;
  }
  r->cx += (int32_t)(zx >> 1) ^ -(int32_t)(zx & 1);
  r->cy += (int32_t)(zy >> 1) ^ -(int32_t)(zy & 1);
  if (out != NULL) {
    *out = (SportMapXY){r->cx, r->cy};
  }
  return true;
}

bool sport_map_section(SportMapReader *r, const uint8_t *tile, size_t len, SportMapSection s) {
  SportMapReader hdr = {.p = tile, .end = tile + len};
  uint32_t poly_bytes;
  uint32_t line_bytes;

  *r = (SportMapReader){.error = true};
  if (!prv_varint(&hdr, &poly_bytes) || !prv_varint(&hdr, &line_bytes)) {
    return false;
  }
  const uint8_t *start = hdr.p;
  const size_t body = (size_t)(hdr.end - start);
  if ((uint64_t)poly_bytes + line_bytes > body) {
    return false;
  }

  switch (s) {
    case SportMapSection_Polygons:
      *r = (SportMapReader){.p = start, .end = start + poly_bytes};
      break;
    case SportMapSection_Lines:
      *r = (SportMapReader){.p = start + poly_bytes, .end = start + poly_bytes + line_bytes};
      break;
    default:
      *r = (SportMapReader){.p = start + poly_bytes + line_bytes, .end = hdr.end};
      break;
  }
  // An empty section may leave out its count
  if (r->p == r->end) {
    r->left = 0;
    return true;
  }
  return prv_varint(r, &r->left);
}

// Read @p n points, keeping those that fit.
static bool prv_points(SportMapReader *r, SportMapFeature *f, SportMapXY *pts, uint16_t max_pts,
                       uint32_t n, uint16_t *kept) {
  *kept = 0;
  for (uint32_t i = 0; i < n; i++) {
    SportMapXY xy;
    if (!prv_point(r, &xy)) {
      return false;
    }
    if (f->num_points < max_pts) {
      pts[f->num_points++] = xy;
      (*kept)++;
    } else {
      f->truncated = true;
    }
  }
  return true;
}

int sport_map_next(SportMapReader *r, SportMapFeature *f, SportMapXY *pts, uint16_t max_pts) {
  uint32_t n;
  uint16_t kept;

  if (r->error) {
    return -EINVAL;
  }
  if (r->left == 0) {
    return 0;
  }
  if (r->p >= r->end) {
    r->error = true;
    return -EINVAL;
  }

  const uint8_t head = *r->p++;
  *f = (SportMapFeature){.cls = MAPS_HEAD_CLASS(head), .geom = MAPS_HEAD_GEOM(head)};
  r->left--;

  switch (f->geom) {
    case MapsGeom_Point:
      if (!prv_points(r, f, pts, max_pts, 1, &kept)) {
        return -EINVAL;
      }
      break;
    case MapsGeom_Line:
      if (!prv_varint(r, &n) || n < 2 || n > MAX_FEATURE_POINTS ||
          !prv_points(r, f, pts, max_pts, n, &kept)) {
        r->error = true;
        return -EINVAL;
      }
      f->num_rings = 1;
      f->ring_len[0] = kept;
      break;
    case MapsGeom_Polygon: {
      uint32_t rings;
      if (!prv_varint(r, &rings) || rings == 0 || rings > MAX_FEATURE_POINTS) {
        r->error = true;
        return -EINVAL;
      }
      for (uint32_t i = 0; i < rings; i++) {
        if (!prv_varint(r, &n) || n < 3 || n > MAX_FEATURE_POINTS) {
          r->error = true;
          return -EINVAL;
        }
        if (f->num_rings < SPORT_MAP_MAX_RINGS && f->num_points + n <= max_pts) {
          if (!prv_points(r, f, pts, max_pts, n, &kept)) {
            return -EINVAL;
          }
          f->ring_len[f->num_rings++] = kept;
        } else {
          // Skip the ring whole: a part of a ring is no ring
          f->truncated = true;
          for (uint32_t j = 0; j < n; j++) {
            if (!prv_point(r, NULL)) {
              return -EINVAL;
            }
          }
        }
      }
      break;
    }
    default:
      r->error = true;
      return -EINVAL;
  }

  if ((head & MAPS_HEAD_NAME) != 0) {
    if (!prv_varint(r, &n) || n > MAPS_MAX_NAME || (size_t)(r->end - r->p) < n) {
      r->error = true;
      return -EINVAL;
    }
    f->name = (const char *)r->p;
    f->name_len = (uint8_t)n;
    r->p += n;
  }

  return 1;
}
