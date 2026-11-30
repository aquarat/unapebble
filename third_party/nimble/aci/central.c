/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

/*
 * GAP's observer and central roles: scanning with the chip's observation procedure, connecting
 * with its direct connection procedure, turned into NimBLE's discovery and connection events
 * (decision 261130-110613-02). The connections themselves, once made, are gap.c's.
 */

#include "aci_priv.h"

#include <errno.h>

#include <pbl/logging/logging.h>

#include <nimble/nimble_port.h>

PBL_LOG_MODULE_DECLARE(nimble_aci, CONFIG_NIMBLE_ACI_BLUENRG2_LOG_LEVEL);

// NimBLE's defaults for a scan or a connection given no parameters
#define SCAN_ITVL_DEFAULT      0x0010U
#define SCAN_WINDOW_DEFAULT    0x0010U
#define CONN_ITVL_MIN_DEFAULT  0x0018U
#define CONN_ITVL_MAX_DEFAULT  0x0028U
#define CONN_TIMEOUT_DEFAULT   0x0100U
#define CONN_CE_LEN_DEFAULT    0x0010U
#define ADV_REPORT_HEADER_SIZE 9U

static bool s_supported;

static bool s_disc_active;
static ble_gap_event_fn *s_disc_cb;
static void *s_disc_arg;
static struct ble_npl_callout s_disc_timer;

static bool s_conn_active;
static ble_gap_event_fn *s_conn_cb;
static void *s_conn_arg;
static struct ble_npl_callout s_conn_timer;

static int prv_cmd(uint16_t op, const void *par, uint8_t len) {
  return aci_hs_err(aci_cmd(op, par, len, nullptr, nullptr));
}

static void prv_terminate_proc(uint8_t code) {
  int rc = aci_cmd(ACI_OP_GAP_TERMINATE_PROC, &code, 1U, nullptr, nullptr);

  // Refused when the procedure is already over
  if (rc != 0) {
    PBL_LOG_DBG("Procedure %02x not terminated (%d)", code, rc);
  }
}

// --- Discovery ---------------------------------------------------------------------------------

static void prv_disc_complete(int reason) {
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC_COMPLETE};
  ble_gap_event_fn *cb = s_disc_cb;
  void *arg = s_disc_arg;

  s_disc_active = false;
  s_disc_cb = nullptr;
  event.disc_complete.reason = reason;
  if (cb != nullptr) {
    (void)cb(&event, arg);
  }
}

static void prv_disc_timer_fn(struct ble_npl_event *ev) {
  if (!s_disc_active) {
    return;
  }

  prv_terminate_proc(ACI_GAP_PROC_OBSERVATION);
  prv_disc_complete(0);
}

int ble_gap_disc(uint8_t own_addr_type, int32_t duration_ms,
                 const struct ble_gap_disc_params *disc_params, ble_gap_event_fn *cb,
                 void *cb_arg) {
  uint8_t par[8];
  uint8_t *p;
  int rc;

  if (!ble_hs_synced()) {
    return BLE_HS_ENOTSYNCED;
  }
  if (!s_supported) {
    return BLE_HS_ENOTSUP;
  }
  if (s_disc_active) {
    return BLE_HS_EALREADY;
  }
  if (s_conn_active) {
    return BLE_HS_EBUSY;
  }

  p = aci_put_le16(par, disc_params->itvl != 0U ? disc_params->itvl : SCAN_ITVL_DEFAULT);
  p = aci_put_le16(p, disc_params->window != 0U ? disc_params->window : SCAN_WINDOW_DEFAULT);
  *p++ = disc_params->passive ? 0x00U : 0x01U;
  *p++ = own_addr_type;
  *p++ = disc_params->filter_duplicates ? 0x01U : 0x00U;
  *p = disc_params->filter_policy;

  s_disc_cb = cb;
  s_disc_arg = cb_arg;
  rc = prv_cmd(ACI_OP_GAP_START_OBSERVATION, par, sizeof(par));
  if (rc != 0) {
    s_disc_cb = nullptr;
    PBL_LOG_WRN("Scanning refused (%d)", rc);
    return rc;
  }
  s_disc_active = true;

  if (duration_ms != BLE_HS_FOREVER) {
    ble_npl_callout_reset(&s_disc_timer, ble_npl_time_ms_to_ticks32((uint32_t)duration_ms));
  }

  return 0;
}

