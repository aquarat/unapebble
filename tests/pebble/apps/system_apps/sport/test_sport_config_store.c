/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/fs/fs.h>
#include <pbl/util/size.h>

#include <apps/system/sport/config.h>
#include <clar.h>
#include <fake_pfs.h>
#include <fake_spi_flash.h>

// A sport's settings file on PFS: kept, per sport, and refused when it is not whole.

#define SPORT_RUN  1
#define SPORT_WALK 3

static const SportScreen s_screens[] = {
  {3, {SportMetric_Timer, SportMetric_Distance, SportMetric_Pace}},
  {2, {SportMetric_HeartRate, SportMetric_Clock}},
};

static SportConfig s_defaults;

static void prv_write_raw(uint8_t sport, const void *data, size_t len) {
  char path[SPORT_CONFIG_PATH_LEN];
  struct pbl_fs_file file;

  sport_config_path(path, sport);
  cl_assert(pbl_fs_open(&file, path, PBL_FS_O_REPLACE | PBL_FS_O_CREATE) >= 0);
  cl_assert_equal_i(pbl_fs_truncate(&file, len), 0);
  cl_assert_equal_i(pbl_fs_write(&file, data, len), (ssize_t)len);
  pbl_fs_close(&file);
}

void test_sport_config_store__initialize(void) {
  fake_spi_flash_init(0, 0x1000000);
  fake_pfs_mount();
  pbl_fs_format("/");
  sport_config_defaults(&s_defaults, s_screens, PBL_ARRAY_SIZE(s_screens), true, 1);
}

void test_sport_config_store__cleanup(void) {
  fake_spi_flash_cleanup();
}

void test_sport_config_store__none_stored_keeps_the_defaults(void) {
  SportConfig cfg = s_defaults;

  cl_assert(!sport_config_load(SPORT_RUN, &cfg));
  cl_assert_equal_m(&cfg, &s_defaults, sizeof(cfg));
}

void test_sport_config_store__saved_per_sport(void) {
  SportConfig run = s_defaults;
  SportConfig walk = s_defaults;
  SportConfig out;

  run.auto_pause = false;
  sport_screen_set_layout(&run.screens[0].data, 4);
  walk.auto_lap_tenths = 20;
  walk.screens[2].off = true;
  cl_assert_equal_i(sport_config_save(SPORT_RUN, &run), 0);
  cl_assert_equal_i(sport_config_save(SPORT_WALK, &walk), 0);

  cl_assert(sport_config_load(SPORT_RUN, &out));
  cl_assert(!out.auto_pause);
  cl_assert_equal_i(out.screens[0].data.num_fields, 4);
  cl_assert_equal_i(out.auto_lap_tenths, 10);

  cl_assert(sport_config_load(SPORT_WALK, &out));
  cl_assert(out.auto_pause);
  cl_assert_equal_i(out.auto_lap_tenths, 20);
  cl_assert(out.screens[2].off);

  // Saved again over the old one
  run.map_scale = 0;
  cl_assert_equal_i(sport_config_save(SPORT_RUN, &run), 0);
  cl_assert(sport_config_load(SPORT_RUN, &out));
  cl_assert_equal_i(out.map_scale, 0);

  // And deleted: the defaults again
  sport_config_delete(SPORT_RUN);
  out = s_defaults;
  cl_assert(!sport_config_load(SPORT_RUN, &out));
  cl_assert(sport_config_load(SPORT_WALK, &out));
}

void test_sport_config_store__invalid_settings_are_not_saved(void) {
  SportConfig bad = s_defaults;

  bad.screens[0].data.num_fields = 0;
  cl_assert(sport_config_save(SPORT_RUN, &bad) < 0);
  cl_assert(!sport_config_load(SPORT_RUN, &bad));
}

void test_sport_config_store__corrupt_or_cut_files_fall_back(void) {
  uint8_t buf[SPORT_CONFIG_FILE_SIZE + 4];
  SportConfig cfg;

  cl_assert_equal_i(sport_config_encode(&s_defaults, SPORT_RUN, buf, sizeof(buf)),
                    SPORT_CONFIG_FILE_SIZE);
  memset(&buf[SPORT_CONFIG_FILE_SIZE], 0, 4);

  // Cut short
  prv_write_raw(SPORT_RUN, buf, SPORT_CONFIG_FILE_SIZE - 3);
  cfg = s_defaults;
  cfg.map_scale = 6;
  cl_assert(!sport_config_load(SPORT_RUN, &cfg));
  cl_assert_equal_i(cfg.map_scale, 6);

  // With bytes after it
  prv_write_raw(SPORT_RUN, buf, sizeof(buf));
  cl_assert(!sport_config_load(SPORT_RUN, &cfg));

  // A byte changed
  buf[20] ^= 1;
  prv_write_raw(SPORT_RUN, buf, SPORT_CONFIG_FILE_SIZE);
  cl_assert(!sport_config_load(SPORT_RUN, &cfg));

  // Whole again
  buf[20] ^= 1;
  prv_write_raw(SPORT_RUN, buf, SPORT_CONFIG_FILE_SIZE);
  cl_assert(sport_config_load(SPORT_RUN, &cfg));
  cl_assert_equal_i(cfg.map_scale, s_defaults.map_scale);
}
