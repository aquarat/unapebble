/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "engine.h"

#include <stdbool.h>
#include <stdint.h>

#include <applib/graphics/graphics.h>

//! The Sport apps' map screen: the breadcrumb of the track so far, the planned route with the
//! distance to go and an off-course alert, and the stored OpenStreetMap map under them, centred on
//! the position, north up.

//! Set up for an activity: the accent colour of the sport (ARGB8) and the distance unit
//! (SPORT_UNIT_*_MM). Loads the route and opens the map, if stored.
void sport_nav_init(uint8_t accent_argb8, uint32_t unit_mm);

void sport_nav_deinit(void);

//! A second of the activity: its sample, and whether the activity counts (not paused). Adds to
//! the breadcrumb and follows the route; buzzes going off course and coming back.
void sport_nav_tick(const SportSample *sample, bool counting);

//! A position recorded before a restart, to draw the breadcrumb from the start.
void sport_nav_restore_point(int32_t lat_e7, int32_t lon_e7);

//! Zoom in (positive) or out (negative). Returns false at the end of the scales.
bool sport_nav_zoom(int step);

//! The scale, an index of g_sport_map_scales_m.
uint8_t sport_nav_get_scale(void);
void sport_nav_set_scale(uint8_t scale);

//! Draw and follow the stored route, or leave it aside.
void sport_nav_set_route_shown(bool shown);

//! Whether a route is stored, and its name.
bool sport_nav_has_route(const char **name);

//! Take a map or route stored or deleted meanwhile.
void sport_nav_refresh(void);

//! Draw the map screen into @p bounds; text stays within the centred circle @p safe on round
//! displays, below @p top.
void sport_nav_draw(GContext *ctx, GRect bounds, GRect safe, int16_t top);
