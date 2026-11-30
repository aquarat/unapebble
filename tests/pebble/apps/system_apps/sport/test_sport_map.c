/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "apps/system/sport/geo.h"
#include "apps/system/sport/mapdraw.h"
#include "apps/system/sport/mapfile.h"
#include "apps/system/sport/route.h"
#include "apps/system/sport/track.h"
#include "clar.h"

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pbl/crc/crc.h>

////////////////////////////////////////////////////////////////////////////////////////////////////
// Helpers

static int64_t prv_abs64(int64_t v) {
  return v < 0 ? -v : v;
}

typedef struct Buf {
  uint8_t data[8192];
  size_t len;
} Buf;

static void prv_u8(Buf *b, uint8_t v) {
  b->data[b->len++] = v;
}

static void prv_u16(Buf *b, uint16_t v) {
  prv_u8(b, v & 0xff);
  prv_u8(b, v >> 8);
}

static void prv_u32(Buf *b, uint32_t v) {
  prv_u16(b, v & 0xffff);
  prv_u16(b, v >> 16);
}

static void prv_varint(Buf *b, uint32_t v) {
  while (v >= 0x80) {
    prv_u8(b, (uint8_t)(v | 0x80));
    v >>= 7;
  }
  prv_u8(b, (uint8_t)v);
}

static void prv_zz(Buf *b, int32_t v) {
  prv_varint(b, ((uint32_t)v << 1) ^ (uint32_t)(v >> 31));
}

static void prv_put32(uint8_t *p, uint32_t v) {
  p[0] = v & 0xff;
  p[1] = (v >> 8) & 0xff;
  p[2] = (v >> 16) & 0xff;
  p[3] = v >> 24;
}

