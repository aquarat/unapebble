/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Heart rate straps, from the Sport menu: the straps remembered, forgetting one, and pairing
// one from a scan of the straps around, by name and signal.

#include "strap_ui.h"

#ifdef CONFIG_SERVICE_HR_STRAP

#include <stdio.h>
#include <string.h>

#include <pbl/services/hr_strap.h>
#include <pbl/util/math.h>

#include <applib/app_malloc.h>
#include <applib/app_timer.h>
#include <applib/ui/ui.h>
#include <applib/ui/vibes.h>

#define REFRESH_MS 1000

typedef struct StrapUi {
  GColor accent;
  Window *list_window;
  MenuLayer *list_menu;
  HrStrapDevice remembered[HR_STRAP_MAX_REMEMBERED];
  uint8_t num_remembered;
  //! A remembered strap selected once: a second select forgets it.
  int8_t confirm_forget;

  Window *scan_window;
  MenuLayer *scan_menu;
  AppTimer *scan_timer;
  HrStrapDevice found[HR_STRAP_MAX_FOUND];
  uint8_t num_found;
} StrapUi;

static StrapUi *s_ui;

static void prv_reload_remembered(void) {
  s_ui->num_remembered = (uint8_t)PBL_MIN(
      hr_strap_get_remembered(s_ui->remembered, HR_STRAP_MAX_REMEMBERED), HR_STRAP_MAX_REMEMBERED);
  s_ui->confirm_forget = -1;
}

static void prv_device_subtitle(const HrStrapDevice *d, char *buf, size_t len) {
  snprintf(buf, len, "%02X:%02X:%02X:%02X:%02X:%02X", d->addr.val[5], d->addr.val[4],
           d->addr.val[3], d->addr.val[2], d->addr.val[1], d->addr.val[0]);
}

// --- Scan --------------------------------------------------------------------------------------

static void prv_reload_found(void) {
  HrStrapDevice all[HR_STRAP_MAX_FOUND];
  const size_t n = PBL_MIN(hr_strap_scan_results(all, HR_STRAP_MAX_FOUND), HR_STRAP_MAX_FOUND);

  // Heart rate straps only: they come first
  s_ui->num_found = 0;
  for (size_t i = 0; i < n && all[i].hrs; i++) {
    s_ui->found[s_ui->num_found++] = all[i];
  }
}

static void prv_scan_timer_cb(void *data) {
  s_ui->scan_timer = app_timer_register(REFRESH_MS, prv_scan_timer_cb, NULL);
  prv_reload_found();
  menu_layer_reload_data(s_ui->scan_menu);
}

static uint16_t prv_scan_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return s_ui->num_found > 0 ? s_ui->num_found : 1;
}

static void prv_scan_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  char sub[32];

  if (s_ui->num_found == 0) {
    menu_cell_basic_draw(ctx, cell, "Searching...", "Wear the strap", NULL);
    return;
  }

  const HrStrapDevice *d = &s_ui->found[index->row];
  snprintf(sub, sizeof(sub), "%d dBm%s", d->rssi, d->remembered ? ", paired" : "");
  menu_cell_basic_draw(ctx, cell, d->name[0] != '\0' ? d->name : "Heart rate strap", sub, NULL);
}

static void prv_scan_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (s_ui->num_found == 0) {
    return;
  }
  if (hr_strap_remember(&s_ui->found[index->row]) != 0) {
    vibes_double_pulse();
    return;
  }
  vibes_short_pulse();
  app_window_stack_remove(s_ui->scan_window, true);
}

static void prv_scan_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_ui->scan_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_ui->scan_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_scan_num_rows,
                             .draw_row = prv_scan_draw_row,
                             .select_click = prv_scan_select,
                           });
  menu_layer_set_highlight_colors(s_ui->scan_menu, s_ui->accent, GColorBlack);
  menu_layer_set_click_config_onto_window(s_ui->scan_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_ui->scan_menu));

  s_ui->num_found = 0;
  (void)hr_strap_scan_start(true);
  s_ui->scan_timer = app_timer_register(REFRESH_MS, prv_scan_timer_cb, NULL);
}

