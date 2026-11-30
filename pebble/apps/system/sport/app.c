/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "config.h"
#include "engine.h"
#include "fields.h"
#include "mapdraw.h"
#include "menu.h"
#include "nav.h"
#include "profile.h"
#include "recorder.h"
#include "sensors.h"
#include "store.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <pbl/kernel/time.h>
#include <pbl/logging/logging.h>
#include <pbl/services/activity/hr_util.h>
#include <pbl/services/activity/workout_service.h>
#include <pbl/services/clock.h>
#include <pbl/services/time.h>
#include <pbl/util/math.h>
#include <pbl/util/size.h>

#include <applib/app.h>
#include <applib/app_light.h>
#include <applib/app_malloc.h>
#include <applib/tick_timer_service.h>
#include <applib/ui/ui.h>
#include <applib/ui/vibes.h>
#include <shell/prefs.h>

#define COUNTDOWN_S  3
#define LAP_POPUP_MS 5000
// The ready screen gives up acquiring after this long.
#define READY_GNSS_TIMEOUT_S 600
// An unfinished activity is offered for resuming this long after its last record.
#define RESUME_WINDOW_S 1800
// A time record from the GNSS this often.
#define TIME_RECORD_INTERVAL_S 600
// Unfinished activities looked at.
#define MAX_LISTED 64
#define STATUS_H   22
// Round displays: keep everything inside a centred circle this wide.
#define ROUND_SAFE_DIAMETER 220
#define FIELD_LABEL_H       18
// Round displays: the status line starts where the circle is wide enough for it.
#define STATUS_TOP PBL_IF_ROUND_ELSE(16, 0)

typedef enum SportPhase {
  SportPhase_Ready,
  SportPhase_Countdown,
  SportPhase_Active,
  SportPhase_Done,
} SportPhase;

typedef struct SportApp {
  const SportProfile *profile;
  //! The screens and settings, from the menu.
  SportConfig cfg;
  SportMenuHost menu_host;
  SportEngine engine;
  SportFieldContext fields;
  SportPhase phase;
  uint8_t countdown;
  //! The screen shown, among those shown.
  uint8_t screen;
  //! Up and Down zoom the map until Back.
  bool zoom_mode;
  bool start_anyway;
  bool had_fix;
  bool workout;
  //! The Workout app has the one workout there is: no start.
  bool workout_busy;
  bool saved;
  //! Seconds the ready screen has acquired; the GNSS off after READY_GNSS_TIMEOUT_S.
  uint16_t ready_s;
  bool gnss_off;
  //! An unfinished activity of this sport to resume.
  bool resume_offered;
  uint32_t resume_start;
  //! A time record was written, at this time of the activity.
  bool time_recorded;
  uint32_t time_recorded_s;

  Window *ready_window;
  Layer *ready_layer;
  Window *active_window;
  Layer *active_layer;
  Window *pause_window;
  MenuLayer *pause_menu;
  Window *summary_window;
  MenuLayer *summary_menu;

  AppTimer *popup_timer;
  SportLap popup_lap;
} SportApp;

static SportApp *s_app;

static GColor prv_accent(void) {
  return PBL_IF_COLOR_ELSE((GColor){.argb = s_app->profile->accent_argb8}, GColorWhite);
}

// The screens shown, in the order the menu set.
static uint8_t prv_num_screens(void) {
  return sport_config_num_shown(&s_app->cfg);
}

static const SportConfigScreen *prv_current_screen(void) {
  const int i = sport_config_shown(&s_app->cfg, s_app->screen);

  return &s_app->cfg.screens[i >= 0 ? i : 0];
}

