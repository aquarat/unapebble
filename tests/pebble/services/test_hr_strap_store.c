/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <pbl/fs/fs.h>

#include <clar.h>
#include <fake_pfs.h>
#include <fake_spi_flash.h>
#include <store.h>

void test_hr_strap_store__initialize(void) {
  fake_spi_flash_init(0, 0x1000000);
  fake_pfs_mount();
  pbl_fs_format("/");
}

void test_hr_strap_store__cleanup(void) {
  fake_spi_flash_cleanup();
}

static HrStrapDevice prv_device(uint8_t n, const char *name) {
  HrStrapDevice d = {.addr = {.type = 1, .val = {n, 2, 3, 4, 5, 0xc0}}};

  strncpy(d.name, name, sizeof(d.name) - 1);
  return d;
}

void test_hr_strap_store__none_without_a_file(void) {
  HrStrapDevice out[HR_STRAP_MAX_REMEMBERED];

  cl_assert_equal_i(hr_strap_store_load(out, HR_STRAP_MAX_REMEMBERED), 0);
}

void test_hr_strap_store__saved_and_read_back_replaced(void) {
  HrStrapDevice d[3] = {
    prv_device(1, "Polar H10 A1B2C3D4"), prv_device(2, "HRM-Dual:123456"),
    prv_device(3, "TICKR 9F21")
  };
  HrStrapDevice out[HR_STRAP_MAX_REMEMBERED];

  cl_assert_equal_i(hr_strap_store_save(d, 3), 0);
  cl_assert_equal_i(hr_strap_store_load(out, HR_STRAP_MAX_REMEMBERED), 3);
  cl_assert(memcmp(&out[1].addr, &d[1].addr, sizeof(d[1].addr)) == 0);
  cl_assert_equal_s(out[2].name, "TICKR 9F21");

  // Replaced whole: one forgotten
  cl_assert_equal_i(hr_strap_store_save(&d[1], 2), 0);
  cl_assert_equal_i(hr_strap_store_load(out, HR_STRAP_MAX_REMEMBERED), 2);
  cl_assert_equal_s(out[0].name, "HRM-Dual:123456");

  // Room for fewer than there are
  cl_assert_equal_i(hr_strap_store_load(out, 1), 1);

  cl_assert_equal_i(hr_strap_store_save(d, 0), 0);
  cl_assert_equal_i(hr_strap_store_load(out, HR_STRAP_MAX_REMEMBERED), 0);
  cl_assert(hr_strap_store_save(d, HR_STRAP_MAX_REMEMBERED + 1) < 0);
}

void test_hr_strap_store__a_damaged_file_is_none(void) {
  struct pbl_fs_file f;
  const uint8_t junk[16] = {0x12, 0x34};
  HrStrapDevice out[HR_STRAP_MAX_REMEMBERED];

  cl_assert(pbl_fs_open(&f, HR_STRAP_STORE_PATH, PBL_FS_O_RDWR | PBL_FS_O_CREATE) >= 0);
  cl_assert_equal_i(pbl_fs_truncate(&f, sizeof(junk)), 0);
  cl_assert_equal_i(pbl_fs_write(&f, junk, sizeof(junk)), sizeof(junk));
  pbl_fs_close(&f);
  cl_assert_equal_i(hr_strap_store_load(out, HR_STRAP_MAX_REMEMBERED), 0);
}
