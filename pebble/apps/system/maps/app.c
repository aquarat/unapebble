/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Maps: what the watch has stored for the Sport apps' map screen, the map and the route, the
// satellite data that speeds up the GNSS's first fix and how long it holds, their room, and the
// Load maps screen, which lets a browser send new ones over Bluetooth or USB while it
// is open (pebble/services/maps).

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <pbl/kernel/time.h>
#include <pbl/services/maps_service.h>
#include <pbl/util/math.h>
#include <pbl/util/trig.h>

#include <applib/app.h>
#include <applib/app_malloc.h>
#include <applib/app_timer.h>
#include <applib/fonts/fonts.h>
#include <applib/ui/app_window_stack.h>
#include <applib/ui/ui.h>
#include <applib/ui/vibes.h>
#include <process_management/pebble_process_md.h>
#include <resource/resource_ids.auto.h>

#define ROUND_SAFE_DIAMETER 200
#define REFRESH_MS          500
#define IDLE_TIMEOUT_MS     (10U * 60U * 1000U)

enum {
  ROW_MAP,
  ROW_ROUTE,
  ROW_EPO,
  ROW_STORAGE,
  ROW_LOAD,
  ROW_DELETE_MAP,
  ROW_DELETE_ROUTE,
  NUM_ROWS,
};

typedef struct MapsApp {
  struct maps_store_summary sum;
  int confirm_row;

  Window menu_window;
  MenuLayer menu;

  Window info_window;
  TextLayer info_text;
  char info_buf[200];

  Window load_window;
  TextLayer load_title;
  TextLayer load_text;
  char load_buf[96];
  AppTimer *timer;
  uint64_t opened_ms;
} MapsApp;

static MapsApp *s_app;

static GRect prv_safe_rect(GRect bounds) {
#if PBL_ROUND
  const int16_t d = PBL_MIN(ROUND_SAFE_DIAMETER, PBL_MIN(bounds.size.w, bounds.size.h));
  return GRect(bounds.origin.x + (bounds.size.w - d) / 2, bounds.origin.y + (bounds.size.h - d) / 2,
               d, d);
#else
  return bounds;
#endif
}

static void prv_text_init(TextLayer *t, GRect frame, const char *font) {
  text_layer_init(t, &frame);
  text_layer_set_font(t, fonts_get_system_font(font));
  text_layer_set_text_alignment(t, GTextAlignmentCenter);
  text_layer_set_overflow_mode(t, GTextOverflowModeWordWrap);
  text_layer_set_background_color(t, GColorClear);
  text_layer_set_text_color(t, GColorWhite);
}

static const char *prv_kind_name(MapsKind kind) {
  return kind == MapsKind_Route ? "route" : kind == MapsKind_Epo ? "satellite data" : "map";
}

// How long the satellite data holds from now: "5 days left", "Expired"
static void prv_epo_left(char *buf, size_t len, const struct maps_file_summary *f) {
  const int64_t left = f->end_utc - (int64_t)pbl_realtime();

  if (f->size == 0U) {
    snprintf(buf, len, "None");
  } else if (left <= 0) {
    snprintf(buf, len, "Expired");
  } else if (left < 86400) {
    snprintf(buf, len, "%d hours left", (int)(left / 3600));
  } else {
    snprintf(buf, len, "%d day%s left", (int)(left / 86400), left < 2 * 86400 ? "" : "s");
  }
}

// Tenths of a kilometre spanned by a difference of 1e-7 degrees, at a latitude's cosine
static uint32_t prv_span_dm(int32_t d_e7, int32_t cos_ratio) {
  // 1e-7 degree of a great circle is 1.1132 cm
  const int64_t cm = (int64_t)PBL_ABS(d_e7) * 11132 / 10000;

  return (uint32_t)(cm * cos_ratio / TRIG_MAX_RATIO / 10000);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Info

static void prv_info_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect safe = prv_safe_rect(layer_get_bounds_by_value(root));
  const GRect frame =
      GRect(safe.origin.x + 10, safe.origin.y + 24, safe.size.w - 20, safe.size.h - 40);

  window_set_background_color(window, GColorBlack);
  prv_text_init(&s_app->info_text, frame, FONT_KEY_GOTHIC_18);
  text_layer_set_text(&s_app->info_text, s_app->info_buf);
  layer_add_child(root, text_layer_get_layer(&s_app->info_text));
}

