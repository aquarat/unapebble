/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "menu.h"

#include "fields.h"
#include "hr.h"
#include "mapdraw.h"
#include "nav.h"
#include "profile.h"
#include "sensors.h"
#include "strap_ui.h"

#include <stdio.h>
#include <string.h>

#include <pbl/services/clock.h>
#include <pbl/util/math.h>
#include <pbl/util/size.h>

#include <applib/app_malloc.h>
#include <applib/battery_state_service.h>
#include <applib/ui/option_menu_window.h>
#include <applib/ui/ui.h>
#include <applib/ui/vibes.h>
#include <shell/system_theme.h>

#ifdef CONFIG_SERVICE_MAPS
#include <pbl/services/maps_service.h>
#endif

// The status at the top of the menu
#define META_H      78
#define META_LINE_H 20
#define MAX_OPTIONS 8
#define TITLE_LEN   24

typedef enum MainRow {
  MainRow_Screens,
  MainRow_Strap,
  MainRow_AutoPause,
  MainRow_AutoLap,
  MainRow_Zoom,
  MainRow_Route,
  MainRow_ClearRoute,
  MainRowCount,
} MainRow;

// A screen's rows: the layout, its fields, then what moves it.
typedef enum EditRow {
  EditRow_Layout,
  EditRow_Field0,
  EditRow_Show = EditRow_Field0 + SPORT_SCREEN_MAX_FIELDS,
  EditRow_MoveUp,
  EditRow_MoveDown,
  EditRow_Remove,
  EditRowCount,
} EditRow;

typedef enum OptionKind {
  OptionKind_AutoLap,
  OptionKind_Layout,
  OptionKind_Metric,
} OptionKind;

typedef struct SportMenu {
  const SportMenuHost *host;

  Window *main_window;
  MenuLayer *main_menu;
  uint8_t main_rows[MainRowCount];
  uint8_t num_main_rows;
  //! A row waiting for a second select to confirm.
  int8_t confirm_main;

  Window *list_window;
  MenuLayer *list_menu;
  int8_t confirm_list;

  Window *edit_window;
  MenuLayer *edit_menu;
  uint8_t edit_index;
  uint8_t edit_rows[EditRowCount];
  uint8_t num_edit_rows;
  int8_t confirm_edit;

  //! Picking a metric: the field, then its group.
  Window *group_window;
  MenuLayer *group_menu;
  uint8_t field;
  SportMetricGroup group;

  OptionMenu *option;
  OptionKind option_kind;
  uint8_t num_options;
  char titles[MAX_OPTIONS][TITLE_LEN];
  SportMetric metrics[MAX_OPTIONS];
} SportMenu;

static SportMenu *s_menu;

static SportConfig *prv_cfg(void) {
  return s_menu->host->cfg;
}

static void prv_changed(void) {
  s_menu->host->changed();
}

static void prv_set_colors(MenuLayer *menu) {
  menu_layer_set_colors_follow_theme(menu);
  menu_layer_set_highlight_colors(menu, s_menu->host->accent, GColorBlack);
}

static const char *prv_unit(void) {
  return sport_metric_unit(SportMetric_Distance, s_menu->host->unit_mm);
}

static void prv_format_auto_lap(uint8_t tenths, char *buf, size_t len) {
  if (tenths == 0) {
    snprintf(buf, len, "Off");
  } else if (tenths % 10 == 0) {
    snprintf(buf, len, "Every %u %s", tenths / 10, prv_unit());
  } else {
    snprintf(buf, len, "Every %u.%u %s", tenths / 10, tenths % 10, prv_unit());
  }
}

