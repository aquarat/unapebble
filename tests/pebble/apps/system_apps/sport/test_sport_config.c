/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/util/size.h>

#include <apps/system/sport/config.h>
#include <apps/system/sport/fields.h>
#include <apps/system/sport/journal.h>
#include <apps/system/sport/mapdraw.h>
#include <clar.h>

// A sport's settings: the defaults, what is valid, the file they are kept in, and the screen and
// field model the menu edits.

#define SPORT_RUN  1
#define SPORT_BIKE 2

// Run's screens, as run.c has them
static const SportScreen s_run_screens[] = {
  {3, {SportMetric_Timer, SportMetric_Distance, SportMetric_Pace}},
  {3, {SportMetric_AvgPace, SportMetric_LapPace, SportMetric_LapTime}},
  {3, {SportMetric_HeartRate, SportMetric_HrZone, SportMetric_Cadence}},
  {3, {SportMetric_Elevation, SportMetric_Ascent, SportMetric_Clock}},
};

static SportConfig s_cfg;

static void prv_run_defaults(SportConfig *cfg) {
  sport_config_defaults(cfg, s_run_screens, PBL_ARRAY_SIZE(s_run_screens), true, 1);
}

static void prv_encode(const SportConfig *cfg, uint8_t *buf) {
  cl_assert_equal_i(sport_config_encode(cfg, SPORT_RUN, buf, SPORT_CONFIG_FILE_SIZE),
                    SPORT_CONFIG_FILE_SIZE);
}

// Fix the CRC after changing a byte, to get past it to the checks behind it.
static void prv_recrc(uint8_t *buf) {
  const uint16_t crc = sport_crc16(0, buf, SPORT_CONFIG_FILE_SIZE - 2);
  buf[SPORT_CONFIG_FILE_SIZE - 2] = (uint8_t)crc;
  buf[SPORT_CONFIG_FILE_SIZE - 1] = (uint8_t)(crc >> 8);
}

void test_sport_config__initialize(void) {
  prv_run_defaults(&s_cfg);
}

void test_sport_config__cleanup(void) {
}

// Defaults ////////////////////////////////////////////////////////////////////////////////////////

void test_sport_config__defaults_are_the_fixed_screens_then_the_map(void) {
  cl_assert(sport_config_valid(&s_cfg));
  cl_assert_equal_i(s_cfg.num_screens, 5);
  for (size_t i = 0; i < PBL_ARRAY_SIZE(s_run_screens); i++) {
    cl_assert_equal_i(s_cfg.screens[i].kind, SportScreenKind_Data);
    cl_assert(!s_cfg.screens[i].off);
    cl_assert_equal_m(&s_cfg.screens[i].data, &s_run_screens[i], sizeof(SportScreen));
  }
  cl_assert_equal_i(s_cfg.screens[4].kind, SportScreenKind_Map);
  cl_assert(!s_cfg.screens[4].off);
  cl_assert(s_cfg.auto_pause);
  cl_assert_equal_i(s_cfg.auto_lap_tenths, 10);
  cl_assert_equal_i(s_cfg.map_scale, SPORT_MAP_DEFAULT_SCALE);
  cl_assert(!s_cfg.route_off);

  cl_assert_equal_i(sport_config_num_shown(&s_cfg), 5);
  cl_assert_equal_i(sport_config_num_data(&s_cfg), 4);
  cl_assert_equal_i(sport_config_map_index(&s_cfg), 4);
}

void test_sport_config__bike_defaults_lap_every_five(void) {
  sport_config_defaults(&s_cfg, s_run_screens, 1, true, 5);
  cl_assert_equal_i(s_cfg.auto_lap_tenths, 50);
  cl_assert_equal_i(s_cfg.num_screens, 2);
  cl_assert(sport_config_valid(&s_cfg));
}

