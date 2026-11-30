/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The maps function (pebble/services/maps/usb.c) with the watch's others, on a high-speed
// controller of 9 endpoints each way: its configuration descriptor walked as lsusb parses it, its
// Microsoft OS 2.0 descriptors and WebUSB's.

#pragma once

#define FAKE_NUM_EPS   9U
#define FAKE_MAX_SPEED PBL_UDC_SPEED_HIGH

#include "fake_udc.h"
#include "maps_priv.h"

#include <stddef.h>

#include <pbl/services/battery/battery_charger.h>
#include <pbl/services/usb_power.h>

#include <applib/event_service_client.h>

// What usb.c needs of the rest of the service
static int s_wakes;
static int s_fed;

void maps_service_wake(void) {
  s_wakes++;
}

void maps_proto_feed(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted,
                     bool framed, const uint8_t *data, size_t len) {
  s_fed += (int)len;
}

void maps_proto_link_closed(struct maps_proto *p, struct maps_link *link, uint16_t tag) {
}

void usb_power_request(enum usb_power_user user, bool on) {
}

bool battery_is_usb_connected(void) {
  return true;
}

void event_service_client_subscribe(EventServiceInfo *service_info) {
}

bool pbl_device_is_ready(const struct pbl_device *dev) {
  return true;
}

static const char s_guid[] = "{8b4f6c2a-1d6a-4e57-9a3c-6d6170730001}";

// The configuration descriptor, as a host parses it: every descriptor's length within the whole,
// interfaces numbered from 0 without a gap, as many as it says, no endpoint twice. Returns the
// offset of the maps interface's descriptor.
static size_t prv_walk_config(uint8_t expect_ifaces) {
  const int total = prv_get_descriptor(PBL_USB_DESC_CONFIGURATION, 0U);
  bool seen_iface[16] = {false};
  bool seen_ep[2][16] = {{false}};
  uint8_t max_iface = 0U;
  size_t maps = 0U;
  size_t off = 0U;

  cl_assert(total > 9);
  cl_assert_equal_i(prv_le16(2U), total);
  cl_assert_equal_i(s_in[4], expect_ifaces);

  while (off < (size_t)total) {
    const uint8_t len = s_in[off];
    const uint8_t type = s_in[off + 1U];

    cl_assert(len >= 2U);
    cl_assert(off + len <= (size_t)total);
    if (type == PBL_USB_DESC_INTERFACE) {
      const uint8_t n = s_in[off + 2U];

      cl_assert_equal_i(len, 9);
      cl_assert(n < 16U);
      if (s_in[off + 3U] == 0U) {
        cl_assert(!seen_iface[n]);
        seen_iface[n] = true;
      }
      max_iface = PBL_MAX(max_iface, n);
      if (s_in[off + 5U] == 0xffU && s_in[off + 6U] == 0x4dU) {
        maps = off;
      }
    } else if (type == PBL_USB_DESC_ENDPOINT) {
      const uint8_t ep = s_in[off + 2U];

      cl_assert_equal_i(len, 7);
      cl_assert((ep & 0x0fU) != 0U);
      cl_assert(!seen_ep[(ep & 0x80U) != 0U][ep & 0x0fU]);
      seen_ep[(ep & 0x80U) != 0U][ep & 0x0fU] = true;
    }
    off += len;
  }

  cl_assert_equal_i(off, total);
  cl_assert_equal_i(max_iface + 1U, expect_ifaces);
  for (uint8_t i = 0; i < expect_ifaces; i++) {
    cl_assert(seen_iface[i]);
  }
  cl_assert(maps != 0U);

  return maps;
}

// The maps interface at off: number, class, its two bulk endpoints of 512 bytes, its name
static void prv_assert_maps(size_t off, uint8_t iface, uint8_t ep_out, uint8_t ep_in) {
  cl_assert_equal_i(s_in[off + 2U], iface);
  cl_assert_equal_i(s_in[off + 4U], 2);
  cl_assert_equal_i(s_in[off + 5U], 0xff);
  cl_assert_equal_i(s_in[off + 6U], 0x4d);
  cl_assert_equal_i(s_in[off + 7U], 0x01);
  cl_assert_equal_i(s_in[off + 9U + 2U], ep_out);
  cl_assert_equal_i(s_in[off + 9U + 3U], PBL_UDC_EP_BULK);
  cl_assert_equal_i(prv_le16(off + 9U + 4U), 512);
  cl_assert_equal_i(s_in[off + 16U + 2U], ep_in);
  cl_assert_equal_i(s_in[off + 16U + 3U], PBL_UDC_EP_BULK);
  cl_assert_equal_i(prv_le16(off + 16U + 4U), 512);

  const uint8_t name = s_in[off + 8U];
  const int len = prv_get_descriptor(PBL_USB_DESC_STRING, name);
  prv_assert_utf16(2U, (size_t)len - 2U, "UNA Watch maps");
}

// The MS OS 2.0 descriptor set: one function subset, of the maps interface, WinUSB with its GUID
static void prv_assert_ms_os_20(uint8_t iface) {
  const int len = prv_vendor(0x01, 0U, 7U);

  cl_assert_equal_i(len, 10 + 8 + 8 + 152);
  cl_assert_equal_i(prv_le16(8U), len);
  cl_assert_equal_i(prv_le16(10U + 2U), 0x0001);
  cl_assert_equal_i(prv_le16(18U + 2U), 0x0002);
  cl_assert_equal_i(s_in[18U + 4U], iface);
  prv_assert_utf16(26U + 20U + 52U, 80U, "{8b4f6c2a-1d6a-4e57-9a3c-6d6170730001}||");
  (void)s_guid;
}

// WebUSB's landing page, the map loader
static void prv_assert_webusb(void) {
  static const char url[] = "unapebble.aquarat.co.uk";
  const int len = prv_vendor(0x02, 1U, 2U);

  cl_assert_equal_i(len, 3 + (int)strlen(url));
  cl_assert_equal_i(s_in[2], 1);
  cl_assert(memcmp(&s_in[3], url, strlen(url)) == 0);
  cl_assert_equal_i(prv_get_descriptor(PBL_USB_DESC_DEVICE, 0U), 18);
  cl_assert_equal_i(prv_le16(2U), 0x0210);
}

// Configured: the OUT endpoint takes a transfer, which reaches the protocol when it ends
static void prv_assert_configured(uint8_t ep_out) {
  memset(s_queued, 0xff, sizeof(s_queued));
  cl_assert_equal_i(prv_request(PBL_USB_TYPE_STANDARD, PBL_USB_REQ_SET_CONFIGURATION, 1U, 0U, 0U),
                    0);
  cl_assert(s_enabled_eps[0][ep_out]);
  maps_usb_poll(nullptr);
  cl_assert_equal_i(s_queued[0][ep_out], 4096);
}