static bool prv_map_shown(void) {
  const int map = sport_config_map_index(prv_cfg());

  return map >= 0 && !prv_cfg()->screens[map].off;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Option lists: auto-lap, layout and metric, as the system's radio lists

static uint16_t prv_option_num_rows(OptionMenu *option_menu, void *context) {
  return s_menu->num_options;
}

static void prv_option_draw_row(OptionMenu *option_menu, GContext *ctx, const Layer *cell_layer,
                                const GRect *text_frame, uint32_t row, bool selected,
                                void *context) {
  option_menu_system_draw_row(option_menu, ctx, cell_layer, text_frame, s_menu->titles[row],
                              selected, context);
}

static uint16_t prv_option_cell_height(OptionMenu *option_menu, uint16_t row, bool selected,
                                       void *context) {
  return option_menu_system_cell_height(option_menu, s_menu->titles[row], selected);
}

static void prv_option_unload(OptionMenu *option_menu, void *context) {
  option_menu_destroy(option_menu);
  if (s_menu != NULL && s_menu->option == option_menu) {
    s_menu->option = NULL;
  }
}

static void prv_reload_all(void);

static void prv_option_select(OptionMenu *option_menu, int selection, void *context) {
  SportConfig *cfg = prv_cfg();

  switch (s_menu->option_kind) {
    case OptionKind_AutoLap:
      cfg->auto_lap_tenths = sport_config_auto_lap_tenths(selection);
      break;
    case OptionKind_Layout:
      sport_screen_set_layout(&cfg->screens[s_menu->edit_index].data, (uint8_t)(selection + 1));
      break;
    case OptionKind_Metric:
      sport_screen_set_field(&cfg->screens[s_menu->edit_index].data, s_menu->field,
                             s_menu->metrics[selection]);
      // Back to the screen, past the groups
      if (s_menu->group_window != NULL) {
        app_window_stack_remove(s_menu->group_window, false);
      }
      break;
  }
  prv_changed();
  prv_reload_all();
  app_window_stack_remove(&option_menu->window, true);
}

static void prv_push_options(OptionKind kind, const char *title, int choice) {
  OptionMenu *om = option_menu_create();

  if (om == NULL) {
    return;
  }
  s_menu->option = om;
  s_menu->option_kind = kind;
  option_menu_configure(om, &(OptionMenuConfig){
                              .title = title,
                              .choice = choice,
                              .content_type = OptionMenuContentType_SingleLine,
                              .status_colors = {GColorWhite, GColorBlack},
                              .highlight_colors = {s_menu->host->accent, GColorBlack},
                              .icons_enabled = true,
                            });
  option_menu_set_colors_follow_theme(om);
  option_menu_set_highlight_colors(om, s_menu->host->accent, GColorBlack);
  option_menu_set_callbacks(om,
                            &(OptionMenuCallbacks){
                              .select = prv_option_select,
                              .get_num_rows = prv_option_num_rows,
                              .draw_row = prv_option_draw_row,
                              .get_cell_height = prv_option_cell_height,
                              .unload = prv_option_unload,
                            },
                            NULL);
  app_window_stack_push(&om->window, true);
}

static void prv_push_auto_lap(void) {
  s_menu->num_options = SPORT_CONFIG_NUM_AUTO_LAPS;
  for (int i = 0; i < SPORT_CONFIG_NUM_AUTO_LAPS; i++) {
    prv_format_auto_lap(sport_config_auto_lap_tenths(i), s_menu->titles[i], TITLE_LEN);
  }
  prv_push_options(OptionKind_AutoLap, "Auto lap",
                   sport_config_auto_lap_index(prv_cfg()->auto_lap_tenths));
}

static void prv_push_layout(void) {
  const SportScreen *s = &prv_cfg()->screens[s_menu->edit_index].data;

  s_menu->num_options = SPORT_SCREEN_MAX_FIELDS;
  for (int i = 0; i < SPORT_SCREEN_MAX_FIELDS; i++) {
    snprintf(s_menu->titles[i], TITLE_LEN, "%d field%s", i + 1, i == 0 ? "" : "s");
  }
  prv_push_options(OptionKind_Layout, "Layout", s->num_fields - 1);
}

static void prv_push_metrics(SportMetricGroup group) {
  const SportMetric current = prv_cfg()->screens[s_menu->edit_index].data.fields[s_menu->field];
  int choice = OPTION_MENU_CHOICE_NONE;

  s_menu->num_options = (uint8_t)PBL_MIN(
      sport_metric_group_members(group, s_menu->metrics, MAX_OPTIONS), MAX_OPTIONS);
  for (uint8_t i = 0; i < s_menu->num_options; i++) {
    strncpy(s_menu->titles[i], sport_metric_name(s_menu->metrics[i]), TITLE_LEN - 1);
    s_menu->titles[i][TITLE_LEN - 1] = '\0';
    if (s_menu->metrics[i] == current) {
      choice = i;
    }
  }
  prv_push_options(OptionKind_Metric, sport_metric_group_name(group), choice);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// A field's metric: its group first

static uint16_t prv_group_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return SportMetricGroupCount;
}

static void prv_group_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const SportMetric current = prv_cfg()->screens[s_menu->edit_index].data.fields[s_menu->field];
  const SportMetricGroup group = (SportMetricGroup)index->row;

  menu_cell_basic_draw(ctx, cell, sport_metric_group_name(group),
                       sport_metric_group(current) == group ? sport_metric_name(current) : NULL,
                       NULL);
}

