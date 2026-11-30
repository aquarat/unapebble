/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "nav.h"

#include "fields.h"
#include "geo.h"
#include "mapdraw.h"
#include "mapfile.h"
#include "route.h"
#include "track.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <pbl/logging/logging.h>
#include <pbl/util/math.h>
#include <pbl/util/size.h>

#include <applib/app_malloc.h>
#include <applib/fonts/fonts.h>
#include <applib/ui/vibes.h>

#ifdef CONFIG_SERVICE_MAPS
#include <pbl/services/maps.h>
#endif

//! Breadcrumb points kept: 8 KiB, decimated beyond.
#define TRACK_POINTS 1024
//! Breadcrumb points closer than this to the last are not kept, at first.
#define TRACK_TOLERANCE_M 3
//! Points of a feature decoded at once.
#define FEATURE_POINTS 1024
//! Bytes of tiles kept in RAM, so that a still view reads nothing.
#define TILE_CACHE_BYTES (40 * 1024)
#define TILE_CACHE_SLOTS 16
//! Labels placed per frame, for overlaps.
#define MAX_LABELS 12

typedef struct TileSlot {
  uint8_t *data;
  uint32_t len;
  uint32_t used;
  uint8_t level;
  int32_t col;
  int32_t row;
} TileSlot;

typedef struct LineStyle {
  uint8_t argb;
  uint8_t width;
  //! Drawn up to this many metres a pixel.
  uint8_t max_m_per_px;
} LineStyle;

typedef struct SportNav {
  uint8_t accent;
  uint32_t unit_mm;
  uint8_t scale;

  SportTrack track;
  SportGeoPoint track_points[TRACK_POINTS];
  uint32_t track_breaks[SPORT_TRACK_BREAK_WORDS(TRACK_POINTS)];
  bool has_pos;
  SportGeoPoint pos;
  bool had_fix;

  bool has_route;
  //! The route is left aside: not drawn, not followed.
  bool route_off;
  SportRoute route;
  SportRouteFollow follow;

  bool has_map;
  SportMapInfo map;
#ifdef CONFIG_SERVICE_MAPS
  struct pbl_fs_file file;
  uint32_t generation;
#endif
  TileSlot tiles[TILE_CACHE_SLOTS];
  uint32_t cache_bytes;
  uint32_t clock;

  SportMapXY *pts;
  int16_t *xs;
  int16_t *ys;
  GRect labels[MAX_LABELS];
  uint8_t num_labels;
} SportNav;

static SportNav *s_nav;
// The circle text stays in, for labels
static GRect s_safe;

////////////////////////////////////////////////////////////////////////////////////////////////////
// Style: dark and quiet, so that the route and the track stand out

[[maybe_unused]] static const uint8_t s_fill[] = {
  [MapsClass_Water] = GColorOxfordBlueARGB8,  [MapsClass_Wood] = GColorDarkGreenARGB8,
  [MapsClass_Green] = GColorDarkGreenARGB8,   [MapsClass_Ice] = GColorLibertyARGB8,
  [MapsClass_Building] = GColorDarkGrayARGB8,
};

[[maybe_unused]] static const LineStyle s_lines[] = {
  [MapsClass_Waterway] = {GColorCobaltBlueARGB8, 1, 32},
  [MapsClass_Rail] = {GColorDarkGrayARGB8, 1, 32},
  [MapsClass_Path] = {GColorArmyGreenARGB8, 1, 8},
  [MapsClass_Track] = {GColorWindsorTanARGB8, 1, 8},
  [MapsClass_Service] = {GColorDarkGrayARGB8, 1, 4},
  [MapsClass_Minor] = {GColorLightGrayARGB8, 1, 16},
  [MapsClass_Tertiary] = {GColorLightGrayARGB8, 2, 32},
  [MapsClass_Secondary] = {GColorWhiteARGB8, 2, 64},
  [MapsClass_Primary] = {GColorWhiteARGB8, 3, 64},
  [MapsClass_Trunk] = {GColorWhiteARGB8, 3, 64},
  [MapsClass_Motorway] = {GColorRajahARGB8, 3, 64},
  [MapsClass_Ferry] = {GColorCobaltBlueARGB8, 1, 32},
};

