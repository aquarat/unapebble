/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The release builds' device: the workouts' drive (interface 0), the maps transfer (1).

#include "usbd_maps.h"

void test_usbd_maps_release__initialize(void) {
  s_speed = PBL_UDC_SPEED_HIGH;
  cl_assert_equal_i(pbl_usbd_enable(), 0);
}

void test_usbd_maps_release__cleanup(void) {
  cl_assert_equal_i(pbl_usbd_disable(), 0);
}

void test_usbd_maps_release__config_desc(void) {
  const size_t off = prv_walk_config(2U);

  prv_assert_maps(off, 1U, 0x02U, 0x82U);
}

void test_usbd_maps_release__ms_os_20(void) {
  prv_assert_ms_os_20(1U);
}

void test_usbd_maps_release__webusb(void) {
  prv_assert_webusb();
}

void test_usbd_maps_release__configured(void) {
  prv_assert_configured(2U);
}