static void prv_group_select(MenuLayer *menu, MenuIndex *index, void *context) {
  s_menu->group = (SportMetricGroup)index->row;
  prv_push_metrics(s_menu->group);
}

static void prv_group_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const SportMetric current = prv_cfg()->screens[s_menu->edit_index].data.fields[s_menu->field];

  s_menu->group_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_menu->group_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_group_num_rows,
                             .draw_row = prv_group_draw_row,
                             .select_click = prv_group_select,
                           });
  prv_set_colors(s_menu->group_menu);
  menu_layer_set_selected_index(s_menu->group_menu, MenuIndex(0, sport_metric_group(current)),
                                MenuRowAlignCenter, false);
  menu_layer_set_click_config_onto_window(s_menu->group_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_menu->group_menu));
}

static void prv_group_unload(Window *window) {
  menu_layer_destroy(s_menu->group_menu);
  s_menu->group_menu = NULL;
  window_destroy(window);
  s_menu->group_window = NULL;
}

static void prv_push_groups(uint8_t field) {
  Window *window = window_create();

  s_menu->field = field;
  s_menu->group_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_group_load,
                                       .unload = prv_group_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// A screen: its layout and fields, or the map shown or not; moving and removing it

static void prv_edit_build_rows(void) {
  const SportConfig *cfg = prv_cfg();
  const SportConfigScreen *s = &cfg->screens[s_menu->edit_index];
  uint8_t n = 0;

  if (s->kind == SportScreenKind_Data) {
    s_menu->edit_rows[n++] = EditRow_Layout;
    for (uint8_t i = 0; i < s->data.num_fields; i++) {
      s_menu->edit_rows[n++] = (uint8_t)(EditRow_Field0 + i);
    }
  } else {
    s_menu->edit_rows[n++] = EditRow_Show;
  }
  if (s_menu->edit_index > 0) {
    s_menu->edit_rows[n++] = EditRow_MoveUp;
  }
  if (s_menu->edit_index + 1 < cfg->num_screens) {
    s_menu->edit_rows[n++] = EditRow_MoveDown;
  }
  if (s->kind == SportScreenKind_Data && sport_config_num_data(cfg) > 1) {
    s_menu->edit_rows[n++] = EditRow_Remove;
  }
  s_menu->num_edit_rows = n;
}

static uint16_t prv_edit_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return s_menu->num_edit_rows;
}

// Where a field sits in its layout.
static const char *prv_field_place(uint8_t num_fields, uint8_t field) {
  static const char *const s_places[SPORT_SCREEN_MAX_FIELDS][SPORT_SCREEN_MAX_FIELDS] = {
    {"Field"},
    {"Top", "Bottom"},
    {"Top", "Middle", "Bottom"},
    {"Top", "Left", "Right", "Bottom"},
  };

  return s_places[num_fields - 1][field];
}