#define ROUTE_COLOR GColorMagenta
#define ROUTE_WIDTH 3

////////////////////////////////////////////////////////////////////////////////////////////////////
// Stored map and route

#ifdef CONFIG_SERVICE_MAPS
static int prv_read(void *ctx, uint32_t offset, void *buf, size_t len) {
  struct pbl_fs_file *file = ctx;
  uint8_t *p = buf;

  if (pbl_fs_seek(file, (off_t)offset, PBL_FS_SEEK_SET) < 0) {
    return -EIO;
  }
  while (len > 0) {
    const ssize_t n = pbl_fs_read(file, p, len);
    if (n <= 0) {
      return -EIO;
    }
    p += n;
    len -= (size_t)n;
  }
  return 0;
}

static void prv_drop_tiles(void) {
  for (size_t i = 0; i < PBL_ARRAY_SIZE(s_nav->tiles); i++) {
    app_free(s_nav->tiles[i].data);
    s_nav->tiles[i] = (TileSlot){};
  }
  s_nav->cache_bytes = 0;
}

static void prv_close_map(void) {
  prv_drop_tiles();
  if (s_nav->has_map) {
    maps_store_close(MapsKind_Map, &s_nav->file);
    s_nav->has_map = false;
  }
}

static void prv_open_map(void) {
  if (maps_store_open(MapsKind_Map, &s_nav->file) != 0) {
    return;
  }
  if (sport_map_load(&s_nav->map, prv_read, &s_nav->file) != 0) {
    PBL_LOG_WRN("map not readable");
    maps_store_close(MapsKind_Map, &s_nav->file);
    return;
  }
  s_nav->has_map = true;
  PBL_LOG_DBG("map %s: %u levels", s_nav->map.name, s_nav->map.num_levels);
}

static void prv_free_route(void) {
  app_free(s_nav->route.points);
  app_free(s_nav->route.along_dm);
  s_nav->route = (SportRoute){};
  s_nav->has_route = false;
}

static void prv_load_route(void) {
  struct pbl_fs_file file;
  uint8_t *buf = NULL;
  off_t size;
  int ret = -ENOMEM;

  if (maps_store_open(MapsKind_Route, &file) != 0) {
    return;
  }
  size = pbl_fs_size(&file);
  if (size < (off_t)MAPS_URTE_HEADER_SIZE ||
      size > (off_t)(MAPS_URTE_HEADER_SIZE + MAPS_URTE_MAX_POINTS * sizeof(MapsUrtePoint))) {
    maps_store_close(MapsKind_Route, &file);
    return;
  }
  buf = app_malloc((size_t)size);
  if (buf != NULL && prv_read(&file, 0, buf, (size_t)size) == 0) {
    const uint16_t n = (uint16_t)(((size_t)size - MAPS_URTE_HEADER_SIZE) / sizeof(MapsUrtePoint));
    s_nav->route.points = app_malloc(n * sizeof(SportGeoPoint));
    s_nav->route.along_dm = app_malloc(n * sizeof(uint32_t));
    if (s_nav->route.points != NULL && s_nav->route.along_dm != NULL) {
      ret = sport_route_parse(&s_nav->route, buf, (size_t)size, n);
    }
  }
  app_free(buf);
  maps_store_close(MapsKind_Route, &file);

  if (ret != 0) {
    PBL_LOG_WRN("route not loaded: %d", ret);
    prv_free_route();
    return;
  }
  s_nav->has_route = true;
  sport_route_follow_init(&s_nav->follow);
  PBL_LOG_DBG("route %s: %u points, %" PRIu32 " m", s_nav->route.name, s_nav->route.count,
              sport_route_length_dm(&s_nav->route) / 10);
}

