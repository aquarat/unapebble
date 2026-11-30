/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The maps transfer's GATT service (docs/boards/unawatch/maps-format.md): a control characteristic,
// written with response and notifying the watch's frames, and a data characteristic, written
// without response, which the chip reports without a round trip to the host. Both need an
// encrypted link; the peer must be bonded too, which the service checks (pebble/services/maps).
// The control characteristic can also be read, as 35 bytes of zeros: only so that the chip keeps a
// value of the longest frame's length for it, INFO's, rather than one the size of its MTU, as its
// memory for values is short (about a kilobyte for all of them, docs/boards/unawatch/hardware.md).

#include <string.h>

#include <pbl/logging/logging.h>
#include <pbl/services/maps_service.h>
#include <pbl/util/math.h>

#include <bluetooth/services/services.h>
#include <host/ble_hs.h>
#include <host/ble_uuid.h>

PBL_LOG_MODULE_DECLARE(bt, CONFIG_BT_LOG_LEVEL);

// A frame of the watch's: the longest is INFO's
#define CTRL_LEN (3U + 32U)
// The chip's ATT MTU, and its longest value
#define CHIP_MTU  220U
#define DATA_HDR  7U
#define MAX_WRITE 256U

static uint16_t s_ctrl_handle;
static uint16_t s_data_handle;
static struct ble_gap_event_listener s_listener;

static const ble_uuid128_t s_svc_uuid = BLE_UUID128_INIT(MAPS_BLE_UUID128(0x01));
static const ble_uuid128_t s_ctrl_uuid = BLE_UUID128_INIT(MAPS_BLE_UUID128(0x02));
static const ble_uuid128_t s_data_uuid = BLE_UUID128_INIT(MAPS_BLE_UUID128(0x03));

static int prv_access(uint16_t conn_handle, uint16_t attr_handle, struct ble_gatt_access_ctxt *ctxt,
                      void *arg) {
  uint8_t buf[MAX_WRITE];
  struct ble_gap_conn_desc desc;
  uint16_t len;
  bool trusted;

  if (ctxt->op == BLE_GATT_ACCESS_OP_READ_CHR) {
    // Sizes the value at registration
    const uint8_t info[CTRL_LEN] = {};

    return os_mbuf_append(ctxt->om, info, sizeof(info)) == 0 ? 0 : BLE_ATT_ERR_INSUFFICIENT_RES;
  }
  if (ctxt->op != BLE_GATT_ACCESS_OP_WRITE_CHR) {
    return BLE_ATT_ERR_UNLIKELY;
  }

  if (ble_hs_mbuf_to_flat(ctxt->om, buf, sizeof(buf), &len) != 0) {
    return BLE_ATT_ERR_INVALID_ATTR_VALUE_LEN;
  }
  trusted = ble_gap_conn_find(conn_handle, &desc) == 0 && desc.sec_state.encrypted &&
            desc.sec_state.bonded;
  maps_ble_rx(conn_handle, trusted, buf, len);

  return 0;
}

static const struct ble_gatt_svc_def s_svcs[] = {
  {
    .type = BLE_GATT_SVC_TYPE_PRIMARY,
    .uuid = &s_svc_uuid.u,
    .characteristics =
        (struct ble_gatt_chr_def[]){
          {
            .uuid = &s_ctrl_uuid.u,
            .access_cb = prv_access,
            .flags = BLE_GATT_CHR_F_READ | BLE_GATT_CHR_F_READ_ENC | BLE_GATT_CHR_F_WRITE |
                     BLE_GATT_CHR_F_WRITE_ENC | BLE_GATT_CHR_F_NOTIFY,
            .val_handle = &s_ctrl_handle,
          },
          {
            .uuid = &s_data_uuid.u,
            .access_cb = prv_access,
            .flags = BLE_GATT_CHR_F_WRITE_NO_RSP | BLE_GATT_CHR_F_WRITE_ENC,
            .val_handle = &s_data_handle,
          },
          {
            0,
          },
        },
  },
  {
    0,
  },
};

int pbl_bt_maps_send(uint16_t conn, const uint8_t *frame, size_t len) {
  struct os_mbuf *om;

  if (s_ctrl_handle == 0U) {
    return BLE_HS_ENOENT;
  }
  om = ble_hs_mbuf_from_flat(frame, (uint16_t)len);
  if (om == nullptr) {
    return BLE_HS_ENOMEM;
  }

  return ble_gatts_notify_custom(conn, s_ctrl_handle, om);
}

uint16_t pbl_bt_maps_max_data(uint16_t conn) {
  const uint16_t mtu = PBL_MIN(ble_att_mtu(conn), (uint16_t)CHIP_MTU);

  // A write is the MTU less ATT's 3 bytes, a frame of the DATA header and its bytes
  return mtu > 3U + DATA_HDR ? (uint16_t)(mtu - 3U - DATA_HDR) : 0U;
}

static int prv_gap_event(struct ble_gap_event *event, void *arg) {
  if (event->type == BLE_GAP_EVENT_DISCONNECT) {
    maps_ble_closed(event->disconnect.conn.conn_handle);
  }

  return 0;
}

int pbl_bt__maps_init(void) {
  int rc = ble_gatts_count_cfg(s_svcs);

  if (rc == 0) {
    rc = ble_gatts_add_svcs(s_svcs);
  }
  if (rc != 0) {
    PBL_LOG_ERR("Failed to add the maps service: %d", rc);
    return rc;
  }

  // Listeners outlive the services, which are added each time the stack starts
  rc = ble_gap_event_listener_register(&s_listener, prv_gap_event, nullptr);

  return rc == BLE_HS_EALREADY ? 0 : rc;
}