static void prv_edit_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const SportConfigScreen *s = &prv_cfg()->screens[s_menu->edit_index];
  const uint8_t row = s_menu->edit_rows[index->row];
  const char *title = "";
  const char *sub = NULL;
  char buf[TITLE_LEN];

  switch (row) {
    case EditRow_Layout:
      title = "Layout";
      snprintf(buf, sizeof(buf), "%u field%s", s->data.num_fields,
               s->data.num_fields == 1 ? "" : "s");
      sub = buf;
      break;
    case EditRow_Show:
      title = "Show the map";
      sub = s->off ? "Off" : "On";
      break;
    case EditRow_MoveUp:
      title = "Move up";
      break;
    case EditRow_MoveDown:
      title = "Move down";
      break;
    case EditRow_Remove:
      title = "Remove";
      sub = s_menu->confirm_edit == (int8_t)index->row ? "SELECT again: remove" : NULL;
      break;
    default: {
      const uint8_t f = (uint8_t)(row - EditRow_Field0);
      title = prv_field_place(s->data.num_fields, f);
      sub = sport_metric_name(s->data.fields[f]);
      break;
    }
  }
  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void prv_edit_select(MenuLayer *menu, MenuIndex *index, void *context) {
  SportConfig *cfg = prv_cfg();
  const uint8_t row = s_menu->edit_rows[index->row];
  const int8_t confirm = s_menu->confirm_edit;

  s_menu->confirm_edit = -1;
  switch (row) {
    case EditRow_Layout:
      prv_push_layout();
      return;
    case EditRow_Show:
      cfg->screens[s_menu->edit_index].off = !cfg->screens[s_menu->edit_index].off;
      break;
    case EditRow_MoveUp:
    case EditRow_MoveDown:
      s_menu->edit_index =
          sport_config_move(cfg, s_menu->edit_index, row == EditRow_MoveUp ? -1 : 1);
      break;
    case EditRow_Remove:
      if (confirm != (int8_t)index->row) {
        s_menu->confirm_edit = (int8_t)index->row;
        menu_layer_reload_data(menu);
        return;
      }
      if (sport_config_remove(cfg, s_menu->edit_index)) {
        vibes_short_pulse();
        prv_changed();
        prv_reload_all();
        app_window_stack_remove(s_menu->edit_window, true);
      }
      return;
    default:
      prv_push_groups((uint8_t)(row - EditRow_Field0));
      return;
  }
  prv_changed();
  prv_reload_all();
  // The row moved with it stays selected
  for (uint8_t i = 0; i < s_menu->num_edit_rows; i++) {
    if (s_menu->edit_rows[i] == row) {
      menu_layer_set_selected_index(menu, MenuIndex(0, i), MenuRowAlignCenter, false);
      break;
    }
  }
}

static void prv_edit_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_menu->confirm_edit = -1;
  prv_edit_build_rows();
  s_menu->edit_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_menu->edit_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_edit_num_rows,
                             .draw_row = prv_edit_draw_row,
                             .select_click = prv_edit_select,
                           });
  prv_set_colors(s_menu->edit_menu);
  menu_layer_set_click_config_onto_window(s_menu->edit_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_menu->edit_menu));
}

static void prv_edit_unload(Window *window) {
  menu_layer_destroy(s_menu->edit_menu);
  s_menu->edit_menu = NULL;
  window_destroy(window);
  s_menu->edit_window = NULL;
}

static void prv_push_edit(uint8_t index) {
  Window *window = window_create();

  s_menu->edit_index = index;
  s_menu->edit_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_edit_load,
                                       .unload = prv_edit_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// The data screens and the map, in order; adding one; the defaults

enum {
  ListRow_Add,
  ListRow_Reset,
};

static uint16_t prv_list_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  const SportConfig *cfg = prv_cfg();

  return cfg->num_screens + (cfg->num_screens < SPORT_CONFIG_MAX_SCREENS ? 2 : 1);
}

// What the row past the screens is.
static int prv_list_extra(uint16_t row) {
  const SportConfig *cfg = prv_cfg();

  if (row < cfg->num_screens) {
    return -1;
  }
  if (cfg->num_screens < SPORT_CONFIG_MAX_SCREENS && row == cfg->num_screens) {
    return ListRow_Add;
  }
  return ListRow_Reset;
}

static void prv_screen_summary(const SportScreen *s, char *buf, size_t len) {
  size_t n = 0;

  buf[0] = '\0';
  for (uint8_t i = 0; i < s->num_fields && n + 1 < len; i++) {
    n += (size_t)snprintf(&buf[n], len - n, "%s%s", i ? ", " : "", sport_metric_name(s->fields[i]));
  }
}