// A map or route stored meanwhile: take the new ones.
static void prv_check_store(void) {
  const uint32_t gen = maps_store_generation();

  if (gen == s_nav->generation) {
    return;
  }
  s_nav->generation = gen;
  prv_close_map();
  prv_free_route();
  prv_open_map();
  prv_load_route();
}

// A tile's bytes, from the cache or the file.
static const uint8_t *prv_tile(uint8_t level, int32_t col, int32_t row, uint32_t *len) {
  TileSlot *slot = NULL;
  uint32_t offset;

  s_nav->clock++;
  for (size_t i = 0; i < PBL_ARRAY_SIZE(s_nav->tiles); i++) {
    TileSlot *t = &s_nav->tiles[i];
    if (t->used != 0 && t->level == level && t->col == col && t->row == row) {
      t->used = s_nav->clock;
      *len = t->len;
      return t->data;
    }
  }

  if (sport_map_tile_range(&s_nav->map, level, col, row, &offset, len, prv_read, &s_nav->file) !=
          0 ||
      *len == 0 || *len > TILE_CACHE_BYTES) {
    return NULL;
  }

  // Room: evict the least recently used until it fits
  for (;;) {
    TileSlot *oldest = NULL;
    TileSlot *empty = NULL;
    for (size_t i = 0; i < PBL_ARRAY_SIZE(s_nav->tiles); i++) {
      TileSlot *t = &s_nav->tiles[i];
      if (t->used == 0) {
        empty = empty != NULL ? empty : t;
      } else if (oldest == NULL || t->used < oldest->used) {
        oldest = t;
      }
    }
    if (empty != NULL && s_nav->cache_bytes + *len <= TILE_CACHE_BYTES) {
      slot = empty;
      break;
    }
    if (oldest == NULL) {
      return NULL;
    }
    s_nav->cache_bytes -= oldest->len;
    app_free(oldest->data);
    *oldest = (TileSlot){};
  }

  slot->data = app_malloc(*len);
  if (slot->data == NULL || prv_read(&s_nav->file, offset, slot->data, *len) != 0) {
    app_free(slot->data);
    slot->data = NULL;
    return NULL;
  }
  *slot = (TileSlot){
    .data = slot->data,
    .len = *len,
    .used = s_nav->clock,
    .level = level,
    .col = col,
    .row = row
  };
  s_nav->cache_bytes += *len;
  return slot->data;
}
#endif

////////////////////////////////////////////////////////////////////////////////////////////////////
// API

void sport_nav_init(uint8_t accent_argb8, uint32_t unit_mm) {
  s_nav = app_zalloc(sizeof(*s_nav));
  if (s_nav == NULL) {
    PBL_LOG_WRN("no RAM for the map screen");
    return;
  }
  s_nav->accent = accent_argb8;
  s_nav->unit_mm = unit_mm;
  s_nav->scale = SPORT_MAP_DEFAULT_SCALE;
  // Tolerance in world units at mid latitudes; it is only a starting point
  sport_track_init(&s_nav->track, s_nav->track_points, s_nav->track_breaks, TRACK_POINTS,
                   TRACK_TOLERANCE_M * 10);
#ifdef CONFIG_SERVICE_MAPS
  s_nav->generation = maps_store_generation();
  prv_open_map();
  prv_load_route();
#endif
}

void sport_nav_deinit(void) {
  if (s_nav == NULL) {
    return;
  }
#ifdef CONFIG_SERVICE_MAPS
  prv_close_map();
  prv_free_route();
#endif
  app_free(s_nav->pts);
  app_free(s_nav->xs);
  app_free(s_nav->ys);
  app_free(s_nav);
  s_nav = NULL;
}

static void prv_add(SportGeoPoint p) {
  if (s_nav->track.count == 0) {
    // The tolerance in world units for this latitude
    const uint32_t q16 = sport_geo_m_per_unit_q16(sport_geo_lat_e7(p.y));
    s_nav->track.tolerance = PBL_MAX(1U, sport_geo_m_to_units(TRACK_TOLERANCE_M, q16));
  }
  sport_track_add(&s_nav->track, p);
}

