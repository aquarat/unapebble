/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "nmea.h"
#include "pair.h"

#include <stdio.h>
#include <string.h>

#include <clar.h>

static char s_buf[PAIR_AID_MAX_LEN];

// A request's fields, from its body, as the driver splits them
static int prv_split(const char *body, char *line, size_t len, char **fields) {
  snprintf(line, len, "$%s*%02X", body, nmea_checksum(body));
  cl_assert(nmea_checksum_ok(line));
  return nmea_split(line, fields, NMEA_MAX_FIELDS);
}

static bool prv_request(const char *body, struct pbl_gnss_assist_request *req) {
  char line[NMEA_MAX_LEN + 8];
  char *fields[NMEA_MAX_FIELDS];
  int n = prv_split(body, line, sizeof(line), fields);

  return pair_parse_request(fields, n, req);
}

// Requests ///////////////////////////////////////////////////////////////////////////////////////

void test_pair__requests_of_time_and_position(void) {
  struct pbl_gnss_assist_request req;

  // As the receiver sends them at power-up (hardware.md, 2.6.1)
  cl_assert(prv_request("PAIR010,1,-1", &req));
  cl_assert_equal_i(req.type, PBL_GNSS_ASSIST_TIME);
  cl_assert(prv_request("PAIR010,2,-1", &req));
  cl_assert_equal_i(req.type, PBL_GNSS_ASSIST_POSITION);
}

void test_pair__request_of_orbits(void) {
  struct pbl_gnss_assist_request req;

  // GPS week 2447, Monday 2026-11-30 03:00 GPS: hour 411123
  cl_assert(prv_request("PAIR010,0,0,2447,97200", &req));
  cl_assert_equal_i(req.type, PBL_GNSS_ASSIST_ORBITS);
  cl_assert_equal_i(req.system, PBL_GNSS_SYSTEM_GPS);
  cl_assert_equal_i(req.gps_hour, 2447U * 168U + 27U);

  cl_assert(prv_request("PAIR010,0,1,2447,0", &req));
  cl_assert_equal_i(req.system, PBL_GNSS_SYSTEM_GLONASS);
  cl_assert_equal_i(req.gps_hour, 2447U * 168U);
}

void test_pair__requests_refused(void) {
  struct pbl_gnss_assist_request req;

  // No time, a constellation out of range, a time of week past the week, the ionosphere
  cl_assert(!prv_request("PAIR010,0,0", &req));
  cl_assert(!prv_request("PAIR010,0,5,2447,0", &req));
  cl_assert(!prv_request("PAIR010,0,0,2447,604800", &req));
  cl_assert(!prv_request("PAIR010,0,0,0,0", &req));
  cl_assert(!prv_request("PAIR010,0,0,x,0", &req));
  cl_assert(!prv_request("PAIR010,6,-1,2447,0,51.5,-0.1", &req));
  cl_assert(!prv_request("PAIR011,001", &req));
  cl_assert(!prv_request("PAIR010,1", &req));
}

// Time ///////////////////////////////////////////////////////////////////////////////////////////

void test_pair__time(void) {
  char line[64];

  // UNA's kernel's example (AirohaBase.cpp): $PAIR590,2019,02,10,09,00,58*3B
  cl_assert(pair_format_time(s_buf, sizeof(s_buf), 1549789258) > 0U);
  cl_assert_equal_s(s_buf, "PAIR590,2019,02,10,09,00,58");
  snprintf(line, sizeof(line), "$%s*%02X", s_buf, nmea_checksum(s_buf));
  cl_assert_equal_s(line, "$PAIR590,2019,02,10,09,00,58*3B");

  // A leap day, the turn of a year
  cl_assert(pair_format_time(s_buf, sizeof(s_buf), 1709251199) > 0U);
  cl_assert_equal_s(s_buf, "PAIR590,2024,02,29,23,59,59");
  cl_assert(pair_format_time(s_buf, sizeof(s_buf), 1798761600) > 0U);
  cl_assert_equal_s(s_buf, "PAIR590,2027,01,01,00,00,00");
}

void test_pair__time_refused(void) {
  // Before GPS time began, or into a buffer too small
  cl_assert_equal_i(pair_format_time(s_buf, sizeof(s_buf), 0), 0);
  cl_assert_equal_i(pair_format_time(s_buf, 20U, 1549789258), 0);
}

// Position ///////////////////////////////////////////////////////////////////////////////////////

void test_pair__position(void) {
  char line[96];

  // UNA's kernel's example: $PAIR600,45.000000,-30.000000,175.0,50.0,50.0,0,100.0*0D
  cl_assert(pair_format_position(s_buf, sizeof(s_buf), 450000000, -300000000, 17500, 50U, 100U) >
            0U);
  cl_assert_equal_s(s_buf, "PAIR600,45.000000,-30.000000,175.0,50.0,50.0,0,100.0");
  snprintf(line, sizeof(line), "$%s*%02X", s_buf, nmea_checksum(s_buf));
  cl_assert_equal_s(line, "$PAIR600,45.000000,-30.000000,175.0,50.0,50.0,0,100.0*0D");
}