static bool prv_on_map(void) {
  return prv_current_screen()->kind == SportScreenKind_Map;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Layout

// Area the content may use: the screen, or the centred circle on round displays.
static GRect prv_safe_rect(GRect bounds) {
#if PBL_ROUND
  const int16_t d = PBL_MIN(ROUND_SAFE_DIAMETER, PBL_MIN(bounds.size.w, bounds.size.h));
  return GRect(bounds.origin.x + (bounds.size.w - d) / 2, bounds.origin.y + (bounds.size.h - d) / 2,
               d, d);
#else
  return bounds;
#endif
}

// Width available for a band of the safe area between y0 and y1.
static GRect prv_band(GRect safe, int16_t y0, int16_t y1) {
#if PBL_ROUND
  const int32_t r = safe.size.w / 2;
  const int32_t cy = safe.origin.y + r;
  const int32_t dy = PBL_MAX(PBL_ABS(y0 - cy), PBL_ABS(y1 - cy));
  const int32_t half = dy >= r ? 0 : integer_sqrt(r * r - dy * dy);
  const int16_t x = (int16_t)(safe.origin.x + r - half);
  return GRect(x, y0, (int16_t)(2 * half), y1 - y0);
#else
  return GRect(safe.origin.x, y0, safe.size.w, y1 - y0);
#endif
}

static const char *const s_value_fonts[] = {
  FONT_KEY_LECO_60_NUMBERS_AM_PM,      FONT_KEY_LECO_42_NUMBERS,
  FONT_KEY_LECO_36_BOLD_NUMBERS,       FONT_KEY_LECO_32_BOLD_NUMBERS,
  FONT_KEY_LECO_26_BOLD_NUMBERS_AM_PM, FONT_KEY_LECO_20_BOLD_NUMBERS,
};

// Draw a value with the largest font that fits the box.
static void prv_draw_value(GContext *ctx, const char *text, GRect box) {
  GFont font = NULL;
  int16_t h = 0;

  for (size_t i = 0; i < PBL_ARRAY_SIZE(s_value_fonts); i++) {
    font = fonts_get_system_font(s_value_fonts[i]);
    h = (int16_t)fonts_get_font_height(font);
    const GSize size = graphics_text_layout_get_max_used_size(
        ctx, text, font, GRect(0, 0, 1000, 200), GTextOverflowModeFill, GTextAlignmentCenter, NULL);
    if (h <= box.size.h && size.w <= box.size.w - 4) {
      break;
    }
  }

  // LECO glyphs sit low in their line: centre on the digits, not the line.
  const int16_t y = (int16_t)(box.origin.y + (box.size.h - h) / 2 - h / 8);
  graphics_draw_text(ctx, text, font, GRect(box.origin.x, y, box.size.w, h + 8),
                     GTextOverflowModeFill, GTextAlignmentCenter, NULL);
}

static void prv_draw_field(GContext *ctx, SportMetric metric, GRect band) {
  char label[24];
  char value[16];
  const char *unit = sport_metric_unit(metric, s_app->fields.unit_mm);

  // A half-width field of four: the label alone
  const bool narrow = band.size.w < 120;

  snprintf(label, sizeof(label), "%s%s%s", sport_metric_label(metric),
           unit[0] && !narrow ? " " : "", narrow ? "" : unit);
  // Which heart rate is live
  if (metric == SportMetric_HeartRate && s_app->fields.has_hr && !narrow) {
    const size_t n = strlen(label);
    snprintf(&label[n], sizeof(label) - n, "  %s",
             s_app->fields.hr_source == SportHrSource_Strap ? "STRAP" : "WRIST");
  }
  sport_metric_format(metric, &s_app->fields, value, sizeof(value));

  graphics_context_set_text_color(ctx, prv_accent());
  graphics_draw_text(ctx, label, fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD),
                     GRect(band.origin.x, band.origin.y - 2, band.size.w, FIELD_LABEL_H),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  graphics_context_set_text_color(ctx, GColorWhite);
  prv_draw_value(ctx, value,
                 GRect(band.origin.x, band.origin.y + FIELD_LABEL_H - 4, band.size.w,
                       band.size.h - FIELD_LABEL_H + 4));
}

static void prv_draw_status(GContext *ctx, GRect safe) {
  const SportEngine *e = &s_app->engine;
  const SportSensorsStatus st = sport_sensors_get_status();
  const GRect band =
      prv_band(safe, safe.origin.y + STATUS_TOP, safe.origin.y + STATUS_TOP + STATUS_H);
  char text[24];
  GColor bg = GColorClear;

  if (s_app->zoom_mode && prv_on_map()) {
    snprintf(text, sizeof(text), "ZOOM %u m", g_sport_map_scales_m[sport_nav_get_scale()]);
    bg = prv_accent();
  } else if (e->state == SportState_AutoPaused) {
    snprintf(text, sizeof(text), "AUTO PAUSE");
    bg = PBL_IF_COLOR_ELSE(GColorChromeYellow, GColorWhite);
  } else if (e->state == SportState_Paused) {
    snprintf(text, sizeof(text), "PAUSED");
    bg = PBL_IF_COLOR_ELSE(GColorRed, GColorWhite);
  } else {
    char clock[8];
    snprintf(clock, sizeof(clock), "%u:%02u", s_app->fields.hour, s_app->fields.minute);
    snprintf(text, sizeof(text), "%s  %u/%u", clock, s_app->screen + 1, prv_num_screens());
  }

  if (!gcolor_equal(bg, GColorClear)) {
    graphics_context_set_fill_color(ctx, bg);
    graphics_fill_rect(ctx, &band);
    graphics_context_set_text_color(ctx, GColorBlack);
  } else {
    graphics_context_set_text_color(ctx, GColorLightGray);
  }
  graphics_draw_text(ctx, text, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                     GRect(band.origin.x, band.origin.y - 3, band.size.w, STATUS_H),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

  // GNSS: green with a fix, red while searching.
  if (st.gnss != SportGnssStatus_None && gcolor_equal(bg, GColorClear)) {
    graphics_context_set_fill_color(ctx, st.gnss == SportGnssStatus_Fix
                                             ? PBL_IF_COLOR_ELSE(GColorGreen, GColorWhite)
                                             : PBL_IF_COLOR_ELSE(GColorRed, GColorDarkGray));
    // Bottom centre on round displays, where the status line has no room for it.
    const GPoint dot =
        PBL_IF_ROUND_ELSE(GPoint(safe.origin.x + safe.size.w / 2, safe.origin.y + safe.size.h - 6),
                          GPoint(band.origin.x + 10, band.origin.y + 10));
    graphics_fill_circle(ctx, dot, 4);
  }
}

static void prv_draw_lap_popup(GContext *ctx, GRect safe) {
  const SportStats *lap = &s_app->popup_lap.stats;
  const uint32_t unit = s_app->fields.unit_mm;
  const GRect box = grect_inset(
      prv_band(safe, safe.origin.y + safe.size.h / 2 - 56, safe.origin.y + safe.size.h / 2 + 56),
      GEdgeInsets(0, 6));
  char title[16];
  char time[16];
  char rate[16];
  char line[48];

  graphics_context_set_fill_color(ctx, prv_accent());
  graphics_fill_rect(ctx, &box);
  graphics_context_set_text_color(ctx, GColorBlack);

  snprintf(title, sizeof(title), "LAP %u", s_app->popup_lap.number);
  graphics_draw_text(ctx, title, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                     GRect(box.origin.x, box.origin.y, box.size.w, 28), GTextOverflowModeFill,
                     GTextAlignmentCenter, NULL);

  sport_format_duration(lap->timer_s, time, sizeof(time));
  graphics_draw_text(ctx, time, fonts_get_system_font(FONT_KEY_LECO_32_BOLD_NUMBERS),
                     GRect(box.origin.x, box.origin.y + 28, box.size.w, 40), GTextOverflowModeFill,
                     GTextAlignmentCenter, NULL);

  if (s_app->profile->pace) {
    sport_format_pace(sport_pace_s(sport_stats_avg_speed_mm_s(lap), unit), rate, sizeof(rate));
  } else {
    sport_format_speed(sport_stats_avg_speed_mm_s(lap), unit, rate, sizeof(rate));
  }
  char dist[16];
  sport_format_distance(lap->distance_mm, unit, dist, sizeof(dist));
  snprintf(line, sizeof(line), "%s %s  %s %s", dist, sport_metric_unit(SportMetric_Distance, unit),
           rate,
           sport_metric_unit(s_app->profile->pace ? SportMetric_Pace : SportMetric_Speed, unit));
  graphics_draw_text(ctx, line, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                     GRect(box.origin.x, box.origin.y + 72, box.size.w, 24),
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

static void prv_active_update_proc(Layer *layer, GContext *ctx) {
  const GRect bounds = layer_get_bounds_by_value(layer);
  const GRect safe = prv_safe_rect(bounds);
  const int16_t top = (int16_t)(safe.origin.y + STATUS_TOP + STATUS_H);

  if (prv_on_map()) {
    sport_nav_draw(ctx, bounds, safe, top);
    prv_draw_status(ctx, safe);
    if (s_app->popup_timer != NULL) {
      prv_draw_lap_popup(ctx, safe);
    }
    return;
  }

  const SportScreen *screen = &prv_current_screen()->data;
  const int16_t bottom = (int16_t)(safe.origin.y + safe.size.h - PBL_IF_ROUND_ELSE(14, 2));
  // Four fields: one on top, two side by side in the middle, where the circle is widest, one
  // at the bottom. Otherwise a row each.
  const bool split = screen->num_fields == 4;
  const uint8_t rows = split ? 3 : screen->num_fields;
  const int16_t row_h = (int16_t)((bottom - top) / rows);
  uint8_t field = 0;

  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, &bounds);

  prv_draw_status(ctx, safe);

  graphics_context_set_stroke_color(ctx, GColorDarkGray);
  for (uint8_t r = 0; r < rows; r++) {
    const int16_t y0 = (int16_t)(top + row_h * r);
    const GRect band = prv_band(safe, y0, (int16_t)(y0 + row_h));

    if (r > 0) {
      graphics_draw_line(ctx, GPoint(band.origin.x + 8, y0),
                         GPoint(band.origin.x + band.size.w - 8, y0));
    }
    if (split && r == 1) {
      const int16_t half = (int16_t)(band.size.w / 2);
      const int16_t mid = (int16_t)(band.origin.x + half);
      graphics_draw_line(ctx, GPoint(mid, y0 + 6), GPoint(mid, y0 + row_h - 6));
      prv_draw_field(ctx, screen->fields[field++], GRect(band.origin.x + 2, y0, half - 5, row_h));
      prv_draw_field(ctx, screen->fields[field++], GRect(mid + 3, y0, half - 5, row_h));
    } else {
      prv_draw_field(ctx, screen->fields[field++], band);
    }
  }

  if (s_app->popup_timer != NULL) {
    prv_draw_lap_popup(ctx, safe);
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Ready screen: wait for GPS, then start

// The heart rate strap: connected, looked for, or how to pair one.
// Otherwise, how to open the menu.
static void prv_draw_strap_line(GContext *ctx, GRect band, const SportSensorsStatus *st) {
  char line[40];
  GColor color = GColorLightGray;

  if (s_app->phase != SportPhase_Ready) {
    return;
  }
  snprintf(line, sizeof(line), "Hold UP: menu");
#ifdef CONFIG_SERVICE_HR_STRAP
  switch ((s_app->profile->sensors & SportSensor_Hr) ? st->strap : SportStrapStatus_None) {
    case SportStrapStatus_Connected:
      if (s_app->fields.has_hr && s_app->fields.hr_source == SportHrSource_Strap) {
        snprintf(line, sizeof(line), "%s  %u bpm", st->strap_name, s_app->fields.hr_bpm);
      } else {
        snprintf(line, sizeof(line), "%s: no contact", st->strap_name);
      }
      color = PBL_IF_COLOR_ELSE(GColorGreen, GColorWhite);
      break;
    case SportStrapStatus_Searching:
      snprintf(line, sizeof(line), "Looking for the HR strap");
      break;
    default:
      if (s_app->profile->sensors & SportSensor_Hr) {
        snprintf(line, sizeof(line), "Hold UP: menu, HR strap");
      }
      break;
  }
#endif
  graphics_context_set_text_color(ctx, color);
  graphics_draw_text(ctx, line, fonts_get_system_font(FONT_KEY_GOTHIC_14_BOLD), band,
                     GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);
}

// Whether the Workout app holds the workout service, which runs one workout at a time.
static bool prv_workout_app_busy(void) {
  WorkoutServiceClient client;

  return workout_service_get_current_workout_client(&client) &&
         client == WorkoutServiceClient_Workout;
}

// A workout of the Sport apps with none of them running: this app's, left by a crash.
static void prv_end_orphan_workout(void) {
  WorkoutServiceClient client;

  if (workout_service_get_current_workout_client(&client) && client == WorkoutServiceClient_Sport) {
    PBL_LOG_INFO("ending a sport workout left running");
    workout_service_stop_workout();
  }
}

static void prv_ready_update_proc(Layer *layer, GContext *ctx) {
  const GRect bounds = layer_get_bounds_by_value(layer);
  const GRect safe = prv_safe_rect(bounds);
  const SportSensorsStatus st = sport_sensors_get_status();
  const int16_t cy = (int16_t)(safe.origin.y + safe.size.h / 2);
  char line[32];
  const char *hint;

  graphics_context_set_fill_color(ctx, GColorBlack);
  graphics_fill_rect(ctx, &bounds);

  graphics_context_set_text_color(ctx, prv_accent());
  graphics_draw_text(ctx, s_app->profile->name, fonts_get_system_font(FONT_KEY_GOTHIC_28_BOLD),
                     prv_band(safe, cy - 80, cy - 46), GTextOverflowModeFill, GTextAlignmentCenter,
                     NULL);
  prv_draw_strap_line(ctx, prv_band(safe, cy - 48, cy - 30), &st);

  if (s_app->workout_busy && s_app->phase == SportPhase_Ready) {
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, "Workout app busy", fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       prv_band(safe, cy - 30, cy), GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentCenter, NULL);
    hint = "One workout at a time:\nstop it there first";
  } else if (s_app->resume_offered && s_app->phase == SportPhase_Ready) {
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, "Unfinished activity", fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       prv_band(safe, cy - 30, cy), GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentCenter, NULL);
    hint = "SELECT: resume\nDOWN: save it, new";
  } else if (s_app->phase == SportPhase_Countdown) {
    snprintf(line, sizeof(line), "%u", s_app->countdown);
    graphics_context_set_text_color(ctx, GColorWhite);
    graphics_draw_text(ctx, line, fonts_get_system_font(FONT_KEY_LECO_60_NUMBERS_AM_PM),
                       prv_band(safe, cy - 40, cy + 30), GTextOverflowModeFill,
                       GTextAlignmentCenter, NULL);
    hint = "BACK to cancel";
  } else {
    GColor gps_color = GColorLightGray;
    if (s_app->gnss_off) {
      snprintf(line, sizeof(line), "GPS off");
    } else if (st.gnss == SportGnssStatus_Fix) {
      snprintf(line, sizeof(line), "GPS ready");
      gps_color = PBL_IF_COLOR_ELSE(GColorGreen, GColorWhite);
    } else if (st.gnss == SportGnssStatus_Searching) {
      snprintf(line, sizeof(line), "Locating GPS... %u", st.sats);
      gps_color = PBL_IF_COLOR_ELSE(GColorChromeYellow, GColorWhite);
    } else if (s_app->profile->sensors & SportSensor_Gnss) {
      snprintf(line, sizeof(line), "No GPS");
    } else {
      line[0] = '\0';
    }
    graphics_context_set_text_color(ctx, gps_color);
    graphics_draw_text(ctx, line, fonts_get_system_font(FONT_KEY_GOTHIC_24_BOLD),
                       prv_band(safe, cy - 30, cy), GTextOverflowModeTrailingEllipsis,
                       GTextAlignmentCenter, NULL);

    graphics_context_set_text_color(ctx, GColorLightGray);
    graphics_draw_text(ctx, st.baro ? "Barometer on" : "GPS elevation",
                       fonts_get_system_font(FONT_KEY_GOTHIC_18), prv_band(safe, cy + 2, cy + 26),
                       GTextOverflowModeTrailingEllipsis, GTextAlignmentCenter, NULL);

    if (s_app->gnss_off) {
      hint = "SELECT: search again";
    } else if (st.gnss == SportGnssStatus_Searching) {
      hint = s_app->start_anyway ? "SELECT again: start\nwithout GPS" : "SELECT: start anyway";
    } else {
      hint = "SELECT: start\nHold: no countdown";
    }
  }

  graphics_context_set_text_color(ctx, GColorWhite);
  graphics_draw_text(ctx, hint, fonts_get_system_font(FONT_KEY_GOTHIC_18_BOLD),
                     prv_band(safe, cy + 32, cy + 80), GTextOverflowModeWordWrap,
                     GTextAlignmentCenter, NULL);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Activity control

static void prv_push_active_window(void);
static void prv_push_pause_menu(void);
static void prv_push_summary(void);

static void prv_start_activity(void) {
  const SportProfile *p = s_app->profile;

  // One workout at a time: the Workout app's stays, and this one does not start without it
  if (prv_workout_app_busy()) {
    s_app->workout_busy = true;
    s_app->phase = SportPhase_Ready;
    vibes_double_pulse();
    layer_mark_dirty(s_app->ready_layer);
    return;
  }
  prv_end_orphan_workout();

  s_app->phase = SportPhase_Active;
  sport_engine_start(&s_app->engine);

  s_app->workout = workout_service_start_workout_for(p->session_type, WorkoutServiceClient_Sport);
  if (!s_app->workout) {
    PBL_LOG_WRN("workout service refused: no heart rate or steps");
  }
  sport_sensors_set_workout(s_app->workout);
  if (!sport_recorder_start((uint8_t)p->type, (uint32_t)pbl_realtime())) {
    PBL_LOG_ERR("could not start recording");
  }

  vibes_long_pulse();
  prv_push_active_window();
  app_window_stack_remove(s_app->ready_window, false);
}

static void prv_finish(bool save) {
  if (s_app->phase != SportPhase_Active) {
    return;
  }

  const uint16_t laps = s_app->engine.num_laps;

  sport_engine_stop(&s_app->engine);
  if (save) {
    if (s_app->engine.num_laps != laps) {
      sport_recorder_lap(sport_engine_last_lap(&s_app->engine), s_app->engine.elapsed_s);
    }
    sport_recorder_finish(&s_app->engine, s_app->engine.elapsed_s);
  } else {
    sport_recorder_discard();
  }
  // Nothing needs a position any more.
  sport_sensors_gnss_stop();
  if (s_app->workout) {
    workout_service_stop_workout();
    s_app->workout = false;
    sport_sensors_set_workout(false);
  }
  s_app->saved = save;
  s_app->phase = SportPhase_Done;
}

static void prv_set_paused(bool paused) {
  const SportState before = s_app->engine.state;

  sport_engine_pause(&s_app->engine, paused);
  if (s_app->engine.state != before) {
    sport_recorder_event(paused ? SportJournalEvent_Pause : SportJournalEvent_Resume,
                         s_app->engine.elapsed_s);
  }
  if (s_app->workout) {
    workout_service_pause_workout(paused);
  }
  vibes_short_pulse();
}

static void prv_popup_timer_cb(void *data) {
  s_app->popup_timer = NULL;
  if (s_app->active_layer) {
    layer_mark_dirty(s_app->active_layer);
  }
}

static void prv_show_lap(void) {
  const SportLap *lap = sport_engine_last_lap(&s_app->engine);

  if (lap == NULL) {
    return;
  }

  s_app->popup_lap = *lap;
  if (s_app->popup_timer) {
    app_timer_cancel(s_app->popup_timer);
  }
  s_app->popup_timer = app_timer_register(LAP_POPUP_MS, prv_popup_timer_cb, NULL);
  vibes_double_pulse();
  app_light_enable_interaction();
}

static void prv_update_live(const SportSample *sample, const struct pbl_tm *now) {
  SportFieldContext *f = &s_app->fields;
  const bool clock_24h = clock_is_24h_style();

  f->has_hr = sample->flags & SportSampleFlag_Hr;
  f->hr_bpm = sample->hr_bpm;
  f->hr_zone = f->has_hr ? (uint8_t)hr_util_get_hr_zone(sample->hr_bpm) : 0;
  f->hr_source = sample->hr_source;
  f->has_cadence = sample->flags & SportSampleFlag_Cadence;
  f->cadence = sample->cadence;
  f->has_power = sample->flags & SportSampleFlag_Power;
  f->power_w = sample->power_w;
  f->minute = (uint8_t)now->tm_min;
  f->hour = (uint8_t)(clock_24h ? now->tm_hour : (now->tm_hour + 11) % 12 + 1);
}

static void prv_tick_handler(struct pbl_tm *tick_time, TimeUnits units_changed) {
  SportSample sample;

  sport_sensors_poll(&sample);
  prv_update_live(&sample, tick_time);

  switch (s_app->phase) {
    case SportPhase_Ready: {
      const bool fix = sport_sensors_get_status().gnss == SportGnssStatus_Fix;
      s_app->workout_busy = prv_workout_app_busy();
      if (!s_app->gnss_off && ++s_app->ready_s >= READY_GNSS_TIMEOUT_S) {
        PBL_LOG_INFO("no start in %u s: GNSS off", READY_GNSS_TIMEOUT_S);
        sport_sensors_gnss_stop();
        s_app->gnss_off = true;
      }
      if (fix && !s_app->had_fix) {
        vibes_short_pulse();
      }
      s_app->had_fix = fix;
      layer_mark_dirty(s_app->ready_layer);
      break;
    }
    case SportPhase_Countdown:
      if (--s_app->countdown == 0) {
        prv_start_activity();
      } else {
        vibes_short_pulse();
        layer_mark_dirty(s_app->ready_layer);
      }
      break;
    case SportPhase_Active: {
      const uint32_t events = sport_engine_tick(&s_app->engine, &sample);
      const uint32_t time_s = s_app->engine.elapsed_s;
      uint32_t gnss_utc;

      if (s_app->workout) {
        workout_service_set_distance((int32_t)(s_app->engine.total.distance_mm / 1000));
        // Auto-paused time does not count in Health either; the steps, to resume on, still do
        workout_service_set_auto_paused(s_app->engine.state == SportState_AutoPaused);
      }
      sport_nav_tick(&sample, s_app->engine.state == SportState_Running);
      sport_recorder_sample(&s_app->engine, &sample, time_s);
      sport_recorder_rr(&sample, time_s);
      if (events & SportEvent_Lap) {
        sport_recorder_lap(sport_engine_last_lap(&s_app->engine), time_s);
      }
      if (events & SportEvent_AutoPause) {
        sport_recorder_event(SportJournalEvent_AutoPause, time_s);
      }
      if (events & SportEvent_AutoResume) {
        sport_recorder_event(SportJournalEvent_AutoResume, time_s);
      }
      if (sport_sensors_gnss_utc(&gnss_utc) &&
          (!s_app->time_recorded || time_s - s_app->time_recorded_s >= TIME_RECORD_INTERVAL_S)) {
        sport_recorder_time(gnss_utc, (uint32_t)pbl_realtime(), time_s);
        s_app->time_recorded = true;
        s_app->time_recorded_s = time_s;
      }

      if (events & SportEvent_Lap) {
        prv_show_lap();
      }
      if (events & (SportEvent_AutoPause | SportEvent_AutoResume)) {
        vibes_short_pulse();
        PBL_LOG_DBG("auto %s", (events & SportEvent_AutoPause) ? "pause" : "resume");
      }
      if (s_app->active_layer) {
        layer_mark_dirty(s_app->active_layer);
      }
      break;
    }
    case SportPhase_Done:
      break;
  }
  sport_menu_tick();
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Ready window

static void prv_begin(bool countdown) {
  if (countdown) {
    s_app->phase = SportPhase_Countdown;
    s_app->countdown = COUNTDOWN_S;
    vibes_short_pulse();
    layer_mark_dirty(s_app->ready_layer);
  } else {
    prv_start_activity();
  }
}

static bool prv_may_start(void) {
  if (sport_sensors_get_status().gnss != SportGnssStatus_Searching || s_app->start_anyway) {
    return true;
  }

  s_app->start_anyway = true;
  layer_mark_dirty(s_app->ready_layer);

  return false;
}

static void prv_resume_activity(void);

// Select on the ready screen: resume, search again, or start.
static bool prv_ready_select_special(void) {
  if (s_app->phase != SportPhase_Ready) {
    return false;
  }
  if (s_app->resume_offered) {
    prv_resume_activity();
    return true;
  }
  if (s_app->gnss_off) {
    s_app->gnss_off = false;
    s_app->ready_s = 0;
    sport_sensors_gnss_start();
    layer_mark_dirty(s_app->ready_layer);
    return true;
  }
  return false;
}

static void prv_ready_select(ClickRecognizerRef recognizer, void *context) {
  if (s_app->workout_busy && s_app->phase == SportPhase_Ready) {
    vibes_double_pulse();
    return;
  }
  if (prv_ready_select_special()) {
    return;
  }
  if (s_app->phase == SportPhase_Ready && prv_may_start()) {
    prv_begin(true);
  }
}

// Held Up: the menu, on the ready screen as during the activity.
static void prv_menu_click(ClickRecognizerRef recognizer, void *context) {
  if (s_app->phase == SportPhase_Countdown) {
    return;
  }
  sport_menu_push(&s_app->menu_host);
}

static void prv_ready_down(ClickRecognizerRef recognizer, void *context) {
  if (s_app->phase == SportPhase_Ready && s_app->resume_offered) {
    prv_end_orphan_workout();
    sport_store_close(s_app->resume_start);
    s_app->resume_offered = false;
    layer_mark_dirty(s_app->ready_layer);
  }
}

static void prv_ready_select_long(ClickRecognizerRef recognizer, void *context) {
  if (s_app->workout_busy && s_app->phase == SportPhase_Ready) {
    vibes_double_pulse();
    return;
  }
  if (prv_ready_select_special()) {
    return;
  }
  if (s_app->phase == SportPhase_Ready && prv_may_start()) {
    prv_begin(false);
  } else if (s_app->phase == SportPhase_Countdown) {
    prv_start_activity();
  }
}

static void prv_ready_back(ClickRecognizerRef recognizer, void *context) {
  if (s_app->phase == SportPhase_Countdown) {
    s_app->phase = SportPhase_Ready;
    layer_mark_dirty(s_app->ready_layer);
    return;
  }
  app_window_stack_pop(true);
}

static void prv_ready_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_ready_select);
  window_long_click_subscribe(BUTTON_ID_SELECT, 0, prv_ready_select_long, NULL);
  window_single_click_subscribe(BUTTON_ID_BACK, prv_ready_back);
  window_single_click_subscribe(BUTTON_ID_DOWN, prv_ready_down);
  window_long_click_subscribe(BUTTON_ID_UP, 0, prv_menu_click, NULL);
}

static void prv_ready_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_app->ready_layer = layer_create(layer_get_bounds_by_value(root));
  layer_set_update_proc(s_app->ready_layer, prv_ready_update_proc);
  layer_add_child(root, s_app->ready_layer);
}

static void prv_ready_unload(Window *window) {
  layer_destroy(s_app->ready_layer);
  s_app->ready_layer = NULL;
  window_destroy(window);
  s_app->ready_window = NULL;
}

static void prv_push_ready_window(void) {
  Window *window = window_create();

  s_app->ready_window = window;
  window_set_background_color(window, GColorBlack);
  window_set_click_config_provider(window, prv_ready_click_config);
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_ready_load,
                                       .unload = prv_ready_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Activity window: UP/DOWN screens, SELECT stop, BACK lap, UP held the menu; zooming the map, UP
// and DOWN zoom and BACK ends it

static void prv_zoom(int step) {
  if (sport_nav_zoom(step)) {
    layer_mark_dirty(s_app->active_layer);
  } else {
    vibes_short_pulse();
  }
}

static void prv_active_up(ClickRecognizerRef recognizer, void *context) {
  const uint8_t n = prv_num_screens();

  if (s_app->zoom_mode) {
    prv_zoom(1);
    return;
  }
  s_app->screen = (uint8_t)((s_app->screen + n - 1) % n);
  layer_mark_dirty(s_app->active_layer);
}

static void prv_active_down(ClickRecognizerRef recognizer, void *context) {
  if (s_app->zoom_mode) {
    prv_zoom(-1);
    return;
  }
  s_app->screen = (uint8_t)((s_app->screen + 1) % prv_num_screens());
  layer_mark_dirty(s_app->active_layer);
}

static void prv_active_select(ClickRecognizerRef recognizer, void *context) {
  if (s_app->engine.state != SportState_Paused) {
    prv_set_paused(true);
    layer_mark_dirty(s_app->active_layer);
  }
  prv_push_pause_menu();
}

static void prv_zoom_end(void);

static void prv_active_back(ClickRecognizerRef recognizer, void *context) {
  if (s_app->zoom_mode) {
    prv_zoom_end();
    return;
  }
  if (s_app->engine.state == SportState_Paused) {
    prv_push_pause_menu();
    return;
  }
  if (sport_engine_lap(&s_app->engine)) {
    sport_recorder_lap(sport_engine_last_lap(&s_app->engine), s_app->engine.elapsed_s);
    prv_show_lap();
    layer_mark_dirty(s_app->active_layer);
  }
}

static void prv_active_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_UP, prv_active_up);
  window_long_click_subscribe(BUTTON_ID_UP, 0, prv_menu_click, NULL);
  window_single_click_subscribe(BUTTON_ID_DOWN, prv_active_down);
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_active_select);
  window_single_click_subscribe(BUTTON_ID_BACK, prv_active_back);
}