void sport_nav_restore_point(int32_t lat_e7, int32_t lon_e7) {
  if (s_nav == NULL) {
    return;
  }
  const SportGeoPoint p = sport_geo_project(lat_e7, lon_e7);
  prv_add(p);
  s_nav->pos = p;
  s_nav->has_pos = true;
}

void sport_nav_tick(const SportSample *sample, bool counting) {
  if (s_nav == NULL) {
    return;
  }
#ifdef CONFIG_SERVICE_MAPS
  prv_check_store();
#endif

  const bool fix = (sample->flags & SportSampleFlag_Fix) != 0;
  if (!fix) {
    if (s_nav->had_fix) {
      sport_track_break(&s_nav->track);
    }
    s_nav->had_fix = false;
    return;
  }
  s_nav->had_fix = true;
  s_nav->pos = sport_geo_project(sample->lat_e7, sample->lon_e7);
  s_nav->has_pos = true;

  if (counting) {
    prv_add(s_nav->pos);
  } else {
    sport_track_break(&s_nav->track);
  }

  if (s_nav->has_route && !s_nav->route_off) {
    switch (sport_route_follow(&s_nav->follow, &s_nav->route, s_nav->pos)) {
      case SportRouteEvent_OffCourse: {
        static const uint32_t s_off[] = {400, 150, 400, 150, 400};
        vibes_enqueue_custom_pattern(
            (VibePattern){.durations = s_off, .num_segments = PBL_ARRAY_SIZE(s_off)});
        PBL_LOG_DBG("off course, %" PRIu32 " m", s_nav->follow.off_m);
        break;
      }
      case SportRouteEvent_OnCourse:
        vibes_short_pulse();
        break;
      default:
        break;
    }
  }
}

bool sport_nav_zoom(int step) {
  if (s_nav == NULL) {
    return false;
  }
  const int scale = (int)s_nav->scale - step;
  if (scale < 0 || scale >= SPORT_MAP_NUM_SCALES) {
    return false;
  }
  s_nav->scale = (uint8_t)scale;
  return true;
}

uint8_t sport_nav_get_scale(void) {
  return s_nav != NULL ? s_nav->scale : SPORT_MAP_DEFAULT_SCALE;
}

void sport_nav_set_scale(uint8_t scale) {
  if (s_nav != NULL && scale < SPORT_MAP_NUM_SCALES) {
    s_nav->scale = scale;
  }
}

void sport_nav_set_route_shown(bool shown) {
  if (s_nav == NULL || s_nav->route_off == !shown) {
    return;
  }
  s_nav->route_off = !shown;
  // Followed again from where the watch is, without an alert from before
  if (s_nav->has_route) {
    sport_route_follow_init(&s_nav->follow);
  }
}

bool sport_nav_has_route(const char **name) {
  if (s_nav == NULL || !s_nav->has_route) {
    return false;
  }
  if (name != NULL) {
    *name = s_nav->route.name;
  }
  return true;
}

