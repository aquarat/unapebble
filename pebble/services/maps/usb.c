/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The maps transfer over USB: a vendor-class interface (ff/4d/01, "UNA Watch maps") with a bulk
// OUT and a bulk IN endpoint carrying frames as byte streams, WinUSB-bound on Windows by its GUID,
// found by browsers through WebUSB. Its function sorts after the drive's, so the interfaces before
// it keep their numbers. The USB is brought up for it while the Load maps screen is open and the
// watch is plugged in, through the USB power service as the drive does.

#include "maps_priv.h"

#include <stdatomic.h>
#include <string.h>

#include <pbl/drivers/udc.h>
#include <pbl/kernel/compiler.h>
#include <pbl/logging/logging.h>
#include <pbl/services/battery/battery_charger.h>
#include <pbl/services/usb_power.h>
#include <pbl/usb/usbd.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>
#include <pbl/util/size.h>

#include <applib/event_service_client.h>

PBL_LOG_MODULE_DECLARE(service_maps, CONFIG_SERVICE_MAPS_LOG_LEVEL);

#define EP_OUT 1U
#define EP_IN  (PBL_UDC_EP_IN | 2U)

#define CLASS    0xffU
#define SUBCLASS 0x4dU
#define PROTOCOL 0x01U

#define RX_LEN 4096U
#define TX_LEN 512U

static const struct PBL_PACKED {
  struct pbl_usb_desc_iface iface;
  struct pbl_usb_desc_ep out;
  struct pbl_usb_desc_ep in;
} s_desc = {
  .iface =
      {
        .bLength = sizeof(struct pbl_usb_desc_iface),
        .bDescriptorType = PBL_USB_DESC_INTERFACE,
        .bInterfaceNumber = 0U,
        .bNumEndpoints = 2U,
        .bInterfaceClass = CLASS,
        .bInterfaceSubClass = SUBCLASS,
        .bInterfaceProtocol = PROTOCOL,
        .iInterface = 1U,
      },
  .out =
      {
        .bLength = sizeof(struct pbl_usb_desc_ep),
        .bDescriptorType = PBL_USB_DESC_ENDPOINT,
        .bEndpointAddress = EP_OUT,
        .bmAttributes = PBL_UDC_EP_BULK,
        .wMaxPacketSize = PBL_CPU_TO_LE16(64U),
      },
  .in = {
    .bLength = sizeof(struct pbl_usb_desc_ep),
    .bDescriptorType = PBL_USB_DESC_ENDPOINT,
    .bEndpointAddress = EP_IN,
    .bmAttributes = PBL_UDC_EP_BULK,
    .wMaxPacketSize = PBL_CPU_TO_LE16(64U),
  },
};

static const char *const s_strings[] = {"UNA Watch maps"};

PBL_USBD_FUNCTION_DECLARE(una_maps);

static struct {
  // From the interrupt
  atomic_bool configured;
  atomic_bool reset;
  atomic_int rx_ret;
  atomic_bool rx_done;
  atomic_bool tx_busy;
  // The worker's
  bool rx_queued;
  size_t tx_len;
  uint8_t tx[TX_LEN];
  uint8_t rx_buf[RX_LEN] PBL_ALIGNED(PBL_UDC_BUF_ALIGN);
  uint8_t tx_buf[TX_LEN] PBL_ALIGNED(PBL_UDC_BUF_ALIGN);
} s;

static atomic_bool s_allowed;
static atomic_bool s_plugged;
static EventServiceInfo s_battery_info;

static uint8_t prv_ep(uint8_t ep) {
  return pbl_usbd_ep(PBL_USBD_FUNCTION(una_maps), ep);
}

static void prv_configured(bool on) {
  atomic_store(&s.configured, on);
  atomic_store(&s.reset, true);
  atomic_store(&s.tx_busy, false);
  atomic_store(&s.rx_done, false);
  maps_service_wake();
}

