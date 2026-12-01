/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/services/hr_strap.h>

#include <clar.h>

void test_hr_strap_parse__initialize(void) {
}

void test_hr_strap_parse__cleanup(void) {
}

void test_hr_strap_parse__8bit_no_contact_bits(void) {
  const uint8_t v[] = {0x00, 72};
  HrStrapMeasurement m;

  cl_assert(hr_strap_parse_measurement(v, sizeof(v), &m));
  cl_assert_equal_i(m.bpm, 72);
  cl_assert_equal_i(m.contact, HrStrapContact_Unsupported);
  cl_assert(!m.has_energy);
  cl_assert_equal_i(m.num_rr, 0);
}

void test_hr_strap_parse__contact(void) {
  const uint8_t on[] = {0x06, 140};
  const uint8_t off[] = {0x04, 0};
  // Bit 1 alone: not supported, whatever it says
  const uint8_t unsupported[] = {0x02, 90};
  HrStrapMeasurement m;

  cl_assert(hr_strap_parse_measurement(on, sizeof(on), &m));
  cl_assert_equal_i(m.contact, HrStrapContact_Yes);
  cl_assert_equal_i(m.bpm, 140);
  cl_assert(hr_strap_parse_measurement(off, sizeof(off), &m));
  cl_assert_equal_i(m.contact, HrStrapContact_No);
  cl_assert(hr_strap_parse_measurement(unsupported, sizeof(unsupported), &m));
  cl_assert_equal_i(m.contact, HrStrapContact_Unsupported);
}

void test_hr_strap_parse__16bit_energy_rr(void) {
  // As a Polar H10 sends them: 16-bit... here every field, with two RR intervals
  const uint8_t v[] = {0x1f, 0x2c, 0x01, 0x34, 0x12, 0x00, 0x04, 0xcd, 0x01};
  HrStrapMeasurement m;

  cl_assert(hr_strap_parse_measurement(v, sizeof(v), &m));
  cl_assert_equal_i(m.bpm, 300);
  cl_assert_equal_i(m.contact, HrStrapContact_Yes);
  cl_assert(m.has_energy);
  cl_assert_equal_i(m.energy_kj, 0x1234);
  cl_assert_equal_i(m.num_rr, 2);
  cl_assert_equal_i(m.rr[0], 1024);
  cl_assert_equal_i(m.rr[1], 461);
}

void test_hr_strap_parse__rr_8bit(void) {
  const uint8_t v[] = {0x16, 60, 0x00, 0x04, 0x00, 0x00, 0xf0, 0x03, 0x11};
  HrStrapMeasurement m;

  cl_assert(hr_strap_parse_measurement(v, sizeof(v), &m));
  cl_assert_equal_i(m.bpm, 60);
  // A zero interval is none; an odd byte at the end is dropped
  cl_assert_equal_i(m.num_rr, 2);
  cl_assert_equal_i(m.rr[0], 1024);
  cl_assert_equal_i(m.rr[1], 1008);
}

void test_hr_strap_parse__rr_overflow_kept_to_nine(void) {
  uint8_t v[2 + 2 * 12] = {0x10, 70};
  HrStrapMeasurement m;

  for (size_t i = 0; i < 12; i++) {
    v[2 + 2 * i] = (uint8_t)(100 + i);
    v[3 + 2 * i] = 0x03;
  }
  cl_assert(hr_strap_parse_measurement(v, sizeof(v), &m));
  cl_assert_equal_i(m.num_rr, 9);
  cl_assert_equal_i(m.rr[8], 0x0300 + 108);
}

void test_hr_strap_parse__too_short(void) {
  const uint8_t one[] = {0x00};
  const uint8_t short16[] = {0x01, 0x40};
  const uint8_t short_energy[] = {0x08, 70, 0x01};
  HrStrapMeasurement m;

  cl_assert(!hr_strap_parse_measurement(one, sizeof(one), &m));
  cl_assert(!hr_strap_parse_measurement(short16, sizeof(short16), &m));
  cl_assert(!hr_strap_parse_measurement(short_energy, sizeof(short_energy), &m));
}

void test_hr_strap_parse__adv(void) {
  // Flags, the 16-bit UUIDs (Battery, Heart Rate), a shortened then a complete name
  const uint8_t adv[] = {0x02, 0x01, 0x06, 0x05, 0x03, 0x0f, 0x18, 0x0d, 0x18, 0x03, 0x08, 'P',
                         'o',  0x0a, 0x09, 'P',  'o',  'l',  'a',  'r',  ' ',  'H',  '1',  '0'};
  char name[HR_STRAP_NAME_LEN] = "";

  cl_assert(hr_strap_parse_adv(adv, sizeof(adv), name));
  cl_assert_equal_s(name, "Polar H10");
}

void test_hr_strap_parse__adv_no_hrs_long_name_bad_length(void) {
  const uint8_t adv[] = {0x03, 0x03, 0x0f, 0x18, 0x1a, 0x09, 'A', 'B',  'C',  'D', 'E', 'F',
                         'G',  'H',  'I',  'J',  'K',  'L',  'M', 'N',  'O',  'P', 'Q', 'R',
                         'S',  'T',  'U',  'V',  'W',  'X',  'Y', 0x09, 0x03, 0x0d};
  char name[HR_STRAP_NAME_LEN] = "";

  // The last field runs past the end: ignored, with the Heart Rate UUID in it
  cl_assert(!hr_strap_parse_adv(adv, sizeof(adv), name));
  cl_assert_equal_i(strlen(name), HR_STRAP_NAME_LEN - 1);
  cl_assert(strncmp(name, "ABCDEFGHIJKLMNOPQRS", HR_STRAP_NAME_LEN - 1) == 0);

  char kept[HR_STRAP_NAME_LEN] = "Earlier";
  const uint8_t empty[] = {0x00, 0x00};
  cl_assert(!hr_strap_parse_adv(empty, sizeof(empty), kept));
  cl_assert_equal_s(kept, "Earlier");
}