void test_sport_config__defaults_with_too_many_screens_keep_room_for_the_map(void) {
  SportScreen many[SPORT_CONFIG_MAX_SCREENS + 2];
  for (size_t i = 0; i < PBL_ARRAY_SIZE(many); i++) {
    many[i] = s_run_screens[0];
  }
  sport_config_defaults(&s_cfg, many, PBL_ARRAY_SIZE(many), false, 3);
  cl_assert_equal_i(s_cfg.num_screens, SPORT_CONFIG_MAX_SCREENS);
  cl_assert_equal_i(sport_config_map_index(&s_cfg), SPORT_CONFIG_MAX_SCREENS - 1);
  // 3 is not offered: no auto-lap
  cl_assert_equal_i(s_cfg.auto_lap_tenths, 0);
  cl_assert(sport_config_valid(&s_cfg));
}

// Validation //////////////////////////////////////////////////////////////////////////////////////

void test_sport_config__validation(void) {
  SportConfig c;

  c = s_cfg;
  c.screens[0].data.num_fields = 0;
  cl_assert(!sport_config_valid(&c));
  c.screens[0].data.num_fields = SPORT_SCREEN_MAX_FIELDS + 1;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.screens[1].data.fields[2] = SportMetricCount;
  cl_assert(!sport_config_valid(&c));

  // A field past the count is not looked at
  c = s_cfg;
  c.screens[1].data.fields[3] = SportMetricCount;
  cl_assert(sport_config_valid(&c));

  c = s_cfg;
  c.screens[4].kind = SportScreenKind_Data;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.screens[0].kind = SportScreenKind_Map;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.screens[2].kind = SportScreenKindCount;
  cl_assert(!sport_config_valid(&c));

  // Data screens are removed, not switched off
  c = s_cfg;
  c.screens[0].off = true;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.screens[4].off = true;
  cl_assert(sport_config_valid(&c));

  c = s_cfg;
  c.auto_lap_tenths = 7;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.map_scale = SPORT_MAP_NUM_SCALES;
  cl_assert(!sport_config_valid(&c));

  c = s_cfg;
  c.num_screens = 1;
  cl_assert(!sport_config_valid(&c));
  c.num_screens = SPORT_CONFIG_MAX_SCREENS + 1;
  cl_assert(!sport_config_valid(&c));
}

// The file ////////////////////////////////////////////////////////////////////////////////////////

void test_sport_config__encode_decode_round_trip(void) {
  uint8_t buf[SPORT_CONFIG_FILE_SIZE];
  SportConfig back;

  s_cfg.auto_pause = false;
  s_cfg.auto_lap_tenths = 50;
  s_cfg.map_scale = 5;
  s_cfg.route_off = true;
  s_cfg.screens[4].off = true;
  sport_screen_set_layout(&s_cfg.screens[1].data, 4);
  sport_screen_set_field(&s_cfg.screens[1].data, 3, SportMetric_AvgPower);
  sport_screen_set_layout(&s_cfg.screens[2].data, 1);
  sport_config_move(&s_cfg, 4, -1);

  prv_encode(&s_cfg, buf);
  memset(&back, 0xa5, sizeof(back));
  cl_assert(sport_config_decode(buf, sizeof(buf), SPORT_RUN, &back));

  cl_assert_equal_i(back.num_screens, s_cfg.num_screens);
  cl_assert_equal_i(back.auto_pause, false);
  cl_assert_equal_i(back.auto_lap_tenths, 50);
  cl_assert_equal_i(back.map_scale, 5);
  cl_assert_equal_i(back.route_off, true);
  for (uint8_t i = 0; i < back.num_screens; i++) {
    const SportConfigScreen *a = &s_cfg.screens[i];
    const SportConfigScreen *b = &back.screens[i];
    cl_assert_equal_i(b->kind, a->kind);
    cl_assert_equal_i(b->off, a->off);
    if (a->kind == SportScreenKind_Data) {
      cl_assert_equal_i(b->data.num_fields, a->data.num_fields);
      for (uint8_t f = 0; f < a->data.num_fields; f++) {
        cl_assert_equal_i(b->data.fields[f], a->data.fields[f]);
      }
    }
  }
  cl_assert_equal_i(back.screens[3].kind, SportScreenKind_Map);
  cl_assert_equal_i(back.screens[1].data.fields[3], SportMetric_AvgPower);
}

