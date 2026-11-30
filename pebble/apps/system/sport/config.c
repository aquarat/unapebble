/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "config.h"

#include "journal.h"
#include "mapdraw.h"

#include <string.h>

// "SPC1", little-endian
#define MAGIC   0x31435053U
#define VERSION 1

#define FLAG_AUTO_PAUSE 0x01
#define FLAG_ROUTE_OFF  0x02
#define SCREEN_FLAG_OFF 0x01

#define HEADER_SIZE 12
#define SCREEN_SIZE 7

static const uint8_t s_auto_laps[SPORT_CONFIG_NUM_AUTO_LAPS] = SPORT_CONFIG_AUTO_LAPS;

// Filling a new field: the first of these not on the screen yet.
static const SportMetric s_new_field_order[] = {
  SportMetric_Timer,   SportMetric_Distance, SportMetric_Pace,    SportMetric_HeartRate,
  SportMetric_Speed,   SportMetric_Clock,    SportMetric_LapTime, SportMetric_Elevation,
  SportMetric_AvgPace, SportMetric_Cadence,
};

void sport_config_defaults(SportConfig *cfg, const SportScreen *screens, size_t num_screens,
                           bool auto_pause, uint8_t auto_lap_units) {
  *cfg = (SportConfig){
    .auto_pause = auto_pause,
    .auto_lap_tenths = (uint8_t)(auto_lap_units * 10U),
    .map_scale = SPORT_MAP_DEFAULT_SCALE,
  };
  if (sport_config_auto_lap_index(cfg->auto_lap_tenths) < 0) {
    cfg->auto_lap_tenths = 0;
  }

  for (size_t i = 0; i < num_screens && cfg->num_screens < SPORT_CONFIG_MAX_SCREENS - 1; i++) {
    cfg->screens[cfg->num_screens++] = (SportConfigScreen){
      .kind = SportScreenKind_Data,
      .data = screens[i],
    };
  }
  cfg->screens[cfg->num_screens++] = (SportConfigScreen){.kind = SportScreenKind_Map};
}

int sport_config_auto_lap_index(uint8_t tenths) {
  for (int i = 0; i < SPORT_CONFIG_NUM_AUTO_LAPS; i++) {
    if (s_auto_laps[i] == tenths) {
      return i;
    }
  }

  return -1;
}

uint8_t sport_config_auto_lap_tenths(int index) {
  return index >= 0 && index < SPORT_CONFIG_NUM_AUTO_LAPS ? s_auto_laps[index] : 0;
}

static bool prv_screen_valid(const SportScreen *s) {
  if (s->num_fields < 1 || s->num_fields > SPORT_SCREEN_MAX_FIELDS) {
    return false;
  }
  for (uint8_t i = 0; i < s->num_fields; i++) {
    if ((unsigned)s->fields[i] >= SportMetricCount) {
      return false;
    }
  }

  return true;
}

bool sport_config_valid(const SportConfig *cfg) {
  uint8_t maps = 0;
  uint8_t data = 0;

  if (cfg->num_screens < 2 || cfg->num_screens > SPORT_CONFIG_MAX_SCREENS ||
      sport_config_auto_lap_index(cfg->auto_lap_tenths) < 0 ||
      cfg->map_scale >= SPORT_MAP_NUM_SCALES) {
    return false;
  }
  for (uint8_t i = 0; i < cfg->num_screens; i++) {
    const SportConfigScreen *s = &cfg->screens[i];
    switch (s->kind) {
      case SportScreenKind_Data:
        if (s->off || !prv_screen_valid(&s->data)) {
          return false;
        }
        data++;
        break;
      case SportScreenKind_Map:
        maps++;
        break;
      default:
        return false;
    }
  }

  return data >= 1 && maps == 1;
}

static void prv_put_u16(uint8_t *p, uint16_t v) {
  p[0] = (uint8_t)v;
  p[1] = (uint8_t)(v >> 8);
}