int ble_gap_disc_cancel(void) {
  if (!s_disc_active) {
    return BLE_HS_EALREADY;
  }

  ble_npl_callout_stop(&s_disc_timer);
  s_disc_active = false;
  s_disc_cb = nullptr;
  prv_terminate_proc(ACI_GAP_PROC_OBSERVATION);

  return 0;
}

int ble_gap_disc_active(void) {
  return s_disc_active;
}

// One report of an LE Advertising Report event, as the chip lays them out: each report's fields
// together. Its length, or 0 if it does not fit.
size_t aci_central_parse_adv_report(const uint8_t *p, size_t n, struct ble_gap_disc_desc *desc) {
  size_t len;

  if (n < ADV_REPORT_HEADER_SIZE + 1U) {
    return 0U;
  }
  len = p[8];
  if (len > BLE_HS_ADV_MAX_SZ || n < ADV_REPORT_HEADER_SIZE + len + 1U) {
    return 0U;
  }

  *desc = (struct ble_gap_disc_desc){
    .event_type = p[0],
    .length_data = (uint8_t)len,
    .addr.type = p[1],
    .rssi = (int8_t)p[ADV_REPORT_HEADER_SIZE + len],
    .data = &p[ADV_REPORT_HEADER_SIZE],
  };
  memcpy(desc->addr.val, &p[2], 6U);

  return ADV_REPORT_HEADER_SIZE + len + 1U;
}

void aci_central_rx_adv_report(const uint8_t *p, size_t n) {
  uint8_t num;

  if (n < 1U || !s_disc_active) {
    return;
  }

  num = p[0];
  p++;
  n--;
  for (uint8_t i = 0U; i < num; i++) {
    struct ble_gap_event event = {.type = BLE_GAP_EVENT_DISC};
    size_t used = aci_central_parse_adv_report(p, n, &event.disc);

    if (used == 0U) {
      return;
    }
    // The callback may cancel the scan
    if (s_disc_active && s_disc_cb != nullptr) {
      (void)s_disc_cb(&event, s_disc_arg);
    }
    p += used;
    n -= used;
  }
}

// --- Connection --------------------------------------------------------------------------------

// The procedure ended without a connection: its callback hears why.
static void prv_conn_failed(int status) {
  struct ble_gap_event event = {.type = BLE_GAP_EVENT_CONNECT};
  ble_gap_event_fn *cb = s_conn_cb;
  void *arg = s_conn_arg;

  ble_npl_callout_stop(&s_conn_timer);
  s_conn_active = false;
  s_conn_cb = nullptr;
  event.connect.status = status;
  event.connect.conn_handle = BLE_HS_CONN_HANDLE_NONE;
  (void)aci_gap_call(&event, cb, arg);
}

static void prv_conn_timer_fn(struct ble_npl_event *ev) {
  if (!s_conn_active) {
    return;
  }

  prv_terminate_proc(ACI_GAP_PROC_DIRECT_CONN);
  prv_conn_failed(BLE_HS_ETIMEOUT);
}