static void prv_active_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_app->active_layer = layer_create(layer_get_bounds_by_value(root));
  layer_set_update_proc(s_app->active_layer, prv_active_update_proc);
  layer_add_child(root, s_app->active_layer);
}

static void prv_active_unload(Window *window) {
  layer_destroy(s_app->active_layer);
  s_app->active_layer = NULL;
  window_destroy(window);
  s_app->active_window = NULL;
}

static void prv_push_active_window(void) {
  Window *window = window_create();

  s_app->active_window = window;
  window_set_background_color(window, GColorBlack);
  window_set_click_config_provider(window, prv_active_click_config);
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_active_load,
                                       .unload = prv_active_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Pause menu: resume, save, discard

enum {
  PauseRow_Resume,
  PauseRow_Save,
  PauseRow_Discard,
  PauseRowCount,
};

static uint16_t prv_pause_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return PauseRowCount;
}

static void prv_pause_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  static const char *const titles[PauseRowCount] = {"Resume", "Save", "Discard"};
  char subtitle[40] = "";

  if (index->row == PauseRow_Save) {
    char t[12];
    char d[12];
    sport_format_duration(s_app->engine.total.timer_s, t, sizeof(t));
    sport_format_distance(s_app->engine.total.distance_mm, s_app->fields.unit_mm, d, sizeof(d));
    snprintf(subtitle, sizeof(subtitle), "%s  %s %s", t, d,
             sport_metric_unit(SportMetric_Distance, s_app->fields.unit_mm));
  }
  menu_cell_basic_draw(ctx, cell, titles[index->row], subtitle[0] ? subtitle : NULL, NULL);
}

