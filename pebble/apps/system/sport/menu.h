/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "config.h"

#include <stdbool.h>
#include <stdint.h>

#include <applib/graphics/gtypes.h>

//! The Sport apps' menu, held Up on the ready screen and during an activity: the time, battery,
//! GPS and heart rate sources at the top, then the data screens, the heart rate strap,
//! auto-pause, auto-lap, the map's zoom and the route.

typedef struct SportMenuHost {
  //! The sport's settings, which the menu edits in place.
  SportConfig *cfg;
  GColor accent;
  uint32_t unit_mm;
  //! The sport shows paces rather than speeds.
  bool pace;
  //! SportSensor bits.
  uint32_t sensors;
  //! An activity runs: the map can be zoomed.
  bool (*active)(void);
  //! The ready screen turned the GPS off.
  bool (*gnss_off)(void);
  //! Settings changed: apply and keep them.
  void (*changed)(void);
  //! Put the sport's data screens and the map back as they come.
  void (*reset_screens)(void);
  //! Close the menu and zoom the map.
  void (*zoom)(void);
} SportMenuHost;

//! Open the menu. @p host stays valid while it is open.
void sport_menu_push(const SportMenuHost *host);

//! Close the menu and whatever it opened.
void sport_menu_close(void);

bool sport_menu_is_open(void);

//! A second went by: redraw what changes.
void sport_menu_tick(void);