// A route file of @p n points
static size_t prv_route_file(uint8_t *out, const int32_t (*pts)[2], uint32_t n, uint32_t len_dm) {
  Buf b = {};
  prv_u8(&b, 'U');
  prv_u8(&b, 'R');
  prv_u8(&b, 'T');
  prv_u8(&b, 'E');
  prv_u16(&b, 1);
  prv_u16(&b, 48);
  prv_u32(&b, 48 + 8 * n);
  prv_u32(&b, 0);
  prv_u32(&b, n);
  prv_u32(&b, len_dm);
  const char name[24] = "Test loop";
  for (int i = 0; i < 24; i++) {
    prv_u8(&b, (uint8_t)name[i]);
  }
  for (uint32_t i = 0; i < n; i++) {
    prv_u32(&b, (uint32_t)pts[i][0]);
    prv_u32(&b, (uint32_t)pts[i][1]);
  }
  prv_put32(&b.data[12], pbl_crc32(0, &b.data[16], b.len - 16));
  memcpy(out, b.data, b.len);
  return b.len;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Projection

void test_sport_map__project(void) {
  SportGeoPoint p = sport_geo_project(0, 0);
  cl_assert_equal_i(p.x, SPORT_GEO_WORLD / 2);
  cl_assert_equal_i(p.y, SPORT_GEO_WORLD / 2);

  // Zurich, against a double-precision reference
  p = sport_geo_project(473769000, 85417000);
  cl_assert(prv_abs64((int64_t)p.x - 140586881) <= 1);
  cl_assert(prv_abs64((int64_t)p.y - 94002247) <= 1);

  // And back
  cl_assert(prv_abs64((int64_t)sport_geo_lat_e7(p.y) - 473769000) <= 20);

  cl_assert_equal_i(sport_geo_m_per_unit_q16(0), 9784);
  cl_assert(prv_abs64((int64_t)sport_geo_m_per_unit_q16(473769000) - 6625) <= 1);
  cl_assert_equal_i(sport_geo_units_to_m(sport_geo_m_to_units(1000, 6625), 6625), 1000);
}

void test_sport_map__segment_distance(void) {
  uint32_t t;
  const SportGeoPoint a = {0, 0};
  const SportGeoPoint b = {1000, 0};

  cl_assert_equal_i(sport_geo_seg_dist2((SportGeoPoint){500, 30}, a, b, &t), 900);
  cl_assert_equal_i(t, 32768);
  cl_assert_equal_i(sport_geo_seg_dist2((SportGeoPoint){-40, 30}, a, b, &t), 2500);
  cl_assert_equal_i(t, 0);
  cl_assert_equal_i(sport_geo_seg_dist2((SportGeoPoint){1003, 4}, a, b, &t), 25);
  cl_assert_equal_i(t, 65536);
  cl_assert_equal_i(sport_geo_dist(a, (SportGeoPoint){3, 4}), 5);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Breadcrumb

#define CAP 64
static SportGeoPoint s_pts[CAP];
static uint32_t s_breaks[SPORT_TRACK_BREAK_WORDS(CAP)];

void test_sport_map__track_keeps_spacing(void) {
  SportTrack t;

  sport_track_init(&t, s_pts, s_breaks, CAP, 10);
  cl_assert(sport_track_add(&t, (SportGeoPoint){0, 0}));
  cl_assert(!sport_track_add(&t, (SportGeoPoint){5, 5}));
  cl_assert(sport_track_add(&t, (SportGeoPoint){10, 0}));
  cl_assert_equal_i(t.count, 2);
  cl_assert(sport_track_is_break(&t, 0));
  cl_assert(!sport_track_is_break(&t, 1));

  // A gap starts a segment, even close by
  sport_track_break(&t);
  cl_assert(sport_track_add(&t, (SportGeoPoint){12, 0}));
  cl_assert(sport_track_is_break(&t, 2));
}

void test_sport_map__track_long_line_fits(void) {
  SportTrack t;

  sport_track_init(&t, s_pts, s_breaks, CAP, 10);
  for (int i = 0; i < 5000; i++) {
    sport_track_add(&t, (SportGeoPoint){i * 20, 1000});
  }
  cl_assert(t.count < CAP);
  cl_assert(t.count >= 2);
  cl_assert(t.thinned > 0);
  // The start stays, the end is within the tolerance of the last position
  cl_assert_equal_i(t.points[0].x, 0);
  cl_assert(4999 * 20 - t.points[t.count - 1].x < (int32_t)t.tolerance);
}

void test_sport_map__track_shape_within_tolerance(void) {
  SportTrack t;
  static SportGeoPoint all[3000];
  int n = 0;

  // A wavy path, much longer than the buffer
  sport_track_init(&t, s_pts, s_breaks, CAP, 10);
  for (int i = 0; i < 3000; i++) {
    const int32_t x = i * 30;
    const int32_t y = (int32_t)(4000.0 * __builtin_sin(i / 200.0));
    all[n++] = (SportGeoPoint){x, y};
    sport_track_add(&t, all[n - 1]);
  }
  cl_assert(t.count <= CAP);

  // Every original point lies within twice the final tolerance of the kept polyline (each
  // thinning round adds at most its own tolerance)
  const uint64_t lim = 2ULL * t.tolerance * 2ULL * t.tolerance;
  for (int i = 0; i < n; i++) {
    uint64_t best = UINT64_MAX;
    for (uint16_t j = 0; j + 1 < t.count; j++) {
      const uint64_t d = sport_geo_seg_dist2(all[i], t.points[j], t.points[j + 1], NULL);
      best = d < best ? d : best;
    }
    cl_assert(best <= lim);
  }
}

void test_sport_map__track_keeps_breaks(void) {
  SportTrack t;

  sport_track_init(&t, s_pts, s_breaks, CAP, 10);
  for (int seg = 0; seg < 4; seg++) {
    sport_track_break(&t);
    for (int i = 0; i < 300; i++) {
      sport_track_add(&t, (SportGeoPoint){i * 20, seg * 100000});
    }
  }
  // Four segments survive the thinning, each starting with a break at its first point
  int breaks = 0;
  for (uint16_t i = 0; i < t.count; i++) {
    if (sport_track_is_break(&t, i)) {
      breaks++;
      cl_assert_equal_i(t.points[i].x, 0);
    }
  }
  cl_assert_equal_i(breaks, 4);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Route

// A square of about 1 km a side near Zurich, back to the start.
static const int32_t s_square[][2] = {
  {473700000, 85400000}, {473700000, 85532000}, {473790000, 85532000},
  {473790000, 85400000}, {473700000, 85400000},
};

static SportGeoPoint s_rpts[MAPS_URTE_MAX_POINTS];
static uint32_t s_ralong[MAPS_URTE_MAX_POINTS];
static uint8_t s_file[48 + 8 * MAPS_URTE_MAX_POINTS];

static void prv_square(SportRoute *r) {
  const size_t len = prv_route_file(s_file, s_square, 5, 0);
  *r = (SportRoute){.points = s_rpts, .along_dm = s_ralong};
  cl_assert_equal_i(sport_route_parse(r, s_file, len, MAPS_URTE_MAX_POINTS), 0);
}

// A position @p east_m and @p north_m from a corner of the square.
static SportGeoPoint prv_at(int corner, int32_t east_m, int32_t north_m) {
  // 1e-7 degree: 1.11 cm north, 0.753 cm east at 47.37°
  return sport_geo_project(s_square[corner][0] + (int32_t)(north_m * 1e7 / 111195.0),
                           s_square[corner][1] + (int32_t)(east_m * 1e7 / 75330.0));
}

void test_sport_map__route_parse(void) {
  SportRoute r;
  prv_square(&r);

  cl_assert_equal_i(r.count, 5);
  cl_assert_equal_s(r.name, "Test loop");
  // 994 m east, 1001 m north, twice
  const uint32_t len_m = sport_route_length_dm(&r) / 10;
  cl_assert(len_m > 3960 && len_m < 4030);

  // Damaged, too long, not a route
  s_file[60] ^= 1;
  cl_assert_equal_i(sport_route_parse(&r, s_file, 48 + 40, MAPS_URTE_MAX_POINTS), -EBADMSG);
  s_file[60] ^= 1;
  cl_assert_equal_i(sport_route_parse(&r, s_file, 48 + 40, 4), -EFBIG);
  s_file[0] = 'X';
  cl_assert_equal_i(sport_route_parse(&r, s_file, 48 + 40, MAPS_URTE_MAX_POINTS), -EINVAL);
}

void test_sport_map__route_follow(void) {
  SportRoute r;
  SportRouteFollow f;
  prv_square(&r);
  sport_route_follow_init(&f);

  // At the start of the loop, not its end, though they are the same place
  cl_assert_equal_i(sport_route_follow(&f, &r, prv_at(0, 0, 0)), SportRouteEvent_None);
  cl_assert(f.matched);
  cl_assert_equal_i(f.segment, 0);
  cl_assert(f.to_go_dm > 39000);

  // Along the first side, 500 m in, a few metres off
  sport_route_follow(&f, &r, prv_at(0, 500, 4));
  cl_assert_equal_i(f.segment, 0);
  cl_assert(f.along_dm > 4900 && f.along_dm < 5100);
  cl_assert(f.off_m <= 5);
  const uint32_t to_go = f.to_go_dm;

  // Round the corner and up the second side
  sport_route_follow(&f, &r, prv_at(1, 0, 300));
  cl_assert_equal_i(f.segment, 1);
  cl_assert(f.to_go_dm < to_go);

  // Nearly home: the last side, not the first, which it also nears
  sport_route_follow(&f, &r, prv_at(3, 0, -500));
  sport_route_follow(&f, &r, prv_at(0, 0, 30));
  cl_assert_equal_i(f.segment, 3);
  cl_assert(f.to_go_dm < 400);
}

void test_sport_map__route_off_course_hysteresis(void) {
  SportRoute r;
  SportRouteFollow f;
  prv_square(&r);
  sport_route_follow_init(&f);

  sport_route_follow(&f, &r, prv_at(0, 300, 0));
  // 40 m off: between the thresholds, nothing
  for (int i = 0; i < 20; i++) {
    cl_assert_equal_i(sport_route_follow(&f, &r, prv_at(0, 300, 40)), SportRouteEvent_None);
  }
  cl_assert(!f.off_course);

  // 70 m off: off course after SPORT_ROUTE_OFF_S seconds, once
  int events = 0;
  for (int i = 0; i < SPORT_ROUTE_OFF_S + 5; i++) {
    const SportRouteEvent e = sport_route_follow(&f, &r, prv_at(0, 310, -70));
    if (e == SportRouteEvent_OffCourse) {
      events++;
      cl_assert_equal_i(i, SPORT_ROUTE_OFF_S - 1);
    }
  }
  cl_assert_equal_i(events, 1);
  cl_assert(f.off_course);

  // Back to 40 m: still off course (hysteresis)
  for (int i = 0; i < 10; i++) {
    cl_assert_equal_i(sport_route_follow(&f, &r, prv_at(0, 320, -40)), SportRouteEvent_None);
  }
  // A blip back on, then off again: no event
  sport_route_follow(&f, &r, prv_at(0, 330, -5));
  sport_route_follow(&f, &r, prv_at(0, 330, -60));
  cl_assert(f.off_course);

  // Back on course for SPORT_ROUTE_ON_S seconds
  events = 0;
  for (int i = 0; i < SPORT_ROUTE_ON_S + 3; i++) {
    if (sport_route_follow(&f, &r, prv_at(0, 340 + i, -10)) == SportRouteEvent_OnCourse) {
      events++;
      cl_assert_equal_i(i, SPORT_ROUTE_ON_S - 1);
    }
  }
  cl_assert_equal_i(events, 1);
  cl_assert(!f.off_course);
}

void test_sport_map__route_reacquire(void) {
  SportRoute r;
  SportRouteFollow f;
  prv_square(&r);
  sport_route_follow_init(&f);

  // A shortcut across the middle to the third side: found by the search of the whole route
  sport_route_follow(&f, &r, prv_at(0, 100, 0));
  sport_route_follow(&f, &r, prv_at(2, -500, -3));
  cl_assert_equal_i(f.segment, 2);
  cl_assert(f.off_m < 10);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Map file

typedef struct Mem {
  const uint8_t *data;
  size_t len;
} Mem;

static int prv_mem_read(void *ctx, uint32_t offset, void *buf, size_t len) {
  const Mem *m = ctx;
  if ((size_t)offset + len > m->len) {
    return -EIO;
  }
  memcpy(buf, &m->data[offset], len);
  return 0;
}

// A one-level map of 2 × 1 tiles, the second empty.
static size_t prv_small_map(uint8_t *out) {
  Buf tile = {};
  Buf poly = {};
  Buf line = {};
  Buf pts = {};

  // A square with a square hole
  prv_varint(&poly, 1);
  prv_u8(&poly, MapsClass_Water | (MapsGeom_Polygon << 5));
  prv_varint(&poly, 2);
  prv_varint(&poly, 4);
  prv_zz(&poly, 0), prv_zz(&poly, 0);
  prv_zz(&poly, 100), prv_zz(&poly, 0);
  prv_zz(&poly, 0), prv_zz(&poly, 100);
  prv_zz(&poly, -100), prv_zz(&poly, 0);
  prv_varint(&poly, 4);
  prv_zz(&poly, 25), prv_zz(&poly, -75);
  prv_zz(&poly, 50), prv_zz(&poly, 0);
  prv_zz(&poly, 0), prv_zz(&poly, 50);
  prv_zz(&poly, -50), prv_zz(&poly, 0);
  // Two lines, the second starting outside the tile
  prv_varint(&line, 2);
  prv_u8(&line, MapsClass_Path | (MapsGeom_Line << 5));
  prv_varint(&line, 3);
  prv_zz(&line, 10), prv_zz(&line, 10);
  prv_zz(&line, 500), prv_zz(&line, 0);
  prv_zz(&line, 0), prv_zz(&line, 500);
  prv_u8(&line, MapsClass_Primary | (MapsGeom_Line << 5));
  prv_varint(&line, 2);
  prv_zz(&line, -530), prv_zz(&line, -520);
  prv_zz(&line, 1100), prv_zz(&line, 0);
  // A named place
  prv_varint(&pts, 1);
  prv_u8(&pts, MapsClass_City | (MapsGeom_Point << 5) | MAPS_HEAD_NAME);
  prv_zz(&pts, 512), prv_zz(&pts, 512);
  prv_varint(&pts, 7);
  memcpy(&pts.data[pts.len], "Z\xc3\xbcrich", 7);
  pts.len += 7;

  prv_varint(&tile, (uint32_t)poly.len);
  prv_varint(&tile, (uint32_t)line.len);
  memcpy(&tile.data[tile.len], poly.data, poly.len);
  tile.len += poly.len;
  memcpy(&tile.data[tile.len], line.data, line.len);
  tile.len += line.len;
  memcpy(&tile.data[tile.len], pts.data, pts.len);
  tile.len += pts.len;

  Buf b = {};
  const char magic[] = "UMAP";
  for (int i = 0; i < 4; i++) {
    prv_u8(&b, (uint8_t)magic[i]);
  }
  prv_u16(&b, 1);
  prv_u16(&b, 64);
  const uint32_t index = 64 + 16;
  const uint32_t tiles = index + 3 * 4;
  const uint32_t size = tiles + (uint32_t)tile.len;
  prv_u32(&b, size);
  prv_u32(&b, 0);
  prv_u8(&b, 1);
  prv_u8(&b, MAPS_UMAP_F_NAMES);
  prv_u16(&b, 0);
  prv_u32(&b, 473000000);
  prv_u32(&b, 85000000);
  prv_u32(&b, 474000000);
  prv_u32(&b, 86000000);
  prv_u32(&b, 0);
  const char name[24] = "Small";
  for (int i = 0; i < 24; i++) {
    prv_u8(&b, (uint8_t)name[i]);
  }
  // Level: zoom 14, 1024 a side, tiles 8580-8581, 5737
  prv_u8(&b, 14);
  prv_u8(&b, 10);
  prv_u16(&b, 0);
  prv_u16(&b, 8580);
  prv_u16(&b, 5737);
  prv_u16(&b, 2);
  prv_u16(&b, 1);
  prv_u32(&b, index);
  prv_u32(&b, tiles);
  prv_u32(&b, size);
  prv_u32(&b, size);
  memcpy(&b.data[b.len], tile.data, tile.len);
  b.len += tile.len;
  prv_put32(&b.data[12], pbl_crc32(0, &b.data[16], b.len - 16));
  memcpy(out, b.data, b.len);
  return b.len;
}

void test_sport_map__map_decode(void) {
  static uint8_t file[4096];
  const Mem mem = {file, prv_small_map(file)};
  SportMapInfo info;
  uint32_t off;
  uint32_t len;
  SportMapReader rd;
  SportMapFeature f;
  SportMapXY pts[16];

  cl_assert_equal_i(sport_map_load(&info, prv_mem_read, (void *)&mem), 0);
  cl_assert_equal_s(info.name, "Small");
  cl_assert_equal_i(info.num_levels, 1);
  cl_assert_equal_i(info.levels[0].zoom, 14);
  cl_assert_equal_i(info.levels[0].cols, 2);

  cl_assert_equal_i(sport_map_tile_range(&info, 0, 1, 0, &off, &len, prv_mem_read, (void *)&mem),
                    0);
  cl_assert_equal_i(len, 0);
  cl_assert_equal_i(sport_map_tile_range(&info, 0, 2, 0, &off, &len, prv_mem_read, (void *)&mem),
                    -ENOENT);
  cl_assert_equal_i(sport_map_tile_range(&info, 0, 0, 0, &off, &len, prv_mem_read, (void *)&mem),
                    0);
  const uint8_t *tile = &file[off];

  cl_assert(sport_map_section(&rd, tile, len, SportMapSection_Polygons));
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), 1);
  cl_assert_equal_i(f.cls, MapsClass_Water);
  cl_assert_equal_i(f.geom, MapsGeom_Polygon);
  cl_assert_equal_i(f.num_rings, 2);
  cl_assert_equal_i(f.ring_len[1], 4);
  cl_assert_equal_i(pts[2].x, 100);
  cl_assert_equal_i(pts[2].y, 100);
  cl_assert_equal_i(pts[4].x, 25);
  cl_assert_equal_i(pts[4].y, 25);
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), 0);

  cl_assert(sport_map_section(&rd, tile, len, SportMapSection_Lines));
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), 1);
  cl_assert_equal_i(f.cls, MapsClass_Path);
  cl_assert_equal_i(f.num_points, 3);
  cl_assert_equal_i(pts[2].x, 510);
  cl_assert_equal_i(pts[2].y, 510);
  // The cursor carries over to the next feature
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), 1);
  cl_assert_equal_i(f.cls, MapsClass_Primary);
  cl_assert_equal_i(pts[0].x, -20);
  cl_assert_equal_i(pts[0].y, -10);
  cl_assert_equal_i(pts[1].x, 1080);

  cl_assert(sport_map_section(&rd, tile, len, SportMapSection_Points));
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), 1);
  cl_assert_equal_i(f.cls, MapsClass_City);
  cl_assert_equal_i(f.name_len, 7);
  cl_assert(memcmp(f.name, "Z\xc3\xbcrich", 7) == 0);
  cl_assert_equal_i(pts[0].x, 512);

  // Too few points for a feature: the rest is a part, the reader carries on
  cl_assert(sport_map_section(&rd, tile, len, SportMapSection_Lines));
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 2), 1);
  cl_assert(f.truncated);
  cl_assert_equal_i(f.num_points, 2);
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 2), 1);
  cl_assert_equal_i(pts[1].x, 1080);

  // Damaged bytes stop the section
  cl_assert(!sport_map_section(&rd, tile, 1, SportMapSection_Lines));
  cl_assert(sport_map_section(&rd, tile, len - 5, SportMapSection_Points));
  cl_assert_equal_i(sport_map_next(&rd, &f, pts, 16), -EINVAL);

  // Not a map
  file[0] = 'X';
  cl_assert_equal_i(sport_map_load(&info, prv_mem_read, (void *)&mem), -EINVAL);
}