static void prv_pause_select(MenuLayer *menu, MenuIndex *index, void *context) {
  switch (index->row) {
    case PauseRow_Resume:
      prv_set_paused(false);
      app_window_stack_pop(true);
      return;
    case PauseRow_Save:
    case PauseRow_Discard:
      prv_finish(index->row == PauseRow_Save);
      prv_push_summary();
      app_window_stack_remove(s_app->pause_window, false);
      app_window_stack_remove(s_app->active_window, false);
      return;
  }
}

static void prv_pause_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_app->pause_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_app->pause_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_pause_num_rows,
                             .draw_row = prv_pause_draw_row,
                             .select_click = prv_pause_select,
                           });
  menu_layer_set_highlight_colors(s_app->pause_menu, prv_accent(), GColorBlack);
  menu_layer_set_click_config_onto_window(s_app->pause_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_app->pause_menu));
}

static void prv_pause_unload(Window *window) {
  menu_layer_destroy(s_app->pause_menu);
  s_app->pause_menu = NULL;
  window_destroy(window);
  s_app->pause_window = NULL;
}

static void prv_push_pause_menu(void) {
  Window *window;

  if (s_app->pause_window != NULL) {
    return;
  }

  window = window_create();
  s_app->pause_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_pause_load,
                                       .unload = prv_pause_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Summary

enum {
  SummaryRow_Time,
  SummaryRow_Distance,
  SummaryRow_Rate,
  SummaryRow_MaxSpeed,
  SummaryRow_Hr,
  SummaryRow_Ascent,
  SummaryRow_Laps,
  SummaryRowCount,
};

static uint16_t prv_summary_num_laps(void) {
  return (uint16_t)PBL_MIN(s_app->engine.num_laps, SPORT_ENGINE_MAX_LAPS);
}

static uint16_t prv_summary_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return SummaryRowCount + prv_summary_num_laps();
}