static void prv_scan_unload(Window *window) {
  hr_strap_scan_stop();
  app_timer_cancel(s_ui->scan_timer);
  s_ui->scan_timer = NULL;
  menu_layer_destroy(s_ui->scan_menu);
  s_ui->scan_menu = NULL;
  window_destroy(window);
  s_ui->scan_window = NULL;
}

static void prv_push_scan(void) {
  Window *window = window_create();

  s_ui->scan_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_scan_load,
                                       .unload = prv_scan_unload,
                                     });
  app_window_stack_push(window, true);
}

// --- The straps remembered ---------------------------------------------------------------------

enum {
  ListSection_Pair,
  ListSection_Remembered,
  ListSectionCount,
};

static uint16_t prv_list_num_sections(MenuLayer *menu, void *context) {
  return ListSectionCount;
}

static uint16_t prv_list_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return section == ListSection_Pair ? 1 : s_ui->num_remembered;
}

static int16_t prv_list_header_height(MenuLayer *menu, uint16_t section, void *context) {
  return section == ListSection_Remembered && s_ui->num_remembered > 0
             ? MENU_CELL_BASIC_HEADER_HEIGHT
             : 0;
}

static void prv_list_draw_header(GContext *ctx, const Layer *cell, uint16_t section,
                                 void *context) {
  if (section == ListSection_Remembered) {
    menu_cell_basic_header_draw(ctx, cell, "Paired");
  }
}

static void prv_list_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  char sub[24];

  if (index->section == ListSection_Pair) {
    menu_cell_basic_draw(ctx, cell, "Pair a strap", "Scan for straps", NULL);
    return;
  }

  const HrStrapDevice *d = &s_ui->remembered[index->row];
  if (s_ui->confirm_forget == index->row) {
    snprintf(sub, sizeof(sub), "SELECT: forget it");
  } else {
    prv_device_subtitle(d, sub, sizeof(sub));
  }
  menu_cell_basic_draw(ctx, cell, d->name, sub, NULL);
}

static void prv_list_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (index->section == ListSection_Pair) {
    prv_push_scan();
    return;
  }
  if (s_ui->confirm_forget != index->row) {
    s_ui->confirm_forget = (int8_t)index->row;
    menu_layer_reload_data(menu);
    return;
  }
  (void)hr_strap_forget(&s_ui->remembered[index->row].addr);
  vibes_short_pulse();
  prv_reload_remembered();
  menu_layer_set_selected_index(menu, MenuIndex(ListSection_Pair, 0), MenuRowAlignCenter, false);
  menu_layer_reload_data(menu);
}

static void prv_list_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  prv_reload_remembered();
  s_ui->list_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_ui->list_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_sections = prv_list_num_sections,
                             .get_num_rows = prv_list_num_rows,
                             .get_header_height = prv_list_header_height,
                             .draw_header = prv_list_draw_header,
                             .draw_row = prv_list_draw_row,
                             .select_click = prv_list_select,
                           });
  menu_layer_set_highlight_colors(s_ui->list_menu, s_ui->accent, GColorBlack);
  menu_layer_set_click_config_onto_window(s_ui->list_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_ui->list_menu));
}

static void prv_list_appear(Window *window) {
  prv_reload_remembered();
  menu_layer_reload_data(s_ui->list_menu);
}

static void prv_list_unload(Window *window) {
  menu_layer_destroy(s_ui->list_menu);
  window_destroy(window);
  app_free(s_ui);
  s_ui = NULL;
}

void sport_strap_ui_push(GColor accent) {
  Window *window;

  if (s_ui != NULL) {
    return;
  }
  s_ui = app_zalloc_check(sizeof(*s_ui));
  s_ui->accent = accent;
  window = window_create();
  s_ui->list_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_list_load,
                                       .appear = prv_list_appear,
                                       .unload = prv_list_unload,
                                     });
  app_window_stack_push(window, true);
}

void sport_strap_ui_close(void) {
  if (s_ui == NULL) {
    return;
  }
  if (s_ui->scan_window != NULL) {
    app_window_stack_remove(s_ui->scan_window, false);
  }
  // Frees the rest
  app_window_stack_remove(s_ui->list_window, false);
}

#else

void sport_strap_ui_push(GColor accent) {
}

void sport_strap_ui_close(void) {
}

#endif
