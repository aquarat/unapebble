/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "fields.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

//! A sport's settings, changed from its menu: the screens shown during an activity, in order,
//! auto-pause, auto-lap and the map's. Pure code, for host tests; config_store.c keeps them in a
//! file of their own per sport.

//! Screens a sport has at most, the map included.
#define SPORT_CONFIG_MAX_SCREENS 8
//! Auto-lap distances offered, in tenths of the distance unit; 0 for none.
#define SPORT_CONFIG_AUTO_LAPS     {0, 5, 10, 20, 50, 100}
#define SPORT_CONFIG_NUM_AUTO_LAPS 6
//! Bytes of a settings file.
#define SPORT_CONFIG_FILE_SIZE (12 + SPORT_CONFIG_MAX_SCREENS * 7 + 2)

//! Stored in the settings files: never renumber.
typedef enum SportScreenKind {
  SportScreenKind_Data = 0,
  SportScreenKind_Map = 1,
  SportScreenKindCount,
} SportScreenKind;

typedef struct SportConfigScreen {
  SportScreenKind kind;
  //! Not shown: the map can be switched off, data screens are removed instead.
  bool off;
  //! A data screen's fields.
  SportScreen data;
} SportConfigScreen;

typedef struct SportConfig {
  uint8_t num_screens;
  SportConfigScreen screens[SPORT_CONFIG_MAX_SCREENS];
  bool auto_pause;
  //! One of SPORT_CONFIG_AUTO_LAPS.
  uint8_t auto_lap_tenths;
  //! Map scale, an index of g_sport_map_scales_m.
  uint8_t map_scale;
  //! The stored route is not drawn nor followed.
  bool route_off;
} SportConfig;

//! A sport's defaults: its data screens, then the map.
void sport_config_defaults(SportConfig *cfg, const SportScreen *screens, size_t num_screens,
                           bool auto_pause, uint8_t auto_lap_units);

//! Whether every value is one the apps can use: 1 to SPORT_SCREEN_MAX_FIELDS fields of known
//! metrics on each data screen, at least one data screen, exactly one map, a known auto-lap
//! distance and map scale.
bool sport_config_valid(const SportConfig *cfg);

//! Write the settings of sport @p sport (a SportType) as a file of SPORT_CONFIG_FILE_SIZE bytes.
//! Returns the size, or 0 if @p len is too small.
size_t sport_config_encode(const SportConfig *cfg, uint8_t sport, uint8_t *buf, size_t len);

//! Read a settings file of sport @p sport. False, @p cfg untouched, unless it is whole, of this
//! format and sport, and valid.
bool sport_config_decode(const uint8_t *buf, size_t len, uint8_t sport, SportConfig *cfg);

//! The auto-lap option index of @p tenths, or -1.
int sport_config_auto_lap_index(uint8_t tenths);

//! The auto-lap distance of option @p index, in tenths of the unit.
uint8_t sport_config_auto_lap_tenths(int index);

//! Screens shown, in order.
uint8_t sport_config_num_shown(const SportConfig *cfg);

//! Index in cfg->screens of the @p n th screen shown, or -1.
int sport_config_shown(const SportConfig *cfg, uint8_t n);

//! The data screens there are.
uint8_t sport_config_num_data(const SportConfig *cfg);

//! The map's index in cfg->screens, or -1.
int sport_config_map_index(const SportConfig *cfg);

//! Insert a data screen at @p index. False when there is no room.
bool sport_config_insert(SportConfig *cfg, uint8_t index, const SportScreen *screen);

//! Remove the data screen at @p index. False for the map and the last data screen.
bool sport_config_remove(SportConfig *cfg, uint8_t index);

//! Move the screen at @p index one place earlier (@p dir < 0) or later. Returns its new index,
//! or @p index when it cannot move.
uint8_t sport_config_move(SportConfig *cfg, uint8_t index, int dir);

//! Give a screen @p num_fields fields: the first ones are kept, new ones show metrics not on the
//! screen yet. False for a count out of range.
bool sport_screen_set_layout(SportScreen *screen, uint8_t num_fields);

//! Set field @p field of a screen. False when out of range.
bool sport_screen_set_field(SportScreen *screen, uint8_t field, SportMetric metric);

// config_store.c

//! Path of sport @p sport's settings file.
#define SPORT_CONFIG_PATH_LEN 16
void sport_config_path(char *path, uint8_t sport);

//! Read sport @p sport's settings. False, @p cfg untouched, without a whole and valid file.
bool sport_config_load(uint8_t sport, SportConfig *cfg);

//! Write sport @p sport's settings. Returns 0 or a negative errno.
int sport_config_save(uint8_t sport, const SportConfig *cfg);

//! Delete sport @p sport's settings, back to the defaults.
void sport_config_delete(uint8_t sport);