static void prv_list_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const SportConfig *cfg = prv_cfg();
  const int extra = prv_list_extra(index->row);
  char title[16];
  char sub[64];

  if (extra == ListRow_Add) {
    menu_cell_basic_draw(ctx, cell, "Add a screen", NULL, NULL);
    return;
  }
  if (extra == ListRow_Reset) {
    menu_cell_basic_draw(ctx, cell, "Reset to defaults",
                         s_menu->confirm_list == (int8_t)index->row ? "SELECT again: reset" : NULL,
                         NULL);
    return;
  }

  const SportConfigScreen *s = &cfg->screens[index->row];
  if (s->kind == SportScreenKind_Map) {
    menu_cell_basic_draw(ctx, cell, "Map", s->off ? "Off" : "On", NULL);
    return;
  }
  // Data screens by their number among the data screens
  uint8_t number = 1;
  for (uint16_t i = 0; i < index->row; i++) {
    number += cfg->screens[i].kind == SportScreenKind_Data ? 1 : 0;
  }
  snprintf(title, sizeof(title), "Screen %u", number);
  prv_screen_summary(&s->data, sub, sizeof(sub));
  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void prv_list_select(MenuLayer *menu, MenuIndex *index, void *context) {
  SportConfig *cfg = prv_cfg();
  const int extra = prv_list_extra(index->row);
  const int8_t confirm = s_menu->confirm_list;

  s_menu->confirm_list = -1;
  if (extra < 0) {
    prv_push_edit((uint8_t)index->row);
    return;
  }
  if (extra == ListRow_Reset) {
    if (confirm != (int8_t)index->row) {
      s_menu->confirm_list = (int8_t)index->row;
      menu_layer_reload_data(menu);
      return;
    }
    s_menu->host->reset_screens();
    vibes_short_pulse();
    prv_reload_all();
    menu_layer_set_selected_index(menu, MenuIndex(0, 0), MenuRowAlignCenter, false);
    return;
  }

  // A new screen at the end: three fields, speed rather than pace where the sport shows speeds
  SportScreen screen = {};
  sport_screen_set_layout(&screen, 3);
  if (!s_menu->host->pace) {
    for (uint8_t i = 0; i < screen.num_fields; i++) {
      if (screen.fields[i] == SportMetric_Pace) {
        screen.fields[i] = SportMetric_Speed;
      }
    }
  }
  const uint8_t at = cfg->num_screens;
  if (sport_config_insert(cfg, at, &screen)) {
    prv_changed();
    prv_reload_all();
    menu_layer_set_selected_index(menu, MenuIndex(0, at), MenuRowAlignCenter, false);
    prv_push_edit(at);
  }
}

static void prv_list_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_menu->confirm_list = -1;
  s_menu->list_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_menu->list_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_list_num_rows,
                             .draw_row = prv_list_draw_row,
                             .select_click = prv_list_select,
                           });
  prv_set_colors(s_menu->list_menu);
  menu_layer_set_click_config_onto_window(s_menu->list_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_menu->list_menu));
}

static void prv_list_unload(Window *window) {
  menu_layer_destroy(s_menu->list_menu);
  s_menu->list_menu = NULL;
  window_destroy(window);
  s_menu->list_window = NULL;
}

static void prv_push_list(void) {
  Window *window = window_create();

  s_menu->list_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_list_load,
                                       .unload = prv_list_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// The menu: the status on top, then the settings

static bool prv_route_stored(const char **name) {
#ifdef CONFIG_SERVICE_MAPS
  return sport_nav_has_route(name);
#else
  return false;
#endif
}

static void prv_main_build_rows(void) {
  uint8_t n = 0;

  s_menu->main_rows[n++] = MainRow_Screens;
#ifdef CONFIG_SERVICE_HR_STRAP
  if (s_menu->host->sensors & SportSensor_Hr) {
    s_menu->main_rows[n++] = MainRow_Strap;
  }
#endif
  s_menu->main_rows[n++] = MainRow_AutoPause;
  s_menu->main_rows[n++] = MainRow_AutoLap;
  if (s_menu->host->active() && prv_map_shown()) {
    s_menu->main_rows[n++] = MainRow_Zoom;
  }
  if (prv_route_stored(NULL)) {
    s_menu->main_rows[n++] = MainRow_Route;
    s_menu->main_rows[n++] = MainRow_ClearRoute;
  }
  s_menu->num_main_rows = n;
}

static void prv_reload_all(void) {
  if (s_menu->main_menu != NULL) {
    prv_main_build_rows();
    menu_layer_reload_data(s_menu->main_menu);
  }
  if (s_menu->list_menu != NULL) {
    menu_layer_reload_data(s_menu->list_menu);
  }
  if (s_menu->edit_menu != NULL) {
    prv_edit_build_rows();
    menu_layer_reload_data(s_menu->edit_menu);
  }
}

static int16_t prv_main_header_height(MenuLayer *menu, uint16_t section, void *context) {
  return META_H;
}

// Text centred in a line of the status, from a horizontal centre.
static void prv_meta_text(GContext *ctx, const char *text, const char *font, GColor color,
                          int16_t x, int16_t y, int16_t w) {
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, text, fonts_get_system_font(font), GRect(x, y, w, META_LINE_H + 4),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL);
}

static int16_t prv_text_width(GContext *ctx, const char *text, const char *font) {
  return graphics_text_layout_get_max_used_size(
             ctx, text, fonts_get_system_font(font), GRect(0, 0, 200, META_LINE_H + 4),
             GTextOverflowModeTrailingEllipsis, GTextAlignmentLeft, NULL)
      .w;
}

