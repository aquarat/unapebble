# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0

set(maps_defines
  CONFIG_SERVICE_MAPS_MAX_KIB=4096
  CONFIG_SERVICE_MAPS_LOG_LEVEL=4
  CONFIG_APP_SPORT_FREE_RESERVE_KIB=1024
)

pbl_clar_test(test_maps_proto
  SOURCES
    pebble/services/maps/format.c
    pebble/services/maps/proto.c
  INCLUDES pebble/services/maps
  DEFINES ${maps_defines}
)

pbl_clar_test(test_maps_store
  MODULES pfs
  SOURCES
    pebble/services/maps/format.c
    pebble/services/maps/store.c
  INCLUDES pebble/services/maps
  PLATFORMS emery
  DEFINES DUMA_DISABLED ${maps_defines}
  OVERRIDES dummy_board
)

pbl_clar_test(test_maps_session
  MODULES pfs
  SOURCES
    pebble/services/maps/format.c
    pebble/services/maps/proto.c
    pebble/services/maps/store.c
  INCLUDES pebble/services/maps
  PLATFORMS emery
  DEFINES DUMA_DISABLED ${maps_defines} "MAPS_FIXTURES=\"${PBL_BASE}/tests/fixtures/maps\""
  OVERRIDES dummy_board
)

# assist.c is included by the test, for its statics
pbl_clar_test(test_location_assist
  MODULES pfs
  SOURCES
    pebble/services/maps/format.c
    pebble/services/maps/store.c
  INCLUDES pebble/services/maps pebble/services/location
  PLATFORMS emery
  DEFINES DUMA_DISABLED ${maps_defines} CONFIG_SERVICE_MAPS CONFIG_SERVICE_LOCATION_LOG_LEVEL=4
  OVERRIDES dummy_board
)