void sport_nav_refresh(void) {
#ifdef CONFIG_SERVICE_MAPS
  if (s_nav != NULL) {
    prv_check_store();
  }
#endif
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Drawing

[[maybe_unused]] static void prv_span(void *ctx, int16_t y, int16_t x0, int16_t x1) {
  GContext *gctx = ctx;
  graphics_fill_rect(gctx, &GRect(x0, y, x1 - x0 + 1, 1));
}

[[maybe_unused]] static bool prv_buffers(void) {
  if (s_nav->pts == NULL) {
    s_nav->pts = app_malloc(FEATURE_POINTS * sizeof(SportMapXY));
    s_nav->xs = app_malloc(FEATURE_POINTS * sizeof(int16_t));
    s_nav->ys = app_malloc(FEATURE_POINTS * sizeof(int16_t));
  }
  return s_nav->pts != NULL && s_nav->xs != NULL && s_nav->ys != NULL;
}

[[maybe_unused]] static void prv_polyline(GContext *ctx, const SportMapView *v, const int16_t *xs,
                                          const int16_t *ys, uint16_t n) {
  for (uint16_t i = 0; i + 1 < n; i++) {
    int32_t x0 = xs[i];
    int32_t y0 = ys[i];
    int32_t x1 = xs[i + 1];
    int32_t y1 = ys[i + 1];
    if (sport_map_clip_segment(&x0, &y0, &x1, &y1, -4, -4, v->w + 4, v->h + 4)) {
      graphics_draw_line(ctx, GPoint(x0, y0), GPoint(x1, y1));
    }
  }
}

// Whether a box lies within the circle text stays in.
static bool prv_in_safe(GRect r) {
  const int32_t rad = s_safe.size.w / 2;
  const int32_t cx = s_safe.origin.x + rad;
  const int32_t cy = s_safe.origin.y + s_safe.size.h / 2;
  const int16_t xs[] = {r.origin.x, r.origin.x + r.size.w};
  const int16_t ys[] = {r.origin.y, r.origin.y + r.size.h};

  for (int i = 0; i < 2; i++) {
    for (int j = 0; j < 2; j++) {
      const int32_t dx = xs[i] - cx;
      const int32_t dy = ys[j] - cy;
      if (dx * dx + dy * dy > rad * rad) {
        return false;
      }
    }
  }
  return true;
}

static bool prv_label_fits(GRect r) {
  for (uint8_t i = 0; i < s_nav->num_labels; i++) {
    const GRect *o = &s_nav->labels[i];
    if (r.origin.x < o->origin.x + o->size.w && o->origin.x < r.origin.x + r.size.w &&
        r.origin.y < o->origin.y + o->size.h && o->origin.y < r.origin.y + r.size.h) {
      return false;
    }
  }
  if (s_nav->num_labels < MAX_LABELS) {
    s_nav->labels[s_nav->num_labels++] = r;
    return true;
  }
  return false;
}

[[maybe_unused]] static void prv_label(GContext *ctx, const SportMapView *v,
                                       const SportMapFeature *f, int16_t x, int16_t y) {
  GFont font;
  GColor color = GColorLightGray;
  char name[MAPS_MAX_NAME + 1];

  switch (f->cls) {
    case MapsClass_City:
      font = fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD);
      color = GColorWhite;
      break;
    case MapsClass_Village:
      if (v->m_per_px > 32) {
        return;
      }
      font = fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD);
      break;
    case MapsClass_Suburb:
      if (v->m_per_px > 8) {
        return;
      }
      font = fonts_get_system_font(FONT_KEY_GOTHIC_14);
      break;
    default:
      return;
  }
  if (f->name == NULL || f->name_len == 0 || x < 0 || y < 0 || x >= v->w || y >= v->h) {
    return;
  }
  memcpy(name, f->name, f->name_len);
  name[f->name_len] = '\0';

  const GSize size = graphics_text_layout_get_max_used_size(ctx, name, font, GRect(0, 0, 160, 30),
                                                            GTextOverflowModeTrailingEllipsis,
                                                            GTextAlignmentCenter, NULL);
  const GRect box = GRect(x - size.w / 2, y - size.h / 2 - 4, size.w, size.h + 4);
  if (!prv_in_safe(box) || !prv_label_fits(box)) {
    return;
  }
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, name, font, box, GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter,
                     NULL);
}