// The TS encoder's fixture decodes to its own text dump (tools/una/maploader).
static char *prv_load(const char *name, size_t *len) {
  char path[512];
  snprintf(path, sizeof(path), "%s/maps/%s", CLAR_FIXTURE_PATH, name);
  FILE *fp = fopen(path, "rb");
  cl_assert_(fp != NULL, path);
  fseek(fp, 0, SEEK_END);
  *len = (size_t)ftell(fp);
  fseek(fp, 0, SEEK_SET);
  char *data = malloc(*len + 1);
  cl_assert_equal_i(fread(data, 1, *len, fp), *len);
  data[*len] = '\0';
  fclose(fp);
  return data;
}

static void prv_cat(char **out, size_t *len, size_t *cap, const char *s) {
  const size_t n = strlen(s);
  if (*len + n + 1 > *cap) {
    *cap = (*len + n + 1) * 2;
    *out = realloc(*out, *cap);
  }
  memcpy(&(*out)[*len], s, n + 1);
  *len += n;
}

static void prv_name(char *line, size_t sz, const SportMapFeature *f) {
  if (f->name != NULL) {
    const size_t n = strlen(line);
    snprintf(&line[n], sz - n, " name=%.*s", f->name_len, f->name);
  }
}

void test_sport_map__map_fixture(void) {
  size_t len;
  size_t expect_len;
  uint8_t *file = (uint8_t *)prv_load("small.umap", &len);
  char *expect = prv_load("small.umap.txt", &expect_len);
  const Mem mem = {file, len};
  SportMapInfo info;
  static SportMapXY pts[4096];
  char *out = NULL;
  size_t out_len = 0;
  size_t cap = 0;
  char line[1024];

  cl_assert_equal_i(sport_map_load(&info, prv_mem_read, (void *)&mem), 0);
  cl_assert_equal_i(info.file_size, len);
  cl_assert_equal_i(pbl_crc32(0, &file[16], len - 16), info.crc32);

  for (uint8_t l = 0; l < info.num_levels; l++) {
    const SportMapLevel *lv = &info.levels[l];
    snprintf(line, sizeof(line), "level %u z=%u e=%u x0=%u y0=%u cols=%u rows=%u\n", l, lv->zoom,
             lv->extent_bits, lv->x0, lv->y0, lv->cols, lv->rows);
    prv_cat(&out, &out_len, &cap, line);
  }
  for (uint8_t l = 0; l < info.num_levels; l++) {
    const SportMapLevel *lv = &info.levels[l];
    for (int32_t row = 0; row < lv->rows; row++) {
      for (int32_t col = 0; col < lv->cols; col++) {
        uint32_t off;
        uint32_t tlen;
        cl_assert_equal_i(
            sport_map_tile_range(&info, l, col, row, &off, &tlen, prv_mem_read, (void *)&mem), 0);
        if (tlen == 0) {
          continue;
        }
        snprintf(line, sizeof(line), "tile %u %d %d bytes=%u\n", l, (int)col, (int)row,
                 (unsigned)tlen);
        prv_cat(&out, &out_len, &cap, line);
        for (int s = 0; s < SportMapSectionCount; s++) {
          SportMapReader rd;
          SportMapFeature f;
          int ret;
          cl_assert(sport_map_section(&rd, &file[off], tlen, (SportMapSection)s));
          while ((ret = sport_map_next(&rd, &f, pts, 4096)) == 1) {
            cl_assert(!f.truncated);
            if (f.geom == MapsGeom_Polygon) {
              snprintf(line, sizeof(line), "poly %u rings=%u", f.cls, f.num_rings);
              prv_name(line, sizeof(line), &f);
              prv_cat(&out, &out_len, &cap, line);
              prv_cat(&out, &out_len, &cap, "\n");
              uint16_t k = 0;
              for (uint8_t r = 0; r < f.num_rings; r++) {
                prv_cat(&out, &out_len, &cap, "ring");
                for (uint16_t i = 0; i < f.ring_len[r]; i++, k++) {
                  snprintf(line, sizeof(line), " %d,%d", (int)pts[k].x, (int)pts[k].y);
                  prv_cat(&out, &out_len, &cap, line);
                }
                prv_cat(&out, &out_len, &cap, "\n");
              }
            } else if (f.geom == MapsGeom_Line) {
              snprintf(line, sizeof(line), "line %u", f.cls);
              prv_cat(&out, &out_len, &cap, line);
              for (uint16_t i = 0; i < f.num_points; i++) {
                snprintf(line, sizeof(line), " %d,%d", (int)pts[i].x, (int)pts[i].y);
                prv_cat(&out, &out_len, &cap, line);
              }
              line[0] = '\0';
              prv_name(line, sizeof(line), &f);
              prv_cat(&out, &out_len, &cap, line);
              prv_cat(&out, &out_len, &cap, "\n");
            } else {
              snprintf(line, sizeof(line), "point %u %d,%d", f.cls, (int)pts[0].x, (int)pts[0].y);
              prv_name(line, sizeof(line), &f);
              prv_cat(&out, &out_len, &cap, line);
              prv_cat(&out, &out_len, &cap, "\n");
            }
          }
          cl_assert_equal_i(ret, 0);
        }
      }
    }
  }

  cl_assert_equal_s(out, expect);
  free(out);
  free(file);
  free(expect);
}

