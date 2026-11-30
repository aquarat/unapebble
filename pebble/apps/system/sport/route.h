/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "geo.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/services/maps.h>

//! The planned route: its points projected, the distance along it, and following it: where along
//! the route the position is, the distance to go, and whether it is off course.

//! Off course past this far from the route for SPORT_ROUTE_OFF_S seconds...
#define SPORT_ROUTE_OFF_M 50
#define SPORT_ROUTE_OFF_S 5
//! ... back on course within this for SPORT_ROUTE_ON_S.
#define SPORT_ROUTE_ON_M 25
#define SPORT_ROUTE_ON_S 3
//! Segments looked at behind and ahead of the last match.
#define SPORT_ROUTE_BEHIND 4
#define SPORT_ROUTE_AHEAD  48
//! Farther than this from the segments near the last match: look along the whole route.
#define SPORT_ROUTE_REACQUIRE_M 150

typedef struct SportRoute {
  SportGeoPoint *points;
  //! Distance along the route to each point, decimetres.
  uint32_t *along_dm;
  uint16_t count;
  char name[MAPS_NAME_LEN + 1];
  //! Scale of the route's middle latitude.
  uint32_t m_per_unit_q16;
  int32_t min_x, min_y, max_x, max_y;
} SportRoute;

typedef enum SportRouteEvent {
  SportRouteEvent_None = 0,
  SportRouteEvent_OffCourse = 1,
  SportRouteEvent_OnCourse = 2,
} SportRouteEvent;

typedef struct SportRouteFollow {
  bool matched;
  //! Segment of the last match.
  uint16_t segment;
  //! Distance along the route there, and to go, decimetres.
  uint32_t along_dm;
  uint32_t to_go_dm;
  //! Distance from the route, metres.
  uint32_t off_m;
  bool off_course;
  uint8_t far_s;
  uint8_t near_s;
} SportRouteFollow;

//! Parse a URTE file in @p data into @p route, its arrays of @p max_points given by the caller.
//! @return 0, or a negative errno: -EINVAL for a file that is not a route this reads, -EFBIG for
//! more points than @p max_points, -EBADMSG for a CRC mismatch.
int sport_route_parse(SportRoute *route, const uint8_t *data, size_t len, uint16_t max_points);

//! Route length, decimetres.
uint32_t sport_route_length_dm(const SportRoute *route);

void sport_route_follow_init(SportRouteFollow *follow);

//! Follow on with a position, once a second. Returns a SportRouteEvent.
SportRouteEvent sport_route_follow(SportRouteFollow *follow, const SportRoute *route,
                                   SportGeoPoint p);