static void prv_info_unload(Window *window) {
  text_layer_deinit(&s_app->info_text);
}

static void prv_show_info(MapsKind kind) {
  const struct maps_file_summary *f = kind == MapsKind_Map     ? &s_app->sum.map
                                      : kind == MapsKind_Route ? &s_app->sum.route
                                                               : &s_app->sum.epo;

  if (f->size == 0U) {
    return;
  }
  if (kind == MapsKind_Epo) {
    char left[24];

    prv_epo_left(left, sizeof(left), f);
    snprintf(s_app->info_buf, sizeof(s_app->info_buf),
             "%s\n%" PRIu32 " KB, %" PRIu32 " days\n%s\n\nPredicted orbits for the GPS's first fix",
             f->name, f->size / 1024U, f->count / 4U, left);
  } else if (kind == MapsKind_Map) {
    const int32_t mid_lat = (f->min_lat_e7 + f->max_lat_e7) / 2;
    const int32_t angle = (int32_t)((int64_t)mid_lat * TRIG_MAX_ANGLE / 3600000000LL);
    const uint32_t w = prv_span_dm(f->max_lon_e7 - f->min_lon_e7, cos_lookup(angle));
    const uint32_t h = prv_span_dm(f->max_lat_e7 - f->min_lat_e7, TRIG_MAX_RATIO);

    snprintf(s_app->info_buf, sizeof(s_app->info_buf),
             "%s\n%" PRIu32 " KB, %" PRIu32 " levels\n%" PRIu32 ".%" PRIu32 " x %" PRIu32
             ".%" PRIu32 " km\n\n© OpenStreetMap contributors, © OpenMapTiles",
             f->name, f->size / 1024U, f->count, w / 10U, w % 10U, h / 10U, h % 10U);
  } else {
    snprintf(s_app->info_buf, sizeof(s_app->info_buf),
             "%s\n%" PRIu32 ".%" PRIu32 " km\n%" PRIu32 " points", f->name, f->length_dm / 10000U,
             (f->length_dm / 1000U) % 10U, f->count);
  }

  window_init(&s_app->info_window, WINDOW_NAME("Maps info"));
  window_set_window_handlers(&s_app->info_window, &(WindowHandlers){
                                                    .load = prv_info_load,
                                                    .unload = prv_info_unload,
                                                  });
  app_window_stack_push(&s_app->info_window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Load maps

static void prv_load_refresh(void) {
  static const char *const s_transports[] = {"", "Bluetooth", "USB", "Console"};
  struct maps_status st;

  maps_service_get_status(&st);

  switch (st.state) {
    case MAPS_XFER_RUNNING:
      snprintf(s_app->load_buf, sizeof(s_app->load_buf), "%s: %s\n%" PRIu32 "%%\n%" PRIu32 " kB/s",
               s_transports[st.transport], prv_kind_name(st.kind),
               st.size > 0U ? (uint32_t)((uint64_t)st.stored * 100U / st.size) : 0U,
               st.rate / 1000U);
      break;
    case MAPS_XFER_PAUSED:
      snprintf(s_app->load_buf, sizeof(s_app->load_buf),
               "%s: link lost\n%" PRIu32 "%% kept, waiting", s_transports[st.transport],
               st.size > 0U ? (uint32_t)((uint64_t)st.stored * 100U / st.size) : 0U);
      break;
    case MAPS_XFER_DONE:
      snprintf(s_app->load_buf, sizeof(s_app->load_buf), "Done: %s stored", prv_kind_name(st.kind));
      break;
    case MAPS_XFER_FAILED:
      snprintf(s_app->load_buf, sizeof(s_app->load_buf), "Failed: %s", maps_status_text(st.result));
      break;
    default:
      snprintf(s_app->load_buf, sizeof(s_app->load_buf),
               "Waiting for the browser:\nBluetooth or USB");
      break;
  }
  text_layer_set_text(&s_app->load_text, s_app->load_buf);

  // Nothing for a while: the screen closes, and with it the transfers
  if (st.state != MAPS_XFER_RUNNING &&
      pbl_uptime_ms() - PBL_MAX(s_app->opened_ms, st.last_activity_ms) > IDLE_TIMEOUT_MS) {
    app_window_stack_pop(true);
  }
}

static void prv_load_tick(void *data) {
  s_app->timer = app_timer_register(REFRESH_MS, prv_load_tick, NULL);
  prv_load_refresh();
}

static void prv_load_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect safe = prv_safe_rect(layer_get_bounds_by_value(root));

  window_set_background_color(window, GColorBlack);
  prv_text_init(&s_app->load_title,
                GRect(safe.origin.x + 20, safe.origin.y + 30, safe.size.w - 40, 30),
                FONT_KEY_GOTHIC_24_BOLD);
  text_layer_set_text(&s_app->load_title, "Load maps");
  prv_text_init(&s_app->load_text,
                GRect(safe.origin.x + 14, safe.origin.y + 70, safe.size.w - 28, safe.size.h - 90),
                FONT_KEY_GOTHIC_18);
  layer_add_child(root, text_layer_get_layer(&s_app->load_title));
  layer_add_child(root, text_layer_get_layer(&s_app->load_text));

  s_app->opened_ms = pbl_uptime_ms();
  maps_service_set_allowed(true);
  prv_load_refresh();
  s_app->timer = app_timer_register(REFRESH_MS, prv_load_tick, NULL);
}

static void prv_load_unload(Window *window) {
  // Back leaves, and cancels what is under way
  maps_service_set_allowed(false);
  app_timer_cancel(s_app->timer);
  s_app->timer = NULL;
  text_layer_deinit(&s_app->load_title);
  text_layer_deinit(&s_app->load_text);
}

static void prv_show_load(void) {
  window_init(&s_app->load_window, WINDOW_NAME("Load maps"));
  window_set_window_handlers(&s_app->load_window, &(WindowHandlers){
                                                    .load = prv_load_load,
                                                    .unload = prv_load_unload,
                                                  });
  app_window_stack_push(&s_app->load_window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Menu

static uint16_t prv_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return NUM_ROWS;
}

static void prv_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const struct maps_store_summary *s = &s_app->sum;
  const bool confirm = s_app->confirm_row == index->row;
  char title[32];
  char sub[48];

  sub[0] = '\0';
  switch (index->row) {
    case ROW_MAP:
      snprintf(title, sizeof(title), "Map");
      snprintf(sub, sizeof(sub), "%s", s->map.size > 0U ? s->map.name : "None");
      break;
    case ROW_ROUTE:
      snprintf(title, sizeof(title), "Route");
      if (s->route.size > 0U) {
        snprintf(sub, sizeof(sub), "%s, %" PRIu32 ".%" PRIu32 " km", s->route.name,
                 s->route.length_dm / 10000U, (s->route.length_dm / 1000U) % 10U);
      } else {
        snprintf(sub, sizeof(sub), "None");
      }
      break;
    case ROW_EPO:
      snprintf(title, sizeof(title), "Satellite data");
      prv_epo_left(sub, sizeof(sub), &s->epo);
      break;
    case ROW_STORAGE:
      snprintf(title, sizeof(title), "Storage");
      snprintf(sub, sizeof(sub), "%" PRIu32 " KB used, %" PRIu32 " KB free", s->used / 1024U,
               s->free / 1024U);
      break;
    case ROW_LOAD:
      snprintf(title, sizeof(title), "Load maps");
      snprintf(sub, sizeof(sub), "Up to %" PRIu32 " KB a map", s->map_cap / 1024U);
      break;
    case ROW_DELETE_MAP:
    case ROW_DELETE_ROUTE:
      snprintf(title, sizeof(title), confirm ? "Delete it?" : "Delete %s",
               index->row == ROW_DELETE_MAP ? "map" : "route");
      if (confirm) {
        snprintf(sub, sizeof(sub), "Select again to delete");
      }
      break;
    default:
      title[0] = '\0';
      break;
  }

  menu_cell_basic_draw(ctx, cell, title, sub[0] != '\0' ? sub : NULL, NULL);
}

static void prv_reload(void) {
  maps_service_get_summary(&s_app->sum);
  menu_layer_reload_data(&s_app->menu);
}

static void prv_menu_select(MenuLayer *menu, MenuIndex *index, void *context) {
  const int row = index->row;

  if (row != s_app->confirm_row) {
    s_app->confirm_row = -1;
  }

  switch (row) {
    case ROW_MAP:
      prv_show_info(MapsKind_Map);
      break;
    case ROW_ROUTE:
      prv_show_info(MapsKind_Route);
      break;
    case ROW_EPO:
      prv_show_info(MapsKind_Epo);
      break;
    case ROW_LOAD:
      prv_show_load();
      break;
    case ROW_DELETE_MAP:
    case ROW_DELETE_ROUTE:
      if (s_app->confirm_row != row) {
        s_app->confirm_row = row;
      } else {
        s_app->confirm_row = -1;
        if (maps_service_delete(row == ROW_DELETE_MAP ? MapsKind_Map : MapsKind_Route) ==
            MapsStatus_Ok) {
          vibes_short_pulse();
        }
      }
      break;
    default:
      break;
  }
  prv_reload();
}

static void prv_menu_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds_by_value(root);

  menu_layer_init(&s_app->menu, &bounds);
  menu_layer_set_callbacks(&s_app->menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_num_rows,
                             .draw_row = prv_draw_row,
                             .select_click = prv_menu_select,
                           });
  menu_layer_set_highlight_colors(&s_app->menu, GColorIslamicGreen, GColorWhite);
  menu_layer_set_click_config_onto_window(&s_app->menu, window);
  layer_add_child(root, menu_layer_get_layer(&s_app->menu));
}