int ble_gap_connect(uint8_t own_addr_type, const ble_addr_t *peer_addr, int32_t duration_ms,
                    const struct ble_gap_conn_params *params, ble_gap_event_fn *cb, void *cb_arg) {
  const struct ble_gap_conn_params dflt = {
    .scan_itvl = SCAN_ITVL_DEFAULT,
    .scan_window = SCAN_WINDOW_DEFAULT,
    .itvl_min = CONN_ITVL_MIN_DEFAULT,
    .itvl_max = CONN_ITVL_MAX_DEFAULT,
    .supervision_timeout = CONN_TIMEOUT_DEFAULT,
    .min_ce_len = CONN_CE_LEN_DEFAULT,
    .max_ce_len = CONN_CE_LEN_DEFAULT,
  };
  uint8_t par[25];
  uint8_t *p;
  int rc;

  if (!ble_hs_synced()) {
    return BLE_HS_ENOTSYNCED;
  }
  if (!s_supported) {
    return BLE_HS_ENOTSUP;
  }
  if (peer_addr == nullptr) {
    return BLE_HS_EINVAL;
  }
  if (s_conn_active) {
    return BLE_HS_EALREADY;
  }
  if (s_disc_active) {
    return BLE_HS_EBUSY;
  }
  if (params == nullptr) {
    params = &dflt;
  }

  p = aci_put_le16(par, params->scan_itvl);
  p = aci_put_le16(p, params->scan_window);
  *p++ = peer_addr->type;
  memcpy(p, peer_addr->val, 6U);
  p += 6;
  *p++ = own_addr_type;
  p = aci_put_le16(p, params->itvl_min);
  p = aci_put_le16(p, params->itvl_max);
  p = aci_put_le16(p, params->latency);
  p = aci_put_le16(p, params->supervision_timeout);
  p = aci_put_le16(p, params->min_ce_len);
  (void)aci_put_le16(p, params->max_ce_len);

  s_conn_cb = cb;
  s_conn_arg = cb_arg;
  rc = prv_cmd(ACI_OP_GAP_CREATE_CONNECTION, par, sizeof(par));
  if (rc != 0) {
    s_conn_cb = nullptr;
    PBL_LOG_WRN("Connecting refused (%d)", rc);
    return rc;
  }
  s_conn_active = true;

  if (duration_ms != BLE_HS_FOREVER) {
    ble_npl_callout_reset(&s_conn_timer, ble_npl_time_ms_to_ticks32(
                                             duration_ms > 0 ? (uint32_t)duration_ms : 30000U));
  }

  return 0;
}

int ble_gap_conn_cancel(void) {
  if (!s_conn_active) {
    return BLE_HS_EALREADY;
  }

  prv_terminate_proc(ACI_GAP_PROC_DIRECT_CONN);
  // As NimBLE: the callback hears of it
  prv_conn_failed(BLE_HS_EAPP);

  return 0;
}

int ble_gap_conn_active(void) {
  return s_conn_active;
}

bool aci_central_conn_complete(uint8_t status, uint8_t role, ble_gap_event_fn **cb, void **arg) {
  // A connection the chip made as a peripheral, or an advertising that timed out, is gap.c's
  if (!s_conn_active || (status == 0U && role != 0x00U) || status == BLE_ERR_DIR_ADV_TMO) {
    return false;
  }

  if (status != 0U) {
    prv_conn_failed(BLE_HS_HCI_ERR(status));
    return true;
  }

  ble_npl_callout_stop(&s_conn_timer);
  *cb = s_conn_cb;
  *arg = s_conn_arg;
  s_conn_active = false;
  s_conn_cb = nullptr;

  return true;
}

bool aci_central_rx_vs(uint16_t code, const uint8_t *p, size_t n) {
  if (code != ACI_VS_GAP_PROC_COMPLETE || n < 2U) {
    return false;
  }

  switch (p[0]) {
    case ACI_GAP_PROC_OBSERVATION:
      // Ended by the chip, not by a cancel or the timer
      if (s_disc_active) {
        ble_npl_callout_stop(&s_disc_timer);
        prv_disc_complete(p[1] == 0U ? 0 : BLE_HS_HCI_ERR(p[1]));
      }
      return true;
    case ACI_GAP_PROC_DIRECT_CONN:
      // Its success comes as the connection
      if (s_conn_active && p[1] != 0U) {
        prv_conn_failed(BLE_HS_HCI_ERR(p[1]));
      }
      return true;
    default:
      return false;
  }
}

void aci_central_set_supported(bool supported) {
  s_supported = supported;
}

void aci_central_reset(void) {
  ble_npl_callout_stop(&s_disc_timer);
  if (s_disc_active) {
    prv_disc_complete(BLE_HS_ECONTROLLER);
  }
  if (s_conn_active) {
    prv_conn_failed(BLE_HS_ECONTROLLER);
  }
}

void aci_central_init(void) {
  ble_npl_callout_init(&s_disc_timer, nimble_port_get_dflt_eventq(), prv_disc_timer_fn, nullptr);
  ble_npl_callout_init(&s_conn_timer, nimble_port_get_dflt_eventq(), prv_conn_timer_fn, nullptr);
}