static void prv_format_rate(const SportStats *stats, char *buf, size_t len) {
  const uint32_t unit = s_app->fields.unit_mm;
  const uint32_t speed = sport_stats_avg_speed_mm_s(stats);
  char v[12];

  if (s_app->profile->pace) {
    sport_format_pace(sport_pace_s(speed, unit), v, sizeof(v));
    snprintf(buf, len, "%s %s", v, sport_metric_unit(SportMetric_Pace, unit));
  } else {
    sport_format_speed(speed, unit, v, sizeof(v));
    snprintf(buf, len, "%s %s", v, sport_metric_unit(SportMetric_Speed, unit));
  }
}

static void prv_summary_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index,
                                 void *context) {
  const SportEngine *e = &s_app->engine;
  const uint32_t unit = s_app->fields.unit_mm;
  const char *title = "";
  char sub[40];
  char v[16];

  switch (index->row) {
    case SummaryRow_Time:
      title = s_app->saved ? "Time (saved)" : "Time (discarded)";
      sport_format_duration(e->total.timer_s, sub, sizeof(sub));
      break;
    case SummaryRow_Distance:
      title = "Distance";
      sport_format_distance(e->total.distance_mm, unit, v, sizeof(v));
      snprintf(sub, sizeof(sub), "%s %s", v, sport_metric_unit(SportMetric_Distance, unit));
      break;
    case SummaryRow_Rate:
      title = s_app->profile->pace ? "Avg pace" : "Avg speed";
      prv_format_rate(&e->total, sub, sizeof(sub));
      break;
    case SummaryRow_MaxSpeed:
      title = "Max speed";
      sport_format_speed(e->total.max_speed_mm_s, unit, v, sizeof(v));
      snprintf(sub, sizeof(sub), "%s %s", v, sport_metric_unit(SportMetric_Speed, unit));
      break;
    case SummaryRow_Hr:
      title = "Avg / max HR";
      if (e->total.hr_count) {
        snprintf(sub, sizeof(sub), "%u / %u bpm", sport_stats_avg_hr(&e->total), e->total.hr_max);
      } else {
        snprintf(sub, sizeof(sub), "--");
      }
      break;
    case SummaryRow_Ascent:
      title = "Ascent";
      sport_format_elevation((int32_t)e->total.ascent_cm, unit, v, sizeof(v));
      snprintf(sub, sizeof(sub), "%s %s", v, sport_metric_unit(SportMetric_Ascent, unit));
      break;
    case SummaryRow_Laps:
      title = "Laps";
      snprintf(sub, sizeof(sub), "%u", e->num_laps);
      break;
    default: {
      const SportLap *lap = &e->laps[index->row - SummaryRowCount];
      char t[12];
      char r[20];
      static char s_title[12];
      snprintf(s_title, sizeof(s_title), "Lap %u", lap->number);
      title = s_title;
      sport_format_duration(lap->stats.timer_s, t, sizeof(t));
      prv_format_rate(&lap->stats, r, sizeof(r));
      snprintf(sub, sizeof(sub), "%s  %s", t, r);
      break;
    }
  }

  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void prv_summary_load(Window *window) {
  Layer *root = window_get_root_layer(window);

  s_app->summary_menu = menu_layer_create(layer_get_bounds_by_value(root));
  menu_layer_set_callbacks(s_app->summary_menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_summary_num_rows,
                             .draw_row = prv_summary_draw_row,
                           });
  menu_layer_set_highlight_colors(s_app->summary_menu, prv_accent(), GColorBlack);
  menu_layer_set_click_config_onto_window(s_app->summary_menu, window);
  layer_add_child(root, menu_layer_get_layer(s_app->summary_menu));
}