#ifdef CONFIG_SERVICE_MAPS
// One section of every tile in view.
static void prv_draw_section(GContext *ctx, const SportMapView *v, uint8_t level,
                             SportMapSection section) {
  int32_t c0, r0, c1, r1;

  if (!sport_map_view_tiles(&s_nav->map, level, v, &c0, &r0, &c1, &r1)) {
    return;
  }
  for (int32_t row = r0; row <= r1; row++) {
    for (int32_t col = c0; col <= c1; col++) {
      uint32_t len;
      const uint8_t *tile = prv_tile(level, col, row, &len);
      SportMapTileXform xf;
      SportMapReader rd;
      SportMapFeature f;

      if (tile == NULL || !sport_map_section(&rd, tile, len, section)) {
        continue;
      }
      sport_map_tile_xform(&xf, &s_nav->map, level, col, row, v);

      while (sport_map_next(&rd, &f, s_nav->pts, FEATURE_POINTS) == 1) {
        for (uint16_t i = 0; i < f.num_points; i++) {
          sport_map_xform_point(&xf, s_nav->pts[i], &s_nav->xs[i], &s_nav->ys[i]);
        }
        if (f.geom == MapsGeom_Polygon) {
          if (f.cls >= PBL_ARRAY_SIZE(s_fill) || s_fill[f.cls] == 0 ||
              (f.cls == MapsClass_Building && v->m_per_px > 4)) {
            continue;
          }
          graphics_context_set_fill_color(ctx, (GColor){.argb = s_fill[f.cls]});
          sport_map_fill(s_nav->xs, s_nav->ys, f.ring_len, f.num_rings, v->w, v->h, prv_span, ctx);
        } else if (f.geom == MapsGeom_Line) {
          if (f.cls >= PBL_ARRAY_SIZE(s_lines) || s_lines[f.cls].argb == 0 ||
              v->m_per_px > s_lines[f.cls].max_m_per_px) {
            continue;
          }
          const LineStyle *st = &s_lines[f.cls];
          uint8_t width = st->width;
          if (v->m_per_px >= 16 && width > 1) {
            width--;
          }
          graphics_context_set_stroke_color(ctx, (GColor){.argb = st->argb});
          graphics_context_set_stroke_width(ctx, width);
          prv_polyline(ctx, v, s_nav->xs, s_nav->ys, f.num_points);
        } else if (f.num_points > 0) {
          prv_label(ctx, v, &f, s_nav->xs[0], s_nav->ys[0]);
        }
      }
    }
  }
}
#endif

static void prv_draw_route(GContext *ctx, const SportMapView *v) {
  const SportRoute *r = &s_nav->route;
  int16_t px = 0;
  int16_t py = 0;

  graphics_context_set_stroke_color(ctx, ROUTE_COLOR);
  graphics_context_set_stroke_width(ctx, ROUTE_WIDTH);
  for (uint16_t i = 0; i < r->count; i++) {
    int16_t x;
    int16_t y;
    sport_map_view_point(v, r->points[i], &x, &y);
    if (i > 0) {
      int32_t x0 = px, y0 = py, x1 = x, y1 = y;
      if (sport_map_clip_segment(&x0, &y0, &x1, &y1, -4, -4, v->w + 4, v->h + 4)) {
        graphics_draw_line(ctx, GPoint(x0, y0), GPoint(x1, y1));
      }
    }
    px = x;
    py = y;
  }
}

static void prv_draw_track(GContext *ctx, const SportMapView *v) {
  const SportTrack *t = &s_nav->track;
  int16_t px = 0;
  int16_t py = 0;

  graphics_context_set_stroke_color(ctx, (GColor){.argb = s_nav->accent});
  graphics_context_set_stroke_width(ctx, 2);
  for (uint16_t i = 0; i <= t->count; i++) {
    int16_t x;
    int16_t y;
    bool joined;
    if (i < t->count) {
      sport_map_view_point(v, t->points[i], &x, &y);
      joined = i > 0 && !sport_track_is_break(t, i);
    } else {
      // On to where the watch is now
      if (!s_nav->has_pos || t->count == 0 || !s_nav->had_fix || t->gap) {
        break;
      }
      sport_map_view_point(v, s_nav->pos, &x, &y);
      joined = true;
    }
    if (joined) {
      int32_t x0 = px, y0 = py, x1 = x, y1 = y;
      if (sport_map_clip_segment(&x0, &y0, &x1, &y1, -4, -4, v->w + 4, v->h + 4)) {
        graphics_draw_line(ctx, GPoint(x0, y0), GPoint(x1, y1));
      }
    }
    px = x;
    py = y;
  }
}