static void prv_draw_battery(GContext *ctx, GColor fg, GPoint at, const BatteryChargeState *b) {
  const GRect body = GRect(at.x, at.y, 20, 10);
  const int16_t fill = (int16_t)((16 * PBL_MIN(b->charge_percent, 100)) / 100);

  graphics_context_set_stroke_color(ctx, fg);
  graphics_context_set_stroke_width(ctx, 1);
  graphics_draw_rect(ctx, &body);
  graphics_context_set_fill_color(ctx, fg);
  graphics_fill_rect(ctx, &GRect(at.x + 20, at.y + 3, 2, 4));
  graphics_context_set_fill_color(
      ctx, b->charge_percent <= 20 ? PBL_IF_COLOR_ELSE(GColorRed, fg)
                                   : (b->is_charging ? PBL_IF_COLOR_ELSE(GColorGreen, fg) : fg));
  graphics_fill_rect(ctx, &GRect(at.x + 2, at.y + 2, PBL_MAX(fill, 1), 6));
}

static void prv_draw_bars(GContext *ctx, GColor on, GColor off, GPoint at, uint8_t bars) {
  for (uint8_t i = 0; i < SPORT_GNSS_MAX_BARS; i++) {
    const int16_t h = (int16_t)(4 + 3 * i);
    graphics_context_set_fill_color(ctx, i < bars ? on : off);
    graphics_fill_rect(ctx, &GRect(at.x + 5 * i, at.y + 13 - h, 4, h));
  }
}