static void prv_summary_unload(Window *window) {
  menu_layer_destroy(s_app->summary_menu);
  s_app->summary_menu = NULL;
  window_destroy(window);
  s_app->summary_window = NULL;
}

static void prv_push_summary(void) {
  Window *window = window_create();

  s_app->summary_window = window;
  window_set_window_handlers(window, &(WindowHandlers){
                                       .load = prv_summary_load,
                                       .unload = prv_summary_unload,
                                     });
  app_window_stack_push(window, true);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Activities recorded before a restart

static void prv_stats_from_journal(const SportJournalStats *st, SportStats *out) {
  *out = (SportStats){
    .timer_s = st->timer_s,
    .distance_mm = st->distance_cm * 10,
    .ascent_cm = st->ascent_dm * 10U,
    .descent_cm = st->descent_dm * 10U,
    .max_speed_mm_s = st->max_speed_cm_s * 10U,
    .hr_sum = (uint32_t)st->avg_hr * st->timer_s,
    .hr_count = st->avg_hr ? st->timer_s : 0,
    .hr_max = st->max_hr,
    .cadence_sum = (uint32_t)st->avg_cadence * st->timer_s,
    .cadence_count = st->avg_cadence ? st->timer_s : 0,
  };
}

// Carry on the unfinished activity offered, paused, its totals and laps from the journal.
static void prv_resume_activity(void) {
  if (prv_workout_app_busy()) {
    s_app->workout_busy = true;
    vibes_double_pulse();
    layer_mark_dirty(s_app->ready_layer);
    return;
  }

  SportJournalReader *r = app_malloc(sizeof(*r));
  SportEngine *e = &s_app->engine;
  SportJournalScan scan;
  SportJournalRecord rec;
  SportJournalStats totals;
  SportStats total;
  uint16_t num_laps = 0;
  uint32_t lap_start_s = 0;

  s_app->resume_offered = false;
  if (r == NULL || sport_journal_reader_open(r, s_app->resume_start) != 0) {
    app_free(r);
    layer_mark_dirty(s_app->ready_layer);
    return;
  }

  sport_journal_scan_init(&scan, 0);
  while (sport_journal_reader_next(r, &rec) == 1) {
    sport_journal_scan_add(&scan, &rec);
    if (rec.type == SportJournalType_Sample && (rec.flags & SportJournalSampleFlag_Fix)) {
      sport_nav_restore_point(rec.sample.lat_e7, rec.sample.lon_e7);
    }
    if (rec.type == SportJournalType_Event && rec.event == SportJournalEvent_Lap) {
      if (num_laps < SPORT_ENGINE_MAX_LAPS) {
        SportLap *lap = &e->laps[num_laps];
        *lap = (SportLap){
          .start_elapsed_s = lap_start_s,
          .number = rec.stats.laps,
          .trigger = rec.stats.info,
        };
        prv_stats_from_journal(&rec.stats, &lap->stats);
      }
      num_laps++;
      lap_start_s = rec.time_s;
    }
  }
  sport_journal_reader_close(r);
  app_free(r);

  sport_journal_scan_stats(&scan, SportJournalEvent_Stop, &totals);
  prv_stats_from_journal(&totals, &total);
  total.hr_sum = scan.hr_sum;
  total.hr_count = scan.hr_count;
  total.cadence_sum = scan.cadence_sum;
  total.cadence_count = scan.cadence_count;

  // The time of the activity carries on from the clock, not from the last record.
  const uint32_t now = (uint32_t)pbl_realtime();
  uint32_t elapsed = scan.last_time_s + 1;
  if (now > s_app->resume_start && now - s_app->resume_start > elapsed &&
      now - s_app->resume_start - elapsed < RESUME_WINDOW_S) {
    elapsed = now - s_app->resume_start;
  }

  sport_engine_restore(e, elapsed, &total, e->laps, num_laps, lap_start_s);
  s_app->phase = SportPhase_Active;
  // The workout a crash of this app left running carries on, or a new one starts
  WorkoutServiceClient client;
  if (workout_service_get_current_workout_client(&client) && client == WorkoutServiceClient_Sport) {
    s_app->workout = true;
  } else {
    s_app->workout =
        workout_service_start_workout_for(s_app->profile->session_type, WorkoutServiceClient_Sport);
  }
  sport_sensors_set_workout(s_app->workout);
  if (s_app->workout) {
    workout_service_pause_workout(true);
  }
  sport_recorder_resume(s_app->resume_start, elapsed);
  PBL_LOG_INFO("resumed activity %08" PRIx32 ": %" PRIu32 " s, %" PRIu32 " m, %u laps",
               s_app->resume_start, total.timer_s, total.distance_mm / 1000, num_laps);

  vibes_long_pulse();
  prv_push_active_window();
  app_window_stack_remove(s_app->ready_window, false);
}

// Close what a restart left unfinished, but the latest of this sport if recent: that is offered.
static void prv_check_unfinished(void) {
  SportStoreEntry *entries = app_malloc(MAX_LISTED * sizeof(*entries));
  const uint32_t now = (uint32_t)pbl_realtime();
  size_t n;

  if (entries == NULL) {
    return;
  }

  // An app that faulted mid-activity left the recorder running.
  if (sport_recorder_is_active(NULL)) {
    sport_recorder_abandon();
  }

  n = PBL_MIN(sport_store_list(entries, MAX_LISTED), MAX_LISTED);
  for (size_t i = n; i-- > 0;) {
    const SportStoreEntry *entry = &entries[i];
    SportJournalScan scan;
    uint8_t sport;

    if (entry->closed || !entry->readable) {
      continue;
    }
    if (sport_store_scan(entry->start_utc, &sport, &scan) != 0) {
      continue;
    }

    const int64_t age = (int64_t)now - ((int64_t)entry->start_utc + scan.last_time_s);
    const bool recent = age >= -60 && age <= RESUME_WINDOW_S;

    if (recent && sport == s_app->profile->type && !s_app->resume_offered) {
      s_app->resume_offered = true;
      s_app->resume_start = entry->start_utc;
      PBL_LOG_INFO("unfinished activity %08" PRIx32 ", %d s ago", entry->start_utc, (int)age);
    } else if (!recent) {
      sport_store_close(entry->start_utc);
    }
  }

  app_free(entries);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Settings, from the menu: they apply at once, the activity carries on

static void prv_defaults(SportConfig *cfg) {
  const SportProfile *p = s_app->profile;

  sport_config_defaults(cfg, p->screens, p->num_screens, p->engine.auto_pause, p->auto_lap_units);
}

static uint32_t prv_auto_lap_mm(void) {
  return (uint32_t)(((uint64_t)s_app->cfg.auto_lap_tenths * s_app->fields.unit_mm) / 10U);
}

static void prv_save_config(void) {
  const int ret = sport_config_save((uint8_t)s_app->profile->type, &s_app->cfg);

  if (ret != 0) {
    PBL_LOG_WRN("settings not saved: %d", ret);
  }
}

static void prv_apply_config(void) {
  SportEngine *e = &s_app->engine;
  const SportConfig *cfg = &s_app->cfg;
  const uint32_t lap_mm = prv_auto_lap_mm();

  if (e->cfg.auto_pause != cfg->auto_pause || e->cfg.auto_lap_mm != lap_mm) {
    const uint32_t events = sport_engine_set_auto(e, cfg->auto_pause, lap_mm);
    if ((events & SportEvent_AutoResume) && s_app->phase == SportPhase_Active) {
      sport_recorder_event(SportJournalEvent_AutoResume, e->elapsed_s);
      if (s_app->workout) {
        workout_service_set_auto_paused(false);
      }
    }
  }
  sport_nav_set_route_shown(!cfg->route_off);

  // The screen shown stays, or the last one if it went
  if (s_app->screen >= prv_num_screens()) {
    s_app->screen = (uint8_t)(prv_num_screens() - 1);
  }
  if (!prv_on_map()) {
    s_app->zoom_mode = false;
  }
  if (s_app->active_layer != NULL) {
    layer_mark_dirty(s_app->active_layer);
  }
  if (s_app->ready_layer != NULL) {
    layer_mark_dirty(s_app->ready_layer);
  }
}

static void prv_config_changed(void) {
  prv_apply_config();
  prv_save_config();
}

static void prv_reset_screens(void) {
  SportConfig defaults;

  prv_defaults(&defaults);
  s_app->cfg.num_screens = defaults.num_screens;
  memcpy(s_app->cfg.screens, defaults.screens, sizeof(defaults.screens));
  prv_config_changed();
}

static bool prv_menu_active(void) {
  return s_app->phase == SportPhase_Active;
}

static bool prv_menu_gnss_off(void) {
  return s_app->gnss_off || s_app->phase == SportPhase_Done;
}

// From the menu: to the map, Up and Down zooming it.
static void prv_zoom_start(void) {
  sport_menu_close();
  for (uint8_t n = 0; n < prv_num_screens(); n++) {
    const int i = sport_config_shown(&s_app->cfg, n);
    if (i >= 0 && s_app->cfg.screens[i].kind == SportScreenKind_Map) {
      s_app->screen = n;
      s_app->zoom_mode = true;
      break;
    }
  }
  if (s_app->active_layer != NULL) {
    layer_mark_dirty(s_app->active_layer);
  }
}

// The scale zoomed to is the next activity's too.
static void prv_zoom_end(void) {
  s_app->zoom_mode = false;
  if (s_app->cfg.map_scale != sport_nav_get_scale()) {
    s_app->cfg.map_scale = sport_nav_get_scale();
    prv_save_config();
  }
  if (s_app->active_layer != NULL) {
    layer_mark_dirty(s_app->active_layer);
  }
}

static void prv_load_config(void) {
  prv_defaults(&s_app->cfg);
  // Corrupt or missing: the defaults
  (void)sport_config_load((uint8_t)s_app->profile->type, &s_app->cfg);

  s_app->menu_host = (SportMenuHost){
    .cfg = &s_app->cfg,
    .accent = prv_accent(),
    .unit_mm = s_app->fields.unit_mm,
    .pace = s_app->profile->pace,
    .sensors = s_app->profile->sensors,
    .active = prv_menu_active,
    .gnss_off = prv_menu_gnss_off,
    .changed = prv_config_changed,
    .reset_screens = prv_reset_screens,
    .zoom = prv_zoom_start,
  };
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Main

static void prv_init(const SportProfile *profile) {
  SportEngineConfig cfg = profile->engine;

  s_app = app_zalloc_check(sizeof(*s_app));
  s_app->profile = profile;
  s_app->fields.engine = &s_app->engine;
  s_app->fields.unit_mm =
      shell_prefs_get_units_distance() == UnitsDistance_Miles ? SPORT_UNIT_MI_MM : SPORT_UNIT_KM_MM;
  prv_load_config();
  cfg.auto_pause = s_app->cfg.auto_pause;
  cfg.auto_lap_mm = prv_auto_lap_mm();
  sport_engine_init(&s_app->engine, &cfg);

  workout_service_frontend_opened();
  sport_sensors_init(profile->sensors);
  sport_nav_init(profile->accent_argb8, s_app->fields.unit_mm);
  sport_nav_set_scale(s_app->cfg.map_scale);
  sport_nav_set_route_shown(!s_app->cfg.route_off);
  prv_check_unfinished();
  if (!s_app->resume_offered) {
    prv_end_orphan_workout();
  }
  s_app->workout_busy = prv_workout_app_busy();

  const time_t t = pbl_realtime();
  struct pbl_tm now;
  const SportSample empty = {};
  pbl_localtime_r(&t, &now);
  prv_update_live(&empty, &now);

  tick_timer_service_subscribe(SECOND_UNIT, prv_tick_handler);
  prv_push_ready_window();
}

static void prv_deinit(void) {
  tick_timer_service_unsubscribe();
  if (s_app->zoom_mode) {
    prv_zoom_end();
  }
  // Leaving mid-activity saves it.
  prv_finish(true);
  sport_nav_deinit();
  sport_sensors_deinit();
  workout_service_frontend_closed();
  app_free(s_app);
  s_app = NULL;
}

void sport_app_main(const SportProfile *profile) {
  prv_init(profile);
  app_event_loop();
  prv_deinit();
}