void test_sport_config__encode_needs_room(void) {
  uint8_t buf[SPORT_CONFIG_FILE_SIZE];
  cl_assert_equal_i(sport_config_encode(&s_cfg, SPORT_RUN, buf, sizeof(buf) - 1), 0);
}

void test_sport_config__corrupt_files_are_refused_and_leave_the_settings(void) {
  uint8_t good[SPORT_CONFIG_FILE_SIZE];
  uint8_t buf[SPORT_CONFIG_FILE_SIZE];
  SportConfig out;

  prv_encode(&s_cfg, good);
  memset(&out, 0x5a, sizeof(out));
  const SportConfig untouched = out;

  // Each byte flipped: the CRC catches it
  for (size_t i = 0; i < sizeof(buf); i++) {
    memcpy(buf, good, sizeof(buf));
    buf[i] ^= 0x10;
    cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));
  }
  cl_assert_equal_m(&out, &untouched, sizeof(out));

  // Short, long, erased, zeroed
  cl_assert(!sport_config_decode(good, sizeof(good) - 1, SPORT_RUN, &out));
  cl_assert(!sport_config_decode(good, 0, SPORT_RUN, &out));
  memset(buf, 0xff, sizeof(buf));
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));
  memset(buf, 0, sizeof(buf));
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // Another sport's file
  cl_assert(!sport_config_decode(good, sizeof(good), SPORT_BIKE, &out));
  cl_assert_equal_m(&out, &untouched, sizeof(out));
}

void test_sport_config__well_formed_but_invalid_files_are_refused(void) {
  uint8_t buf[SPORT_CONFIG_FILE_SIZE];
  SportConfig out;

  // Version
  prv_encode(&s_cfg, buf);
  buf[4] = 2;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // Unknown flags
  prv_encode(&s_cfg, buf);
  buf[7] |= 0x80;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // Too many screens
  prv_encode(&s_cfg, buf);
  buf[6] = SPORT_CONFIG_MAX_SCREENS + 1;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // A metric from a later firmware
  prv_encode(&s_cfg, buf);
  buf[12 + 3] = SportMetricCount;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // Five fields
  prv_encode(&s_cfg, buf);
  buf[12 + 2] = 5;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // No map
  prv_encode(&s_cfg, buf);
  buf[12 + 4 * 7] = SportScreenKind_Data;
  buf[12 + 4 * 7 + 2] = 1;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // An auto-lap not offered
  prv_encode(&s_cfg, buf);
  buf[8] = 3;
  prv_recrc(buf);
  cl_assert(!sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));

  // And the untouched one is read
  prv_encode(&s_cfg, buf);
  cl_assert(sport_config_decode(buf, sizeof(buf), SPORT_RUN, &out));
}

// Screens /////////////////////////////////////////////////////////////////////////////////////////

void test_sport_config__shown_skips_the_map_when_off(void) {
  cl_assert_equal_i(sport_config_shown(&s_cfg, 4), 4);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 5), -1);

  sport_config_move(&s_cfg, 4, -1);
  sport_config_move(&s_cfg, 3, -1);
  cl_assert_equal_i(sport_config_map_index(&s_cfg), 2);
  s_cfg.screens[2].off = true;
  cl_assert_equal_i(sport_config_num_shown(&s_cfg), 4);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 0), 0);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 1), 1);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 2), 3);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 3), 4);
  cl_assert_equal_i(sport_config_shown(&s_cfg, 4), -1);
}