static void prv_xfer_done(uint8_t ep, int ret) {
  if (ep == EP_OUT) {
    atomic_store(&s.rx_ret, ret);
    atomic_store(&s.rx_done, true);
  } else if (ep == EP_IN) {
    atomic_store(&s.tx_busy, false);
  }
  maps_service_wake();
}

PBL_USBD_FUNCTION_DEFINE(una_maps) = {
  .desc = &s_desc,
  .desc_len = sizeof(s_desc),
  .strings = s_strings,
  .num_strings = PBL_ARRAY_SIZE(s_strings),
  .configured = prv_configured,
  .xfer_done = prv_xfer_done,
  .winusb_guid = MAPS_WINUSB_GUID,
};

static void prv_send(struct maps_link *link, uint16_t tag, const uint8_t *frame, size_t len) {
  if (!atomic_load(&s.configured)) {
    return;
  }
  if (s.tx_len + len > sizeof(s.tx)) {
    PBL_LOG_WRN("USB frame %02x dropped: the host does not read", frame[2]);
    return;
  }
  memcpy(&s.tx[s.tx_len], frame, len);
  s.tx_len += len;
}

static uint16_t prv_max_data(struct maps_link *link, uint16_t tag) {
  return MAPS_STREAM_DATA;
}

static const struct maps_link_ops s_ops = {
  .send = prv_send,
  .max_data = prv_max_data,
};

static struct maps_link s_link = {
  .ops = &s_ops,
  .transport = MAPS_TRANSPORT_USB,
  .window = MAPS_WINDOW_STREAM,
};

static void prv_rx_queue(void) {
  if (s.rx_queued || !atomic_load(&s.configured)) {
    return;
  }
  s.rx_queued = pbl_udc_ep_queue(UDC, prv_ep(EP_OUT), s.rx_buf, sizeof(s.rx_buf)) == 0;
}

// What waits to go, in short packets: the host's read ends with each
static void prv_tx_kick(void) {
  const size_t n = PBL_MIN(s.tx_len, (size_t)(pbl_usbd_bulk_mps() - 1U));

  if (n == 0U || !atomic_load(&s.configured) || atomic_load(&s.tx_busy)) {
    return;
  }
  memcpy(s.tx_buf, s.tx, n);
  atomic_store(&s.tx_busy, true);
  if (pbl_udc_ep_queue(UDC, prv_ep(EP_IN), s.tx_buf, n) != 0) {
    atomic_store(&s.tx_busy, false);
    return;
  }
  memmove(s.tx, &s.tx[n], s.tx_len - n);
  s.tx_len -= n;
}

void maps_usb_poll(struct maps_proto *p) {
  if (atomic_exchange(&s.reset, false)) {
    // A reset, a disconnection or a new configuration: what was under way is gone
    s.rx_queued = false;
    s.tx_len = 0U;
    maps_proto_link_closed(p, &s_link, 0U);
  }

  if (atomic_exchange(&s.rx_done, false)) {
    const int ret = atomic_load(&s.rx_ret);

    s.rx_queued = false;
    if (ret > 0) {
      maps_proto_feed(p, &s_link, 0U, true, false, s.rx_buf, (size_t)ret);
    }
  }
  prv_rx_queue();
  prv_tx_kick();
}

static void prv_apply(void) {
  usb_power_request(USB_POWER_MAPS, atomic_load(&s_allowed) && atomic_load(&s_plugged));
}

static void prv_battery_connection(PebbleEvent *e, void *context) {
  atomic_store(&s_plugged, e->battery_connection.is_connected);
  prv_apply();
}

void maps_usb_set_allowed(bool allowed) {
  atomic_store(&s_allowed, allowed);
  prv_apply();
}

void maps_usb_init(void) {
  s_battery_info = (EventServiceInfo){
    .type = PEBBLE_BATTERY_CONNECTION_EVENT,
    .handler = prv_battery_connection,
  };
  event_service_client_subscribe(&s_battery_info);
  atomic_store(&s_plugged, battery_is_usb_connected());
}