static void prv_main_draw_header(GContext *ctx, const Layer *cell, uint16_t section,
                                 void *context) {
  const GRect bounds = layer_get_bounds_by_value(cell);
  const GColor fg = system_theme_get_fg_color();
  const bool dark = gcolor_equal(system_theme_get_bg_color(), GColorBlack);
  const GColor green = PBL_IF_COLOR_ELSE(dark ? GColorGreen : GColorIslamicGreen, fg);
  const GColor yellow = PBL_IF_COLOR_ELSE(dark ? GColorChromeYellow : GColorWindsorTan, fg);
  const GColor grey = PBL_IF_COLOR_ELSE(dark ? GColorLightGray : GColorDarkGray, fg);
  const SportSensorsStatus st = sport_sensors_get_status();
  const BatteryChargeState battery = battery_state_service_peek();
  const int16_t cx = (int16_t)(bounds.size.w / 2);
  int16_t y = 2;
  char a[32];
  char b[32];

  // The time and the battery
  clock_copy_time_string(a, sizeof(a));
  // Without AM or PM: the top of the circle is narrow
  char *space = strchr(a, ' ');
  if (space != NULL) {
    *space = '\0';
  }
  snprintf(b, sizeof(b), "%u%%", battery.charge_percent);
  {
    const int16_t wa = prv_text_width(ctx, a, FONT_KEY_GOTHIC_18_BOLD);
    const int16_t wb = prv_text_width(ctx, b, FONT_KEY_GOTHIC_18_BOLD);
    const int16_t x = (int16_t)(cx - (wa + 10 + 24 + wb) / 2);
    prv_meta_text(ctx, a, FONT_KEY_GOTHIC_18_BOLD, fg, x, y - 4, wa + 2);
    prv_draw_battery(ctx, fg, GPoint(x + wa + 10, y + 3), &battery);
    prv_meta_text(ctx, b, FONT_KEY_GOTHIC_18_BOLD, fg, (int16_t)(x + wa + 10 + 24), y - 4, wb + 2);
  }
  y += 19;

  // GPS: its state and quality, then the satellites and HDOP
  {
    GColor color = grey;
    uint8_t bars = 0;
    if (!(s_menu->host->sensors & SportSensor_Gnss)) {
      snprintf(a, sizeof(a), "No GPS");
    } else if (s_menu->host->gnss_off() || st.gnss == SportGnssStatus_None) {
      snprintf(a, sizeof(a), "GPS off");
    } else if (st.gnss == SportGnssStatus_Searching) {
      color = yellow;
      if (st.sats_in_view > 0) {
        snprintf(a, sizeof(a), "GPS searching, %u/%u", st.sats, st.sats_in_view);
      } else {
        snprintf(a, sizeof(a), "GPS searching, %u", st.sats);
      }
    } else {
      bars = sport_gnss_bars(true, st.sats, st.hdop_x10);
      color = bars >= 2 ? green : yellow;
      if (st.hdop_x10 > 0) {
        snprintf(a, sizeof(a), "GPS %u sats, HDOP %u.%u", st.sats, st.hdop_x10 / 10,
                 st.hdop_x10 % 10);
      } else {
        snprintf(a, sizeof(a), "GPS %u sats", st.sats);
      }
    }
    const bool show_bars = st.gnss != SportGnssStatus_None && !s_menu->host->gnss_off() &&
                           (s_menu->host->sensors & SportSensor_Gnss);
    const int16_t wa = prv_text_width(ctx, a, FONT_KEY_GOTHIC_14_BOLD);
    const int16_t wbars = show_bars ? 5 * SPORT_GNSS_MAX_BARS + 3 : 0;
    const int16_t x = (int16_t)(cx - (wbars + wa) / 2);
    if (show_bars) {
      prv_draw_bars(ctx, color, PBL_IF_COLOR_ELSE(GColorDarkGray, GColorLightGray), GPoint(x, y),
                    bars);
    }
    prv_meta_text(ctx, a, FONT_KEY_GOTHIC_14_BOLD, color, (int16_t)(x + wbars), y - 2, wa + 2);
    y += 17;
  }

  // Heart rate: the wrist, then the strap
  if (s_menu->host->sensors & SportSensor_Hr) {
    GColor color = grey;
    switch (st.wrist) {
      case SportWristStatus_On:
        snprintf(a, sizeof(a), "Wrist  %u bpm", st.wrist_bpm);
        color = green;
        break;
      case SportWristStatus_NoReading:
        snprintf(a, sizeof(a), "Wrist: no reading");
        color = yellow;
        break;
      case SportWristStatus_Idle:
        snprintf(a, sizeof(a), "Wrist: reads at the start");
        break;
      default:
        snprintf(a, sizeof(a), "Wrist heart rate off");
        break;
    }
    const int16_t wa = prv_text_width(ctx, a, FONT_KEY_GOTHIC_14_BOLD);
    prv_meta_text(ctx, a, FONT_KEY_GOTHIC_14_BOLD, color, (int16_t)(cx - wa / 2), y - 2, wa + 2);
    y += 16;

#ifdef CONFIG_SERVICE_HR_STRAP
    color = grey;
    switch (st.strap) {
      case SportStrapStatus_Connected:
        if (st.strap_contact == SportStrapContact_No) {
          snprintf(a, sizeof(a), "%s: no contact", st.strap_name);
          color = yellow;
        } else if (st.strap_bpm > 0) {
          snprintf(a, sizeof(a), "%s  %u bpm", st.strap_name, st.strap_bpm);
          color = green;
        } else {
          snprintf(a, sizeof(a), "%s connected", st.strap_name);
          color = green;
        }
        break;
      case SportStrapStatus_Searching:
        snprintf(a, sizeof(a), "Strap: looking for it");
        break;
      default:
        snprintf(a, sizeof(a), "No strap paired");
        break;
    }
    const int16_t ws = prv_text_width(ctx, a, FONT_KEY_GOTHIC_14_BOLD);
    prv_meta_text(ctx, a, FONT_KEY_GOTHIC_14_BOLD, color, (int16_t)(cx - ws / 2), y - 2, ws + 2);
#endif
  }
}

static uint16_t prv_main_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return s_menu->num_main_rows;
}