void test_sport_config__insert_up_to_the_limit(void) {
  const SportScreen one = {1, {SportMetric_HeartRate}};

  cl_assert(sport_config_insert(&s_cfg, 0, &one));
  cl_assert_equal_i(s_cfg.screens[0].data.fields[0], SportMetric_HeartRate);
  cl_assert_equal_i(s_cfg.screens[1].data.fields[0], SportMetric_Timer);
  cl_assert(sport_config_insert(&s_cfg, s_cfg.num_screens, &one));
  cl_assert_equal_i(s_cfg.screens[s_cfg.num_screens - 1].kind, SportScreenKind_Data);
  while (s_cfg.num_screens < SPORT_CONFIG_MAX_SCREENS) {
    cl_assert(sport_config_insert(&s_cfg, 2, &one));
  }
  cl_assert(!sport_config_insert(&s_cfg, 2, &one));
  cl_assert(sport_config_valid(&s_cfg));

  // Nowhere past the end, nor an invalid screen
  prv_run_defaults(&s_cfg);
  cl_assert(!sport_config_insert(&s_cfg, s_cfg.num_screens + 1, &one));
  const SportScreen none = {0};
  cl_assert(!sport_config_insert(&s_cfg, 0, &none));
}

void test_sport_config__remove_keeps_the_map_and_a_data_screen(void) {
  cl_assert(!sport_config_remove(&s_cfg, 4));
  cl_assert(!sport_config_remove(&s_cfg, 9));
  cl_assert(sport_config_remove(&s_cfg, 1));
  cl_assert_equal_i(s_cfg.num_screens, 4);
  cl_assert_equal_i(s_cfg.screens[1].data.fields[0], SportMetric_HeartRate);
  cl_assert(sport_config_remove(&s_cfg, 0));
  cl_assert(sport_config_remove(&s_cfg, 0));
  cl_assert_equal_i(sport_config_num_data(&s_cfg), 1);
  cl_assert(!sport_config_remove(&s_cfg, 0));
  cl_assert(sport_config_valid(&s_cfg));
}

void test_sport_config__move(void) {
  cl_assert_equal_i(sport_config_move(&s_cfg, 0, -1), 0);
  cl_assert_equal_i(sport_config_move(&s_cfg, 4, 1), 4);
  cl_assert_equal_i(sport_config_move(&s_cfg, 4, -1), 3);
  cl_assert_equal_i(s_cfg.screens[3].kind, SportScreenKind_Map);
  cl_assert_equal_i(s_cfg.screens[4].data.fields[0], SportMetric_Elevation);
  cl_assert_equal_i(sport_config_move(&s_cfg, 0, 1), 1);
  cl_assert_equal_i(s_cfg.screens[0].data.fields[0], SportMetric_AvgPace);
  cl_assert_equal_i(s_cfg.screens[1].data.fields[0], SportMetric_Timer);
  cl_assert(sport_config_valid(&s_cfg));
}

void test_sport_config__layout_keeps_fields_and_fills_new_ones(void) {
  SportScreen s = s_run_screens[0];

  // Timer, Distance, Pace: the fourth is the next not on it
  cl_assert(sport_screen_set_layout(&s, 4));
  cl_assert_equal_i(s.num_fields, 4);
  cl_assert_equal_i(s.fields[0], SportMetric_Timer);
  cl_assert_equal_i(s.fields[2], SportMetric_Pace);
  cl_assert_equal_i(s.fields[3], SportMetric_HeartRate);

  cl_assert(sport_screen_set_layout(&s, 1));
  cl_assert_equal_i(s.num_fields, 1);
  cl_assert_equal_i(s.fields[0], SportMetric_Timer);

  // Grown again: fields left from before are not kept, new ones are picked
  cl_assert(sport_screen_set_layout(&s, 2));
  cl_assert_equal_i(s.fields[1], SportMetric_Distance);

  cl_assert(!sport_screen_set_layout(&s, 0));
  cl_assert(!sport_screen_set_layout(&s, SPORT_SCREEN_MAX_FIELDS + 1));
  cl_assert_equal_i(s.num_fields, 2);

  // An empty screen gets the first ones
  SportScreen e = {0};
  cl_assert(sport_screen_set_layout(&e, 3));
  cl_assert_equal_i(e.fields[0], SportMetric_Timer);
  cl_assert_equal_i(e.fields[1], SportMetric_Distance);
  cl_assert_equal_i(e.fields[2], SportMetric_Pace);
}