static void prv_menu_appear(Window *window) {
  s_app->confirm_row = -1;
  prv_reload();
}

static void prv_menu_unload(Window *window) {
  menu_layer_deinit(&s_app->menu);
}

static void prv_main(void) {
  s_app = app_zalloc_check(sizeof(*s_app));
  s_app->confirm_row = -1;
  maps_service_get_summary(&s_app->sum);

  window_init(&s_app->menu_window, WINDOW_NAME("Maps"));
  window_set_window_handlers(&s_app->menu_window, &(WindowHandlers){
                                                    .load = prv_menu_load,
                                                    .appear = prv_menu_appear,
                                                    .unload = prv_menu_unload,
                                                  });
  app_window_stack_push(&s_app->menu_window, false);

  app_event_loop();

  // An app closed from the Load maps screen
  maps_service_set_allowed(false);
  app_free(s_app);
  s_app = NULL;
}

const PebbleProcessMd *maps_app_get_info(void) {
  static const PebbleProcessMdSystem s_info = {
    .common =
        {
          .main_func = prv_main,
          .uuid =
              {0x1d, 0x6a, 0x00, 0x04, 0x8f, 0x2b, 0x4c, 0x49, 0xa1, 0xb5, 0x6f, 0x6e, 0x6d, 0x61,
               0x70, 0x73},
        },
    .name = "Maps",
    .icon_resource_id = RESOURCE_ID_GENERIC_PIN_TINY,
  };

  return (const PebbleProcessMd *)&s_info;
}