// Width of the centred circle @p safe at rows y0 to y1.
static GRect prv_band(GRect safe, int16_t y0, int16_t y1) {
#if PBL_ROUND
  const int32_t r = safe.size.w / 2;
  const int32_t cy = safe.origin.y + r;
  const int32_t dy = PBL_MAX(PBL_ABS(y0 - cy), PBL_ABS(y1 - cy));
  const int32_t half = dy >= r ? 0 : integer_sqrt(r * r - dy * dy);
  return GRect(safe.origin.x + r - half, y0, 2 * half, y1 - y0);
#else
  return GRect(safe.origin.x, y0, safe.size.w, y1 - y0);
#endif
}

static void prv_text(GContext *ctx, const char *text, const char *font, GColor color, GRect box) {
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, text, fonts_get_system_font(font), box, GTextOverflowModeTrailingEllipsis,
                     GTextAlignmentCenter, NULL);
}

static void prv_draw_overlay(GContext *ctx, const SportMapView *v, GRect safe, int16_t top,
                             bool map_drawn) {
  const bool miles = s_nav->unit_mm == SPORT_UNIT_MI_MM;
  const int16_t bottom = safe.origin.y + safe.size.h;
  char text[32];

  // Under the status line, which the app draws over the map
  graphics_context_set_fill_color(ctx, GColorBlack);
  const GRect status = prv_band(safe, top - 22, top);
  graphics_fill_rect(ctx, &status);

  // Route: the distance to go, or how far off course
  if (s_nav->has_route && !s_nav->route_off && s_nav->follow.matched) {
    const GRect band = prv_band(safe, top, top + 22);
    if (s_nav->follow.off_course) {
      graphics_context_set_fill_color(ctx, GColorRed);
      graphics_fill_rect(ctx, &band);
      snprintf(text, sizeof(text), "OFF COURSE %" PRIu32 " %s",
               miles ? s_nav->follow.off_m * 3281 / 1000 : s_nav->follow.off_m, miles ? "ft" : "m");
      prv_text(ctx, text, FONT_KEY_GOTHIC_18_BOLD, GColorWhite,
               GRect(band.origin.x, band.origin.y - 3, band.size.w, 24));
    } else {
      char d[12];
      sport_format_distance(s_nav->follow.to_go_dm * 100U, s_nav->unit_mm, d, sizeof(d));
      snprintf(text, sizeof(text), "%s %s to go", d,
               sport_metric_unit(SportMetric_Distance, s_nav->unit_mm));
      graphics_context_set_fill_color(ctx, GColorBlack);
      const GSize sz = graphics_text_layout_get_max_used_size(
          ctx, text, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD), band,
          GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
      graphics_fill_rect(
          ctx, &GRect(band.origin.x + (band.size.w - sz.w) / 2 - 3, band.origin.y, sz.w + 6, 20));
      prv_text(ctx, text, FONT_KEY_GOTHIC_18_BOLD, ROUTE_COLOR,
               GRect(band.origin.x, band.origin.y - 3, band.size.w, 24));
    }
  }

  // Scale bar
  {
    int16_t px;
    sport_map_scale_bar(v->m_per_px, 70, miles, &px, text, sizeof(text));
    const int16_t y = map_drawn ? bottom - 40 : bottom - 22;
    const int16_t x0 = v->cx - px / 2;
    const int16_t box_w = PBL_MAX(px, 50) + 8;
    graphics_context_set_fill_color(ctx, GColorBlack);
    graphics_fill_rect(ctx, &GRect(v->cx - box_w / 2, y - 17, box_w, 21));
    graphics_context_set_stroke_color(ctx, GColorWhite);
    graphics_context_set_stroke_width(ctx, 1);
    graphics_draw_line(ctx, GPoint(x0, y), GPoint(x0 + px, y));
    graphics_draw_line(ctx, GPoint(x0, y - 3), GPoint(x0, y));
    graphics_draw_line(ctx, GPoint(x0 + px, y - 3), GPoint(x0 + px, y));
    prv_text(ctx, text, FONT_KEY_GOTHIC_14_BOLD, GColorWhite, GRect(v->cx - 40, y - 17, 80, 16));
  }

  // ODbL: the map's data is credited wherever it is shown
  if (map_drawn) {
    graphics_context_set_fill_color(ctx, GColorBlack);
    const GRect credits = prv_band(safe, bottom - 33, bottom - 11);
    graphics_fill_rect(ctx, &credits);
    prv_text(ctx, "\xc2\xa9 OpenMapTiles", FONT_KEY_GOTHIC_09, GColorLightGray,
             prv_band(safe, bottom - 34, bottom - 23));
    prv_text(ctx, "\xc2\xa9 OpenStreetMap contributors", FONT_KEY_GOTHIC_09, GColorLightGray,
             prv_band(safe, bottom - 24, bottom - 13));
  }

  if (!s_nav->has_pos) {
    prv_text(ctx, "Waiting for GPS", FONT_KEY_GOTHIC_18_BOLD, GColorLightGray,
             prv_band(safe, v->cy + 12, v->cy + 34));
  }
}

