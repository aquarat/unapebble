/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The receiver's assistance from the location service: what it is given for each request, from
// the clock, the kept position and the orbits stored with the maps.

#include "maps_test_util.h"

#include <pbl/drivers/gnss.h>
#include <pbl/fs/fs.h>

#include <fake_pfs.h>
#include <fake_spi_flash.h>
#include <fake_work.h>

// Its statics, for a restart between steps
#include "../../../../pebble/services/location/assist.c"

// 2026-11-30 12:00 UTC; an hour the receiver asks for, and the start of its set
#define NOW_S    1796040000
#define NOW_HOUR 411131U
#define SET_HOUR 411126U

static uint64_t s_now_ms;
static struct pbl_gnss_assist s_given[8];
static uint8_t s_given_records[8][PBL_GNSS_ORBIT_MAX_RECORDS * PBL_GNSS_ORBIT_RECORD_LEN];
static int s_num_given;
static int s_assist_ret;
static uint8_t s_file[128 * 1024];

const struct pbl_gnss *const GNSS = nullptr;

uint64_t pbl_realtime_ms(void) {
  return s_now_ms;
}

int pbl_gnss_assist(const struct pbl_gnss *gnss, const struct pbl_gnss_assist *data) {
  if (s_assist_ret != 0) {
    return s_assist_ret;
  }
  cl_assert(s_num_given < 8);
  s_given[s_num_given] = *data;
  if (data->type == PBL_GNSS_ASSIST_ORBITS) {
    memcpy(s_given_records[s_num_given], data->orbits.records,
           (size_t)data->orbits.count * PBL_GNSS_ORBIT_RECORD_LEN);
  }
  s_num_given++;
  return 0;
}

static void prv_run(void) {
  struct pbl_delayed_work *w;

  while ((w = fake_work_get_next()) != nullptr && fake_work_timeout_ms(w) == 0U) {
    fake_work_fire(w);
  }
}

static void prv_request(uint8_t type, uint8_t system, uint32_t hour) {
  const struct pbl_gnss_assist_request req = {.type = type, .system = system, .gps_hour = hour};

  location_assist_request(&req);
  prv_run();
}

static void prv_fix(int64_t utc, int32_t lat, int32_t lon, uint8_t quality) {
  const struct pbl_gnss_fix fix = {
    .utc_ms = (uint64_t)utc * 1000U,
    .lat_e7 = lat,
    .lon_e7 = lon,
    .alt_cm = 4210,
    .quality = quality
  };

  location_assist_fix(&fix);
  prv_run();
}

static void prv_store_epo(uint32_t first_hour, uint16_t sets, uint16_t per_set) {
  const size_t size = prv_make_epo(s_file, first_hour, sets, per_set, 9, "EPO");
  uint32_t off;

  cl_assert_equal_i(
      maps_store_fs_ops.begin(MapsKind_Epo, (uint32_t)size, pbl_crc32(0, s_file, size), &off),
      MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.write(0, s_file, size), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.commit(), MapsStatus_Ok);
}

// What a restart forgets
static void prv_restart(void) {
  s_last = (struct prv_pos){0};
  s_saved_utc = 0;
  s_loaded = false;
  s_want_time = false;
  s_want_pos = false;
  s_want_save = false;
  s_want_orbits = 0U;
}

void test_location_assist__initialize(void) {
  prv_restart();
  fake_spi_flash_init(0, 0x1000000);
  fake_pfs_mount();
  maps_store_init();
  s_now_ms = (uint64_t)NOW_S * 1000U;
  s_num_given = 0;
  s_assist_ret = 0;
}

void test_location_assist__time(void) {
  prv_request(PBL_GNSS_ASSIST_TIME, 0, 0);
  cl_assert_equal_i(s_num_given, 1);
  cl_assert_equal_i(s_given[0].type, PBL_GNSS_ASSIST_TIME);
  cl_assert(s_given[0].time.utc_ms == (uint64_t)NOW_S * 1000U);

  // A clock never set is not given
  s_now_ms = 1000U;
  prv_request(PBL_GNSS_ASSIST_TIME, 0, 0);
  cl_assert_equal_i(s_num_given, 1);
}

void test_location_assist__accuracy_grows_with_age(void) {
  cl_assert_equal_i(location_assist_accuracy_m(0), 50);
  cl_assert_equal_i(location_assist_accuracy_m(-5), 50);
  cl_assert_equal_i(location_assist_accuracy_m(1800), 1050);
  cl_assert_equal_i(location_assist_accuracy_m(3600 * 10), 20050);
  cl_assert_equal_i(location_assist_accuracy_m(86400), 30000);
}

void test_location_assist__position_kept_and_given(void) {
  struct pbl_fs_dirent e;

  // Nothing yet
  prv_request(PBL_GNSS_ASSIST_POSITION, 0, 0);
  cl_assert_equal_i(s_num_given, 0);

  // No position in a fix without one; a fix is kept at once, the first in a while
  prv_fix(NOW_S - 7200, 515000000, -1250000, PBL_GNSS_FIX_NONE);
  cl_assert(pbl_fs_stat(LOCATION_ASSIST_PATH, &e) != 0);
  prv_fix(NOW_S - 7200, 515000000, -1250000, PBL_GNSS_FIX_3D);
  cl_assert_equal_i(pbl_fs_stat(LOCATION_ASSIST_PATH, &e), 0);
  cl_assert_equal_i(e.size, 28);

  prv_request(PBL_GNSS_ASSIST_POSITION, 0, 0);
  cl_assert_equal_i(s_num_given, 1);
  cl_assert_equal_i(s_given[0].type, PBL_GNSS_ASSIST_POSITION);
  cl_assert_equal_i(s_given[0].position.lat_e7, 515000000);
  cl_assert_equal_i(s_given[0].position.lon_e7, -1250000);
  cl_assert_equal_i(s_given[0].position.alt_cm, 4210);
  // Two hours old
  cl_assert_equal_i(s_given[0].position.acc_m, 4050);
  cl_assert_equal_i(s_given[0].position.acc_vert_m, 4050);
}