void test_sport_map__route_fixture(void) {
  size_t len;
  size_t expect_len;
  uint8_t *file = (uint8_t *)prv_load("small.urte", &len);
  char *expect = prv_load("small.urte.txt", &expect_len);
  SportRoute r = {.points = s_rpts, .along_dm = s_ralong};
  char head[128];

  cl_assert_equal_i(sport_route_parse(&r, file, len, MAPS_URTE_MAX_POINTS), 0);
  const uint32_t length_dm = file[20] | (file[21] << 8) | (file[22] << 16) | (file[23] << 24);
  snprintf(head, sizeof(head), "route n=%u length_dm=%u name=%s\n", r.count, (unsigned)length_dm,
           r.name);
  cl_assert(strncmp(expect, head, strlen(head)) == 0);
  // The watch's own length agrees with the file's within 0.5%
  const uint32_t mine = sport_route_length_dm(&r);
  cl_assert(prv_abs64((int64_t)mine - length_dm) * 200 <= length_dm + 200);
  free(file);
  free(expect);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Drawing maths

typedef struct Spans {
  int count;
  int pixels;
  int16_t y[64];
  int16_t x0[64];
  int16_t x1[64];
} Spans;

static void prv_span(void *ctx, int16_t y, int16_t x0, int16_t x1) {
  Spans *s = ctx;
  if (s->count < 64) {
    s->y[s->count] = y;
    s->x0[s->count] = x0;
    s->x1[s->count] = x1;
  }
  s->count++;
  s->pixels += x1 - x0 + 1;
}

void test_sport_map__fill_square_and_hole(void) {
  // A 10 × 10 square: 100 pixels, rows 2 to 11, columns 3 to 12
  const int16_t xs[] = {3, 13, 13, 3, 6, 9, 9, 6};
  const int16_t ys[] = {2, 2, 12, 12, 5, 5, 8, 8};
  uint16_t rings[] = {4, 4};
  Spans s = {};

  sport_map_fill(xs, ys, rings, 1, 100, 100, prv_span, &s);
  cl_assert_equal_i(s.count, 10);
  cl_assert_equal_i(s.pixels, 100);
  cl_assert_equal_i(s.y[0], 2);
  cl_assert_equal_i(s.x0[0], 3);
  cl_assert_equal_i(s.x1[0], 12);

  // With a 3 × 3 hole
  s = (Spans){};
  sport_map_fill(xs, ys, rings, 2, 100, 100, prv_span, &s);
  cl_assert_equal_i(s.pixels, 91);

  // Clipped to the screen
  s = (Spans){};
  sport_map_fill(xs, ys, rings, 1, 8, 6, prv_span, &s);
  cl_assert_equal_i(s.pixels, 4 * 5);
}

void test_sport_map__fill_triangle(void) {
  const int16_t xs[] = {0, 20, 0};
  const int16_t ys[] = {0, 0, 20};
  uint16_t rings[] = {3};
  Spans s = {};

  sport_map_fill(xs, ys, rings, 1, 100, 100, prv_span, &s);
  // Half of 400, give or take the diagonal
  cl_assert(s.pixels >= 190 && s.pixels <= 210);
  // Rows 0 to 18: the last row's centre is on the hypotenuse, outside
  cl_assert_equal_i(s.count, 19);
}

void test_sport_map__clip(void) {
  int32_t x0 = -50, y0 = 50, x1 = 150, y1 = 50;
  cl_assert(sport_map_clip_segment(&x0, &y0, &x1, &y1, 0, 0, 100, 100));
  cl_assert_equal_i(x0, 0);
  cl_assert_equal_i(x1, 100);

  x0 = -50, y0 = -50, x1 = -10, y1 = 200;
  cl_assert(!sport_map_clip_segment(&x0, &y0, &x1, &y1, 0, 0, 100, 100));

  x0 = -100, y0 = -100, x1 = 200, y1 = 200;
  cl_assert(sport_map_clip_segment(&x0, &y0, &x1, &y1, 0, 0, 100, 100));
  cl_assert_equal_i(x0, 0);
  cl_assert_equal_i(y0, 0);
  cl_assert_equal_i(x1, 100);
  cl_assert_equal_i(y1, 100);
}

void test_sport_map__scale_bar(void) {
  int16_t px;
  char label[16];

  sport_map_scale_bar(4, 70, false, &px, label, sizeof(label));
  cl_assert_equal_s(label, "200 m");
  cl_assert_equal_i(px, 50);
  sport_map_scale_bar(16, 70, false, &px, label, sizeof(label));
  cl_assert_equal_s(label, "1 km");
  cl_assert_equal_i(px, 62);
  sport_map_scale_bar(4, 70, true, &px, label, sizeof(label));
  cl_assert_equal_s(label, "0.1 mi");
  sport_map_scale_bar(1, 70, true, &px, label, sizeof(label));
  cl_assert_equal_s(label, "200 ft");
}

void test_sport_map__view(void) {
  static uint8_t file[4096];
  const Mem mem = {file, prv_small_map(file)};
  SportMapInfo info;
  SportMapView v;
  int16_t x;
  int16_t y;

  cl_assert_equal_i(sport_map_load(&info, prv_mem_read, (void *)&mem), 0);

  // Centred on tile (8580, 5737)'s centre, at 4 m a pixel
  const int32_t tile = 1 << (28 - 14);
  const SportGeoPoint c = {8580 * tile + tile / 2, 5737 * tile + tile / 2};
  sport_map_view_init(&v, c, 260, 260, 4);
  sport_map_view_point(&v, c, &x, &y);
  cl_assert_equal_i(x, 130);
  cl_assert_equal_i(y, 130);
  // About 9.9 world units a metre at 47.4°
  cl_assert(v.upp >= 38 && v.upp <= 41);

  // The tile is 16384 units: about 410 pixels at 4 m, wider than the view
  int32_t c0, r0, c1, r1;
  cl_assert_equal_i(sport_map_pick_level(&info, &v), 0);
  cl_assert(sport_map_view_tiles(&info, 0, &v, &c0, &r0, &c1, &r1));
  cl_assert_equal_i(c0, 0);
  cl_assert_equal_i(c1, 0);
  cl_assert_equal_i(r0, 0);
  cl_assert_equal_i(r1, 0);

  // Tile coordinates land where world coordinates do
  SportMapTileXform xf;
  sport_map_tile_xform(&xf, &info, 0, 0, 0, &v);
  sport_map_xform_point(&xf, (SportMapXY){512, 512}, &x, &y);
  cl_assert(x >= 129 && x <= 131);
  cl_assert(y >= 129 && y <= 131);

  // Far away: nothing
  sport_map_view_init(&v, (SportGeoPoint){0, 0}, 260, 260, 4);
  cl_assert(!sport_map_view_tiles(&info, 0, &v, &c0, &r0, &c1, &r1));
}