void sport_nav_draw(GContext *ctx, GRect bounds, GRect safe, int16_t top) {
  SportMapView view;
  SportGeoPoint centre;
  bool map_drawn = false;

  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, &bounds);
  if (s_nav == NULL) {
    return;
  }

  // Centred on the watch; before a fix, on the route or the map
  if (s_nav->has_pos) {
    centre = s_nav->pos;
  } else if (s_nav->has_route && !s_nav->route_off) {
    centre = s_nav->route.points[0];
  } else if (s_nav->has_map) {
    centre =
        sport_geo_project((int32_t)(((int64_t)s_nav->map.min_lat_e7 + s_nav->map.max_lat_e7) / 2),
                          (int32_t)(((int64_t)s_nav->map.min_lon_e7 + s_nav->map.max_lon_e7) / 2));
  } else {
    centre = (SportGeoPoint){SPORT_GEO_WORLD / 2, SPORT_GEO_WORLD / 2};
  }
  sport_map_view_init(&view, centre, bounds.size.w, bounds.size.h,
                      g_sport_map_scales_m[s_nav->scale]);
  graphics_context_set_antialiased(ctx, false);
  s_nav->num_labels = 0;
  s_safe = safe;

#ifdef CONFIG_SERVICE_MAPS
  if (s_nav->has_map && prv_buffers()) {
    int32_t c0, r0, c1, r1;
    const uint8_t level = sport_map_pick_level(&s_nav->map, &view);
    if (sport_map_view_tiles(&s_nav->map, level, &view, &c0, &r0, &c1, &r1)) {
      map_drawn = true;
      prv_draw_section(ctx, &view, level, SportMapSection_Polygons);
      prv_draw_section(ctx, &view, level, SportMapSection_Lines);
    }
  }
#endif

  if (s_nav->has_route && !s_nav->route_off) {
    prv_draw_route(ctx, &view);
  }
  prv_draw_track(ctx, &view);

#ifdef CONFIG_SERVICE_MAPS
  if (map_drawn) {
    prv_draw_section(ctx, &view, sport_map_pick_level(&s_nav->map, &view), SportMapSection_Points);
  }
#endif

  // Where the watch is
  if (s_nav->has_pos) {
    graphics_context_set_fill_color(ctx, GColorWhite);
    graphics_fill_circle(ctx, GPoint(view.cx, view.cy), 6);
    graphics_context_set_fill_color(ctx, (GColor){.argb = s_nav->accent});
    graphics_fill_circle(ctx, GPoint(view.cx, view.cy), 4);
  }

  prv_draw_overlay(ctx, &view, safe, top, map_drawn);
}
