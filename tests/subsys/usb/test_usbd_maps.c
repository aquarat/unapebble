/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The debug builds' device: the developer access's two serial ports (interfaces 0 to 3), the
// workouts' drive (4), the maps transfer (5).

#include "usbd_maps.h"

void test_usbd_maps__initialize(void) {
  s_speed = PBL_UDC_SPEED_HIGH;
  cl_assert_equal_i(pbl_usbd_enable(), 0);
}

void test_usbd_maps__cleanup(void) {
  cl_assert_equal_i(pbl_usbd_disable(), 0);
}

void test_usbd_maps__config_desc(void) {
  const size_t off = prv_walk_config(6U);

  // After the ports' IN 1 to 4 and OUT 1 and 2, and the drive's 0x85 and 0x03
  prv_assert_maps(off, 5U, 0x04U, 0x86U);
}

void test_usbd_maps__ms_os_20(void) {
  prv_assert_ms_os_20(5U);
}

void test_usbd_maps__webusb(void) {
  prv_assert_webusb();
}

void test_usbd_maps__configured(void) {
  prv_assert_configured(4U);
}