void test_location_assist__position_from_the_file(void) {
  prv_fix(NOW_S - 60, 470000000, 85000000, PBL_GNSS_FIX_2D);
  // Later fixes are kept only every 15 minutes, or at the stop
  prv_fix(NOW_S - 30, 471000000, 85000000, PBL_GNSS_FIX_2D);
  location_assist_stopped();
  prv_run();

  // What a restart finds: the file, read at the first request
  prv_restart();
  uint8_t buf[28];
  struct pbl_fs_file f;
  cl_assert(pbl_fs_open(&f, LOCATION_ASSIST_PATH, PBL_FS_O_READ) >= 0);
  cl_assert_equal_i(pbl_fs_read(&f, buf, 28), 28);
  pbl_fs_close(&f);
  cl_assert_equal_i((int32_t)pbl_get_le32(&buf[12]), 471000000);
  cl_assert_equal_i(pbl_get_le32(&buf[8]), NOW_S - 30);

  // A 2D fix's height is not given
  prv_request(PBL_GNSS_ASSIST_POSITION, 0, 0);
  cl_assert_equal_i(s_given[0].position.lat_e7, 471000000);
  cl_assert_equal_i(s_given[0].position.alt_cm, 0);
  cl_assert_equal_i(s_given[0].position.acc_vert_m, 2000);

  // Too old after 30 days
  s_now_ms += 31ULL * 86400U * 1000U;
  prv_request(PBL_GNSS_ASSIST_POSITION, 0, 0);
  cl_assert_equal_i(s_num_given, 1);
}

void test_location_assist__orbits_of_the_set_asked_for(void) {
  // 4 sets of 32 GPS satellites from 411120: set 1 is for 411126 to 411131
  prv_store_epo(411120U, 4, 32);

  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GPS, NOW_HOUR);
  cl_assert_equal_i(s_num_given, 1);
  cl_assert_equal_i(s_given[0].type, PBL_GNSS_ASSIST_ORBITS);
  cl_assert_equal_i(s_given[0].orbits.system, PBL_GNSS_SYSTEM_GPS);
  cl_assert_equal_i(s_given[0].orbits.count, 32);
  cl_assert(!s_given[0].orbits.header);
  cl_assert_equal_m(s_given_records[0], &s_file[64 + 32 * 72], 32 * 72);
  cl_assert_equal_i(
      s_given_records[0][0] | (s_given_records[0][1] << 8) | (s_given_records[0][2] << 16),
      SET_HOUR);

  // None for another constellation, nor past the file
  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GLONASS, NOW_HOUR);
  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GPS, 411120U + 24U);
  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GPS, 411119U);
  cl_assert_equal_i(s_num_given, 1);
}

void test_location_assist__orbits_of_a_mixed_file(void) {
  uint8_t *rec;

  // Sets of 40: GPS 1 to 32, then 8 GLONASS satellites
  const size_t size = prv_make_epo(s_file, 411120U, 2, 40, 1, "GR");
  for (int i = 0; i < 2 * 40; i++) {
    rec = &s_file[64 + i * 72];
    if (i % 40 >= 32) {
      rec[3] = (uint8_t)(65 + i % 40 - 32);
    }
  }
  s_file[24] = 0x03;
  pbl_put_le32(pbl_crc32(0, &s_file[16], size - 16U), &s_file[12]);
  uint32_t off;
  cl_assert_equal_i(
      maps_store_fs_ops.begin(MapsKind_Epo, (uint32_t)size, pbl_crc32(0, s_file, size), &off),
      MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.write(0, s_file, size), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.commit(), MapsStatus_Ok);

  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GLONASS, 411120U);
  cl_assert_equal_i(s_num_given, 1);
  cl_assert_equal_i(s_given[0].orbits.count, 8);
  cl_assert_equal_i(s_given_records[0][3], 65);

  // While the driver still sends them, the GPS orbits are given a little later
  s_assist_ret = -ENOMEM;
  location_assist_request(
      &(struct pbl_gnss_assist_request){.type = PBL_GNSS_ASSIST_ORBITS, .gps_hour = 411125U});
  prv_run();
  struct pbl_delayed_work *w = fake_work_get_next();
  cl_assert(w != nullptr);
  cl_assert_equal_i(fake_work_timeout_ms(w), 2000);
  s_assist_ret = 0;
  fake_work_fire(w);
  cl_assert_equal_i(s_num_given, 2);
  cl_assert_equal_i(s_given[1].orbits.count, 32);
}

void test_location_assist__orbits_of_a_record_of_another_hour(void) {
  // A record whose hour is not its set's is not given
  prv_make_epo(s_file, 411120U, 1, 32, 2, "Odd");
  s_file[64 + 5 * 72] ^= 0x01;
  const size_t size = 64 + 32 * 72;
  pbl_put_le32(pbl_crc32(0, &s_file[16], size - 16U), &s_file[12]);
  uint32_t off;
  cl_assert_equal_i(
      maps_store_fs_ops.begin(MapsKind_Epo, (uint32_t)size, pbl_crc32(0, s_file, size), &off),
      MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.write(0, s_file, size), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_fs_ops.commit(), MapsStatus_Ok);

  prv_request(PBL_GNSS_ASSIST_ORBITS, PBL_GNSS_SYSTEM_GPS, 411121U);
  cl_assert_equal_i(s_given[0].orbits.count, 31);
}