void test_pair__position_rounding_and_signs(void) {
  // 1e-7 degrees to 1e-6, half away from zero; centimetres to tenths of a metre
  cl_assert(pair_format_position(s_buf, sizeof(s_buf), 515007295, -1246055, -1234, 10000U, 100U) >
            0U);
  cl_assert_equal_s(s_buf, "PAIR600,51.500730,-0.124606,-12.3,10000.0,10000.0,0,100.0");

  // Less than half a unit below zero is no sign
  cl_assert(pair_format_position(s_buf, sizeof(s_buf), -4, 5, 4, 50U, 100U) > 0U);
  cl_assert_equal_s(s_buf, "PAIR600,0.000000,0.000001,0.0,50.0,50.0,0,100.0");
}

void test_pair__position_refused(void) {
  cl_assert_equal_i(pair_format_position(s_buf, sizeof(s_buf), 900000001, 0, 0, 50U, 100U), 0);
  cl_assert_equal_i(pair_format_position(s_buf, sizeof(s_buf), 0, -1800000001, 0, 50U, 100U), 0);
  cl_assert_equal_i(pair_format_position(s_buf, 30U, 0, 0, 0, 50U, 100U), 0);
}

// EPO ////////////////////////////////////////////////////////////////////////////////////////////

void test_pair__epo_satellites(void) {
  cl_assert_equal_i(pair_epo_sv_system(0), -1);
  cl_assert_equal_i(pair_epo_sv_system(1), PBL_GNSS_SYSTEM_GPS);
  cl_assert_equal_i(pair_epo_sv_prn(32), 32);
  cl_assert_equal_i(pair_epo_sv_system(33), PBL_GNSS_SYSTEM_QZSS);
  cl_assert_equal_i(pair_epo_sv_prn(39), 7);
  cl_assert_equal_i(pair_epo_sv_system(40), -1);
  cl_assert_equal_i(pair_epo_sv_system(65), PBL_GNSS_SYSTEM_GLONASS);
  cl_assert_equal_i(pair_epo_sv_prn(88), 24);
  cl_assert_equal_i(pair_epo_sv_system(101), PBL_GNSS_SYSTEM_GALILEO);
  cl_assert_equal_i(pair_epo_sv_prn(136), 36);
  cl_assert_equal_i(pair_epo_sv_system(190), PBL_GNSS_SYSTEM_BEIDOU);
  cl_assert_equal_i(pair_epo_sv_prn(190), 55);
  cl_assert_equal_i(pair_epo_sv_prn(201), 1);
  cl_assert_equal_i(pair_epo_sv_system(199), -1);
  cl_assert_equal_i(pair_epo_sv_prn(199), 0);
}

void test_pair__epo_record(void) {
  uint8_t rec[PAIR_EPO_RECORD_LEN];

  // Hour 411120 (0x645F0), satellite 10, then bytes counting up
  for (size_t i = 0; i < sizeof(rec); i++) {
    rec[i] = (uint8_t)i;
  }
  rec[0] = 0xF0;
  rec[1] = 0x45;
  rec[2] = 0x06;
  rec[3] = 10;
  rec[4] = 0;
  rec[5] = 0;
  rec[6] = 0;
  rec[7] = 0;
  cl_assert_equal_i(pair_epo_record_hour(rec), 411120U);

  // Words least significant byte first, in hex without leading zeros, the PRN in hex
  cl_assert(pair_format_epo(s_buf, sizeof(s_buf), PBL_GNSS_SYSTEM_GPS, pair_epo_sv_prn(rec[3]),
                            rec) > 0U);
  cl_assert_equal_s(s_buf,
                    "PAIR471,0,A,A0645F0,0,B0A0908,F0E0D0C,13121110,17161514,1B1A1918,"
                    "1F1E1D1C,23222120,27262524,2B2A2928,2F2E2D2C,33323130,37363534,"
                    "3B3A3938,3F3E3D3C,43424140,47464544");

  // A header, and nothing for no satellite or no room
  cl_assert(pair_format_epo(s_buf, sizeof(s_buf), PBL_GNSS_SYSTEM_GALILEO, 0xFE, rec) > 0U);
  cl_assert(strncmp(s_buf, "PAIR471,2,FE,", 13) == 0);
  cl_assert_equal_i(pair_format_epo(s_buf, sizeof(s_buf), PBL_GNSS_SYSTEM_GPS, 0, rec), 0);
  cl_assert_equal_i(pair_format_epo(s_buf, 100U, PBL_GNSS_SYSTEM_GPS, 10, rec), 0);
}

void test_pair__epo_longest(void) {
  uint8_t rec[PAIR_EPO_RECORD_LEN];

  memset(rec, 0xFF, sizeof(rec));
  cl_assert(pair_format_epo(s_buf, sizeof(s_buf), PBL_GNSS_SYSTEM_BEIDOU, 0xFF, rec) > 0U);
  // With '$', the checksum and CR LF
  cl_assert(strlen(s_buf) + 6U <= PAIR_AID_MAX_LEN);
}
