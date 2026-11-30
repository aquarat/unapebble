/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <apps/system/sport/hr.h>
#include <clar.h>

static SportSample prv_select(SportHrInput in) {
  SportSample s = {.flags = SportSampleFlag_Fix};

  sport_hr_select(&in, &s);
  return s;
}

void test_sport_hr__initialize(void) {
}

void test_sport_hr__cleanup(void) {
}

void test_sport_hr__nothing(void) {
  const SportSample s = prv_select((SportHrInput){});

  cl_assert(!(s.flags & SportSampleFlag_Hr));
  cl_assert(s.flags & SportSampleFlag_Fix);
  cl_assert_equal_i(s.hr_source, SportHrSource_None);
  cl_assert_equal_i(s.wrist_hr, 0);
  cl_assert_equal_i(s.strap_hr, 0);
}

void test_sport_hr__wrist_alone(void) {
  const SportSample s = prv_select((SportHrInput){.wrist_bpm = 120});

  cl_assert(s.flags & SportSampleFlag_Hr);
  cl_assert_equal_i(s.hr_bpm, 120);
  cl_assert_equal_i(s.hr_source, SportHrSource_Wrist);
  cl_assert_equal_i(s.wrist_hr, 120);
  cl_assert_equal_i(s.strap_hr, 0);
}

void test_sport_hr__strap_with_contact_wins_both_kept(void) {
  const SportSample s = prv_select((SportHrInput){
    .wrist_bpm = 118,
    .strap_connected = true,
    .strap_bpm = 124,
    .strap_contact = SportStrapContact_Yes,
    .strap_age_ms = 400,
  });

  cl_assert(s.flags & SportSampleFlag_Hr);
  cl_assert_equal_i(s.hr_bpm, 124);
  cl_assert_equal_i(s.hr_source, SportHrSource_Strap);
  cl_assert_equal_i(s.wrist_hr, 118);
  cl_assert_equal_i(s.strap_hr, 124);
}

void test_sport_hr__strap_without_contact_report_counts(void) {
  const SportSample s = prv_select((SportHrInput){
    .strap_connected = true,
    .strap_bpm = 90,
    .strap_contact = SportStrapContact_Unknown,
  });

  cl_assert_equal_i(s.hr_source, SportHrSource_Strap);
  cl_assert_equal_i(s.hr_bpm, 90);
}

void test_sport_hr__strap_lost_contact_falls_back_to_wrist(void) {
  const SportSample s = prv_select((SportHrInput){
    .wrist_bpm = 101,
    .strap_connected = true,
    .strap_bpm = 60,
    .strap_contact = SportStrapContact_No,
  });

  cl_assert_equal_i(s.hr_source, SportHrSource_Wrist);
  cl_assert_equal_i(s.hr_bpm, 101);
  // What a strap off the skin reports is not recorded
  cl_assert_equal_i(s.strap_hr, 0);
}

void test_sport_hr__strap_stale_or_disconnected_or_zero(void) {
  SportSample s = prv_select((SportHrInput){
    .wrist_bpm = 101,
    .strap_connected = true,
    .strap_bpm = 130,
    .strap_contact = SportStrapContact_Yes,
    .strap_age_ms = SPORT_HR_STRAP_MAX_AGE_MS + 1,
  });
  cl_assert_equal_i(s.hr_source, SportHrSource_Wrist);
  cl_assert_equal_i(s.strap_hr, 0);

  s = prv_select((SportHrInput){
    .strap_connected = false,
    .strap_bpm = 130,
    .strap_contact = SportStrapContact_Yes,
  });
  cl_assert_equal_i(s.hr_source, SportHrSource_None);
  cl_assert(!(s.flags & SportSampleFlag_Hr));

  s = prv_select((SportHrInput){
    .wrist_bpm = 99,
    .strap_connected = true,
    .strap_bpm = 0,
    .strap_contact = SportStrapContact_Yes,
  });
  cl_assert_equal_i(s.hr_source, SportHrSource_Wrist);
}

void test_sport_hr__clamped_to_a_byte(void) {
  const SportSample s = prv_select((SportHrInput){
    .strap_connected = true,
    .strap_bpm = 300,
    .strap_contact = SportStrapContact_Yes,
  });

  cl_assert_equal_i(s.hr_bpm, 255);
  cl_assert_equal_i(s.strap_hr, 255);
}