static uint16_t prv_get_u16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}

size_t sport_config_encode(const SportConfig *cfg, uint8_t sport, uint8_t *buf, size_t len) {
  if (len < SPORT_CONFIG_FILE_SIZE) {
    return 0;
  }
  memset(buf, 0, SPORT_CONFIG_FILE_SIZE);

  prv_put_u16(&buf[0], (uint16_t)MAGIC);
  prv_put_u16(&buf[2], (uint16_t)(MAGIC >> 16));
  buf[4] = VERSION;
  buf[5] = sport;
  buf[6] = cfg->num_screens;
  buf[7] = (cfg->auto_pause ? FLAG_AUTO_PAUSE : 0) | (cfg->route_off ? FLAG_ROUTE_OFF : 0);
  buf[8] = cfg->auto_lap_tenths;
  buf[9] = cfg->map_scale;
  // 10, 11: reserved, 0

  for (uint8_t i = 0; i < cfg->num_screens && i < SPORT_CONFIG_MAX_SCREENS; i++) {
    const SportConfigScreen *s = &cfg->screens[i];
    uint8_t *p = &buf[HEADER_SIZE + i * SCREEN_SIZE];
    p[0] = (uint8_t)s->kind;
    p[1] = s->off ? SCREEN_FLAG_OFF : 0;
    p[2] = s->kind == SportScreenKind_Data ? s->data.num_fields : 0;
    for (uint8_t f = 0; f < p[2] && f < SPORT_SCREEN_MAX_FIELDS; f++) {
      p[3 + f] = (uint8_t)s->data.fields[f];
    }
  }

  prv_put_u16(&buf[SPORT_CONFIG_FILE_SIZE - 2], sport_crc16(0, buf, SPORT_CONFIG_FILE_SIZE - 2));

  return SPORT_CONFIG_FILE_SIZE;
}

bool sport_config_decode(const uint8_t *buf, size_t len, uint8_t sport, SportConfig *cfg) {
  SportConfig out = {};

  if (len != SPORT_CONFIG_FILE_SIZE ||
      prv_get_u16(&buf[SPORT_CONFIG_FILE_SIZE - 2]) !=
          sport_crc16(0, buf, SPORT_CONFIG_FILE_SIZE - 2) ||
      prv_get_u16(&buf[0]) != (uint16_t)MAGIC || prv_get_u16(&buf[2]) != (uint16_t)(MAGIC >> 16) ||
      buf[4] != VERSION || buf[5] != sport || (buf[7] & ~(FLAG_AUTO_PAUSE | FLAG_ROUTE_OFF)) ||
      buf[6] > SPORT_CONFIG_MAX_SCREENS) {
    return false;
  }

  out.num_screens = buf[6];
  out.auto_pause = buf[7] & FLAG_AUTO_PAUSE;
  out.route_off = buf[7] & FLAG_ROUTE_OFF;
  out.auto_lap_tenths = buf[8];
  out.map_scale = buf[9];

  for (uint8_t i = 0; i < out.num_screens; i++) {
    const uint8_t *p = &buf[HEADER_SIZE + i * SCREEN_SIZE];
    SportConfigScreen *s = &out.screens[i];
    if (p[1] & ~SCREEN_FLAG_OFF) {
      return false;
    }
    s->kind = (SportScreenKind)p[0];
    s->off = p[1] & SCREEN_FLAG_OFF;
    if (s->kind == SportScreenKind_Data) {
      s->data.num_fields = p[2];
      for (uint8_t f = 0; f < p[2] && f < SPORT_SCREEN_MAX_FIELDS; f++) {
        s->data.fields[f] = (SportMetric)p[3 + f];
      }
    } else if (p[2] != 0) {
      return false;
    }
  }

  if (!sport_config_valid(&out)) {
    return false;
  }
  *cfg = out;

  return true;
}