static void prv_main_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  const SportConfig *cfg = prv_cfg();
  const uint8_t row = s_menu->main_rows[index->row];
  const char *title = "";
  const char *sub = NULL;
  char buf[40];

  switch (row) {
    case MainRow_Screens:
      title = "Data screens";
      snprintf(buf, sizeof(buf), "%u screens, map %s", sport_config_num_data(cfg),
               prv_map_shown() ? "on" : "off");
      sub = buf;
      break;
    case MainRow_Strap: {
      const SportSensorsStatus st = sport_sensors_get_status();
      title = "Heart rate strap";
      sub = st.strap == SportStrapStatus_Connected   ? st.strap_name
            : st.strap == SportStrapStatus_Searching ? "Paired, not connected"
                                                     : "Pair or forget";
      break;
    }
    case MainRow_AutoPause:
      title = "Auto pause";
      sub = cfg->auto_pause ? "On" : "Off";
      break;
    case MainRow_AutoLap:
      title = "Auto lap";
      prv_format_auto_lap(cfg->auto_lap_tenths, buf, sizeof(buf));
      sub = buf;
      break;
    case MainRow_Zoom:
      title = "Zoom the map";
      snprintf(buf, sizeof(buf), "%u m a pixel", g_sport_map_scales_m[sport_nav_get_scale()]);
      sub = buf;
      break;
    case MainRow_Route: {
      const char *name = "";
      prv_route_stored(&name);
      title = cfg->route_off ? "Route hidden" : "Route shown";
      sub = name[0] != '\0' ? name : NULL;
      break;
    }
    case MainRow_ClearRoute:
      title = "Clear the route";
      sub = s_menu->confirm_main == (int8_t)index->row ? "SELECT again: delete it" : NULL;
      break;
  }
  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void prv_main_select(MenuLayer *menu, MenuIndex *index, void *context) {
  SportConfig *cfg = prv_cfg();
  const uint8_t row = s_menu->main_rows[index->row];
  const int8_t confirm = s_menu->confirm_main;

  s_menu->confirm_main = -1;
  switch (row) {
    case MainRow_Screens:
      prv_push_list();
      return;
    case MainRow_Strap:
#ifdef CONFIG_SERVICE_HR_STRAP
      sport_strap_ui_push(s_menu->host->accent);
#endif
      return;
    case MainRow_AutoPause:
      cfg->auto_pause = !cfg->auto_pause;
      break;
    case MainRow_AutoLap:
      prv_push_auto_lap();
      return;
    case MainRow_Zoom:
      s_menu->host->zoom();
      return;
    case MainRow_Route:
      cfg->route_off = !cfg->route_off;
      break;
    case MainRow_ClearRoute:
      if (confirm != (int8_t)index->row) {
        s_menu->confirm_main = (int8_t)index->row;
        menu_layer_reload_data(menu);
        return;
      }
#ifdef CONFIG_SERVICE_MAPS
      if (maps_service_delete(MapsKind_Route) == MapsStatus_Ok) {
        vibes_short_pulse();
      }
      sport_nav_refresh();
#endif
      prv_reload_all();
      menu_layer_set_selected_index(menu, MenuIndex(0, 0), MenuRowAlignCenter, false);
      return;
  }
  prv_changed();
  prv_reload_all();
}

static void prv_main_appear(Window *window) {
  prv_reload_all();
}

static void prv_main_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_menu->confirm_main = -1;
  prv_main_build_rows();
  s_menu->main_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_menu->main_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_main_num_rows,
                             .get_header_height = prv_main_header_height,
                             .draw_header = prv_main_draw_header,
                             .draw_row = prv_main_draw_row,
                             .select_click = prv_main_select,
                           });
  prv_set_colors(s_menu->main_menu);
  menu_layer_set_click_config_onto_window(s_menu->main_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_menu->main_menu));
}

static void prv_main_unload(Window *window) {
  menu_layer_destroy(s_menu->main_menu);
  s_menu->main_menu = NULL;
  window_destroy(window);
  s_menu->main_window = NULL;
  app_free(s_menu);
  s_menu = NULL;
}

void sport_menu_push(const SportMenuHost *host) {
  Window *window;

  if (s_menu != NULL) {
    return;
  }
  s_menu = app_zalloc_check(sizeof(*s_menu));
  s_menu->host = host;
  window = window_create();
  s_menu->main_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_main_load,
                                       .appear = prv_main_appear,
                                       .unload = prv_main_unload,
                                     });
  app_window_stack_push(window, true);
}

void sport_menu_close(void) {
  if (s_menu == NULL) {
    return;
  }
  // From the top down; the menu's own window last, which frees the menu
  if (s_menu->option != NULL) {
    app_window_stack_remove(&s_menu->option->window, false);
  }
  if (s_menu->group_window != NULL) {
    app_window_stack_remove(s_menu->group_window, false);
  }
  if (s_menu->edit_window != NULL) {
    app_window_stack_remove(s_menu->edit_window, false);
  }
  if (s_menu->list_window != NULL) {
    app_window_stack_remove(s_menu->list_window, false);
  }
  sport_strap_ui_close();
  app_window_stack_remove(s_menu->main_window, true);
}

bool sport_menu_is_open(void) {
  return s_menu != NULL;
}

void sport_menu_tick(void) {
  if (s_menu != NULL && s_menu->main_menu != NULL) {
    layer_mark_dirty(menu_layer_get_layer(s_menu->main_menu));
  }
}