void test_sport_config__set_field(void) {
  SportScreen s = s_run_screens[0];

  cl_assert(sport_screen_set_field(&s, 2, SportMetric_Speed));
  cl_assert_equal_i(s.fields[2], SportMetric_Speed);
  cl_assert(!sport_screen_set_field(&s, 3, SportMetric_Speed));
  cl_assert(!sport_screen_set_field(&s, 0, SportMetricCount));
  cl_assert_equal_i(s.fields[0], SportMetric_Timer);
}

void test_sport_config__auto_lap_options(void) {
  cl_assert_equal_i(sport_config_auto_lap_index(0), 0);
  cl_assert_equal_i(sport_config_auto_lap_index(10), 2);
  cl_assert_equal_i(sport_config_auto_lap_index(11), -1);
  cl_assert_equal_i(sport_config_auto_lap_tenths(4), 50);
  cl_assert_equal_i(sport_config_auto_lap_tenths(-1), 0);
  cl_assert_equal_i(sport_config_auto_lap_tenths(SPORT_CONFIG_NUM_AUTO_LAPS), 0);
}

void test_sport_config__gnss_bars(void) {
  cl_assert_equal_i(sport_gnss_bars(false, 12, 8), 0);
  cl_assert_equal_i(sport_gnss_bars(true, 12, 8), 4);
  cl_assert_equal_i(sport_gnss_bars(true, 12, 10), 4);
  cl_assert_equal_i(sport_gnss_bars(true, 9, 14), 3);
  cl_assert_equal_i(sport_gnss_bars(true, 9, 22), 2);
  cl_assert_equal_i(sport_gnss_bars(true, 9, 40), 1);
  // Few satellites cap it
  cl_assert_equal_i(sport_gnss_bars(true, 4, 9), 2);
  // No HDOP: the satellites
  cl_assert_equal_i(sport_gnss_bars(true, 11, 0), 3);
  cl_assert_equal_i(sport_gnss_bars(true, 7, 0), 2);
  cl_assert_equal_i(sport_gnss_bars(true, 4, 0), 1);
  for (int s = 0; s < 30; s++) {
    for (int h = 0; h < 100; h += 3) {
      cl_assert(sport_gnss_bars(true, s, h) >= 1);
      cl_assert(sport_gnss_bars(true, s, h) <= SPORT_GNSS_MAX_BARS);
    }
  }
}

// Metric groups ///////////////////////////////////////////////////////////////////////////////////

void test_sport_config__every_metric_in_one_group_with_a_name(void) {
  int seen[SportMetricCount] = {0};
  SportMetric members[SportMetricCount];

  for (int g = 0; g < SportMetricGroupCount; g++) {
    const size_t n = sport_metric_group_members(g, members, PBL_ARRAY_SIZE(members));
    cl_assert(n > 0);
    cl_assert(sport_metric_group_name(g)[0] != '\0');
    for (size_t i = 0; i < n; i++) {
      cl_assert_equal_i(sport_metric_group(members[i]), g);
      seen[members[i]]++;
    }
  }
  for (int m = 0; m < SportMetricCount; m++) {
    cl_assert_equal_i(seen[m], 1);
    cl_assert(sport_metric_name(m)[0] != '\0');
    cl_assert(sport_metric_label(m)[0] != '\0');
  }
}

void test_sport_config__group_members_counts_past_max(void) {
  SportMetric two[2];

  cl_assert_equal_i(sport_metric_group_members(SportMetricGroup_PaceSpeed, two, 2), 7);
  cl_assert_equal_i(two[0], SportMetric_Pace);
  cl_assert_equal_i(two[1], SportMetric_AvgPace);
  cl_assert_equal_i(sport_metric_group(SportMetric_Clock), SportMetricGroup_Other);
  cl_assert_equal_s(sport_metric_group_name(SportMetricGroup_HeartRate), "Heart rate");
}