uint8_t sport_config_num_shown(const SportConfig *cfg) {
  uint8_t n = 0;

  for (uint8_t i = 0; i < cfg->num_screens; i++) {
    n += cfg->screens[i].off ? 0 : 1;
  }

  return n;
}

int sport_config_shown(const SportConfig *cfg, uint8_t n) {
  for (uint8_t i = 0; i < cfg->num_screens; i++) {
    if (cfg->screens[i].off) {
      continue;
    }
    if (n-- == 0) {
      return i;
    }
  }

  return -1;
}

uint8_t sport_config_num_data(const SportConfig *cfg) {
  uint8_t n = 0;

  for (uint8_t i = 0; i < cfg->num_screens; i++) {
    n += cfg->screens[i].kind == SportScreenKind_Data ? 1 : 0;
  }

  return n;
}

int sport_config_map_index(const SportConfig *cfg) {
  for (uint8_t i = 0; i < cfg->num_screens; i++) {
    if (cfg->screens[i].kind == SportScreenKind_Map) {
      return i;
    }
  }

  return -1;
}

bool sport_config_insert(SportConfig *cfg, uint8_t index, const SportScreen *screen) {
  if (cfg->num_screens >= SPORT_CONFIG_MAX_SCREENS || index > cfg->num_screens ||
      !prv_screen_valid(screen)) {
    return false;
  }

  memmove(&cfg->screens[index + 1], &cfg->screens[index],
          (cfg->num_screens - index) * sizeof(cfg->screens[0]));
  cfg->screens[index] = (SportConfigScreen){.kind = SportScreenKind_Data, .data = *screen};
  cfg->num_screens++;

  return true;
}

bool sport_config_remove(SportConfig *cfg, uint8_t index) {
  if (index >= cfg->num_screens || cfg->screens[index].kind != SportScreenKind_Data ||
      sport_config_num_data(cfg) <= 1) {
    return false;
  }

  memmove(&cfg->screens[index], &cfg->screens[index + 1],
          (cfg->num_screens - index - 1) * sizeof(cfg->screens[0]));
  cfg->num_screens--;
  cfg->screens[cfg->num_screens] = (SportConfigScreen){};

  return true;
}

uint8_t sport_config_move(SportConfig *cfg, uint8_t index, int dir) {
  if (index >= cfg->num_screens || dir == 0) {
    return index;
  }

  const int to = dir < 0 ? (int)index - 1 : (int)index + 1;
  if (to < 0 || to >= cfg->num_screens) {
    return index;
  }

  const SportConfigScreen tmp = cfg->screens[to];
  cfg->screens[to] = cfg->screens[index];
  cfg->screens[index] = tmp;

  return (uint8_t)to;
}

static bool prv_on_screen(const SportScreen *screen, uint8_t n, SportMetric metric) {
  for (uint8_t i = 0; i < n; i++) {
    if (screen->fields[i] == metric) {
      return true;
    }
  }

  return false;
}

bool sport_screen_set_layout(SportScreen *screen, uint8_t num_fields) {
  if (num_fields < 1 || num_fields > SPORT_SCREEN_MAX_FIELDS) {
    return false;
  }

  for (uint8_t i = screen->num_fields; i < num_fields; i++) {
    SportMetric pick = SportMetric_Timer;
    for (size_t k = 0; k < sizeof(s_new_field_order) / sizeof(s_new_field_order[0]); k++) {
      if (!prv_on_screen(screen, i, s_new_field_order[k])) {
        pick = s_new_field_order[k];
        break;
      }
    }
    screen->fields[i] = pick;
  }
  screen->num_fields = num_fields;

  return true;
}

bool sport_screen_set_field(SportScreen *screen, uint8_t field, SportMetric metric) {
  if (field >= screen->num_fields || (unsigned)metric >= SportMetricCount) {
    return false;
  }
  screen->fields[field] = metric;

  return true;
}
