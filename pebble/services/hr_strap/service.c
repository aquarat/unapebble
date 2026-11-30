/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Heart rate straps over Bluetooth, the watch as their central (decision 261130-110613-03).
//
// Every Bluetooth call and callback runs on NimBLE's host thread: the tasks only change what is
// wanted, under s_lock, and kick s_kick, a callout on the host's queue, which does the rest.

#include "store.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>

#include <pbl/kernel/mutex.h>
#include <pbl/kernel/time.h>
#include <pbl/logging/logging.h>
#include <pbl/services/hr_strap.h>
#include <pbl/util/math.h>

#include <host/ble_gap.h>
#include <host/ble_gatt.h>
#include <host/ble_hs.h>
#include <nimble/nimble_port.h>

PBL_LOG_MODULE_DEFINE(service_hr_strap, CONFIG_SERVICE_HR_STRAP_LOG_LEVEL);

#define HRS_UUID  0x180DU
#define HRM_UUID  0x2A37U
#define CCCD_UUID 0x2902U

// Looking for a strap: often at first, then seldom, until it comes back. Scan interval and
// window in 0.625 ms.
#define SEARCH_FAST_MS     30000U
#define SEARCH_FAST_ITVL   96U
#define SEARCH_FAST_WINDOW 48U
#define SEARCH_SLOW_ITVL   2048U
#define SEARCH_SLOW_WINDOW 128U
// Pairing: a quick active scan, scan responses included for the names, for at most this long.
#define PAIR_ITVL   160U
#define PAIR_WINDOW 80U
#define PAIR_MAX_MS 120000U
// Connecting to a strap just heard.
#define CONNECT_MS     10000U
#define CONN_SCAN_ITVL 96U
#define CONN_SCAN_WIN  48U
// A heart rate a second: 400 to 500 ms, no latency, a 6 s supervision timeout.
#define CONN_ITVL_MIN 320U
#define CONN_ITVL_MAX 400U
#define CONN_TIMEOUT  600U
#define CONN_CE_MIN   2U
#define CONN_CE_MAX   8U
// Trying again while the host is down or refuses.
#define RETRY_MS 5000U

typedef enum Link {
  Link_Idle,
  Link_Search,
  Link_Connecting,
  Link_Discovering,
  Link_Subscribed,
} Link;

typedef struct Remembered {
  uint8_t count;
  HrStrapDevice devices[HR_STRAP_MAX_REMEMBERED];
} Remembered;

static PBL_MUTEX_DEFINE(s_lock);

// What the tasks want; under s_lock
static PebbleTaskBitset s_users;
static bool s_held;
static bool s_pair_wanted;
static bool s_pair_active;
static Remembered s_remembered;
static HrStrapDevice s_found[HR_STRAP_MAX_FOUND];
static size_t s_num_found;

// The reading; under s_lock
static uint16_t s_bpm;
static HrStrapContact s_contact;
static uint64_t s_reading_ms;
static bool s_injected;
static uint64_t s_injected_until_ms;
static uint16_t s_rr[HR_STRAP_RR_HISTORY];
static uint32_t s_rr_count;

// The host thread's; the state and the peer's name also read under s_lock
static Link s_link;
static bool s_pairing;
static uint64_t s_pair_since_ms;
static bool s_search_fast;
static uint64_t s_search_since_ms;
static uint16_t s_conn = BLE_HS_CONN_HANDLE_NONE;
static HrStrapDevice s_peer;
static uint16_t s_svc_end;
static uint16_t s_hrm_handle;
static uint16_t s_cccd_handle;
static struct ble_npl_callout s_kick;
static bool s_kick_ready;

static int prv_gap_event(struct ble_gap_event *event, void *arg);

static void prv_kick(uint32_t ms) {
  if (s_kick_ready) {
    ble_npl_callout_reset(&s_kick, ble_npl_time_ms_to_ticks32(ms));
  }
}

static bool prv_addr_eq(const HrStrapAddr *a, const HrStrapAddr *b) {
  return a->type == b->type && memcmp(a->val, b->val, sizeof(a->val)) == 0;
}

static HrStrapAddr prv_addr(const ble_addr_t *addr) {
  HrStrapAddr a = {.type = addr->type};

  memcpy(a.val, addr->val, sizeof(a.val));
  return a;
}

// --- Remembered straps -------------------------------------------------------------------------

static void prv_load(void) {
  s_remembered.count = (uint8_t)hr_strap_store_load(s_remembered.devices, HR_STRAP_MAX_REMEMBERED);
}

// Called with s_lock held.
static int prv_save(void) {
  const int ret = hr_strap_store_save(s_remembered.devices, s_remembered.count);

  if (ret != 0) {
    PBL_LOG_ERR("could not save the straps (%d)", ret);
  }
  return ret;
}

static const HrStrapDevice *prv_find_remembered(const HrStrapAddr *addr) {
  for (size_t i = 0; i < s_remembered.count; i++) {
    if (prv_addr_eq(&s_remembered.devices[i].addr, addr)) {
      return &s_remembered.devices[i];
    }
  }
  return NULL;
}

// --- The link, on the host thread --------------------------------------------------------------

static void prv_clear_reading(void) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (!s_injected) {
    s_bpm = 0;
    s_reading_ms = 0;
  }
  pbl_mutex_unlock(&s_lock);
}

static void prv_set_link(Link link) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_link = link;
  pbl_mutex_unlock(&s_lock);
}

static void prv_give_up(uint16_t conn, const char *what, int rc) {
  PBL_LOG_WRN("strap: %s failed (%d)", what, rc);
  (void)ble_gap_terminate(conn, BLE_ERR_REM_USER_CONN_TERM);
}

static int prv_on_subscribed(uint16_t conn, const struct ble_gatt_error *error,
                             struct ble_gatt_attr *attr, void *arg) {
  if (error->status != 0) {
    prv_give_up(conn, "subscribing", error->status);
    return 0;
  }

  PBL_LOG_INFO("strap %s connected", s_peer.name);
  prv_set_link(Link_Subscribed);

  return 0;
}

static int prv_on_dsc(uint16_t conn, const struct ble_gatt_error *error, uint16_t chr_val_handle,
                      const struct ble_gatt_dsc *dsc, void *arg) {
  static const uint8_t notify[] = {0x01, 0x00};
  int rc;

  if (error->status == 0) {
    if (ble_uuid_u16(&dsc->uuid.u) == CCCD_UUID && s_cccd_handle == 0) {
      s_cccd_handle = dsc->handle;
    }
    return 0;
  }
  if (error->status != BLE_HS_EDONE || s_cccd_handle == 0) {
    prv_give_up(conn, "finding the CCCD", error->status);
    return 0;
  }

  rc = ble_gattc_write_flat(conn, s_cccd_handle, notify, sizeof(notify), prv_on_subscribed, NULL);
  if (rc != 0) {
    prv_give_up(conn, "subscribing", rc);
  }

  return 0;
}

static int prv_on_chr(uint16_t conn, const struct ble_gatt_error *error,
                      const struct ble_gatt_chr *chr, void *arg) {
  int rc;

  if (error->status == 0) {
    if (s_hrm_handle == 0) {
      s_hrm_handle = chr->val_handle;
    }
    return 0;
  }
  if (error->status != BLE_HS_EDONE || s_hrm_handle == 0) {
    prv_give_up(conn, "finding the measurement", error->status);
    return 0;
  }

  rc = ble_gattc_disc_all_dscs(conn, s_hrm_handle, s_svc_end, prv_on_dsc, NULL);
  if (rc != 0) {
    prv_give_up(conn, "finding the CCCD", rc);
  }

  return 0;
}

static int prv_on_svc(uint16_t conn, const struct ble_gatt_error *error,
                      const struct ble_gatt_svc *svc, void *arg) {
  int rc;

  if (error->status == 0) {
    if (s_svc_end == 0) {
      s_svc_end = svc->end_handle;
      rc = ble_gattc_disc_chrs_by_uuid(conn, svc->start_handle, svc->end_handle,
                                       BLE_UUID16_DECLARE(HRM_UUID), prv_on_chr, NULL);
      if (rc != 0) {
        prv_give_up(conn, "finding the measurement", rc);
      }
    }
    return 0;
  }
  if (error->status != BLE_HS_EDONE || s_svc_end == 0) {
    prv_give_up(conn, "finding the Heart Rate Service", error->status);
  }

  return 0;
}

static void prv_on_measurement(struct os_mbuf *om) {
  uint8_t value[24];
  uint16_t len = 0;
  HrStrapMeasurement m;

  (void)ble_hs_mbuf_to_flat(om, value, sizeof(value), &len);
  if (!hr_strap_parse_measurement(value, len, &m)) {
    return;
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_injected = false;
  s_bpm = m.bpm;
  s_contact = m.contact;
  s_reading_ms = pbl_uptime_ms();
  for (size_t i = 0; i < m.num_rr; i++) {
    s_rr[s_rr_count % HR_STRAP_RR_HISTORY] = m.rr[i];
    s_rr_count++;
  }
  pbl_mutex_unlock(&s_lock);
}

static void prv_found(const struct ble_gap_disc_desc *disc) {
  const HrStrapAddr addr = prv_addr(&disc->addr);
  char name[HR_STRAP_NAME_LEN] = "";
  const bool hrs = hr_strap_parse_adv(disc->data, disc->length_data, name);
  HrStrapDevice *d = NULL;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (size_t i = 0; i < s_num_found; i++) {
    if (prv_addr_eq(&s_found[i].addr, &addr)) {
      d = &s_found[i];
      break;
    }
  }
  if (d == NULL) {
    // A full list keeps the straps: one that is not replaces the weakest that is not either
    size_t slot = s_num_found;
    if (slot == HR_STRAP_MAX_FOUND) {
      slot = SIZE_MAX;
      for (size_t i = 0; i < s_num_found; i++) {
        if (!s_found[i].hrs && (slot == SIZE_MAX || s_found[i].rssi < s_found[slot].rssi)) {
          slot = i;
        }
      }
    } else {
      s_num_found++;
    }
    if (slot != SIZE_MAX) {
      d = &s_found[slot];
      *d = (HrStrapDevice){.addr = addr};
    }
  }
  if (d != NULL) {
    d->rssi = disc->rssi;
    d->hrs = d->hrs || hrs;
    if (name[0] != '\0') {
      strncpy(d->name, name, sizeof(d->name) - 1);
    }
    d->remembered = prv_find_remembered(&addr) != NULL;
  }
  pbl_mutex_unlock(&s_lock);
}

// Searching: a remembered strap heard is connected to.
static void prv_heard(const struct ble_gap_disc_desc *disc) {
  const HrStrapAddr addr = prv_addr(&disc->addr);
  const struct ble_gap_conn_params params = {
    .scan_itvl = CONN_SCAN_ITVL,
    .scan_window = CONN_SCAN_WIN,
    .itvl_min = CONN_ITVL_MIN,
    .itvl_max = CONN_ITVL_MAX,
    .latency = 0,
    .supervision_timeout = CONN_TIMEOUT,
    .min_ce_len = CONN_CE_MIN,
    .max_ce_len = CONN_CE_MAX,
  };
  const HrStrapDevice *r;
  uint8_t own;
  int rc;

  if (disc->event_type != BLE_HCI_ADV_RPT_EVTYPE_ADV_IND &&
      disc->event_type != BLE_HCI_ADV_RPT_EVTYPE_DIR_IND) {
    return;
  }
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  r = prv_find_remembered(&addr);
  if (r != NULL) {
    s_peer = *r;
  }
  pbl_mutex_unlock(&s_lock);
  if (r == NULL) {
    return;
  }

  (void)ble_gap_disc_cancel();
  rc = ble_hs_id_infer_auto(0, &own);
  if (rc == 0) {
    rc = ble_gap_connect(own, &disc->addr, CONNECT_MS, &params, prv_gap_event, NULL);
  }
  if (rc != 0) {
    PBL_LOG_WRN("strap %s: connecting failed (%d)", s_peer.name, rc);
    prv_kick(RETRY_MS);
    return;
  }
  PBL_LOG_DBG("strap %s heard (%d dBm): connecting", s_peer.name, disc->rssi);
  prv_set_link(Link_Connecting);
}

static int prv_gap_event(struct ble_gap_event *event, void *arg) {
  int rc;

  switch (event->type) {
    case BLE_GAP_EVENT_DISC:
      if (s_pairing) {
        prv_found(&event->disc);
      } else if (s_link == Link_Search) {
        prv_heard(&event->disc);
      }
      break;
    case BLE_GAP_EVENT_DISC_COMPLETE:
      prv_kick(event->disc_complete.reason == 0 ? 0 : RETRY_MS);
      break;
    case BLE_GAP_EVENT_CONNECT:
      if (event->connect.status != 0) {
        PBL_LOG_DBG("strap: not connected (%d)", event->connect.status);
        prv_set_link(Link_Search);
        prv_kick(0);
        break;
      }
      s_conn = event->connect.conn_handle;
      s_svc_end = 0;
      s_hrm_handle = 0;
      s_cccd_handle = 0;
      prv_set_link(Link_Discovering);
      rc = ble_gattc_disc_svc_by_uuid(s_conn, BLE_UUID16_DECLARE(HRS_UUID), prv_on_svc, NULL);
      if (rc != 0) {
        prv_give_up(s_conn, "finding the Heart Rate Service", rc);
      }
      break;
    case BLE_GAP_EVENT_DISCONNECT:
      if (event->disconnect.conn.conn_handle != s_conn) {
        break;
      }
      PBL_LOG_INFO("strap %s disconnected (0x%x)", s_peer.name, event->disconnect.reason);
      s_conn = BLE_HS_CONN_HANDLE_NONE;
      prv_clear_reading();
      prv_set_link(Link_Idle);
      prv_kick(0);
      break;
    case BLE_GAP_EVENT_NOTIFY_RX:
      if (event->notify_rx.conn_handle == s_conn && event->notify_rx.attr_handle == s_hrm_handle) {
        prv_on_measurement(event->notify_rx.om);
      }
      break;
    case BLE_GAP_EVENT_L2CAP_UPDATE_REQ:
      // The strap's own wishes, which it knows best
      return 0;
    default:
      break;
  }

  return 0;
}

// Pairing scans actively, for names, and keeps every report, for the signal; searching only needs
// a strap's first.
static int prv_scan(uint16_t itvl, uint16_t window, bool active) {
  const struct ble_gap_disc_params params = {
    .itvl = itvl,
    .window = window,
    .passive = active ? 0 : 1,
    .filter_duplicates = s_pairing ? 0 : 1,
  };
  uint8_t own;
  int rc;

  rc = ble_hs_id_infer_auto(0, &own);
  if (rc == 0) {
    rc = ble_gap_disc(own, BLE_HS_FOREVER, &params, prv_gap_event, NULL);
  }

  return rc;
}

// Brings the link to what is wanted. On the host thread.
static void prv_kick_fn(struct ble_npl_event *ev) {
  bool pair;
  bool link;
  const uint64_t now = pbl_uptime_ms();
  int rc;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  pair = s_pair_wanted;
  link = (s_users != 0 || s_held) && s_remembered.count > 0 && !pair;
  const bool active = s_pair_active;
  pbl_mutex_unlock(&s_lock);

  if (pair && s_pairing && now - s_pair_since_ms >= PAIR_MAX_MS) {
    PBL_LOG_INFO("strap scan: %u s, stopped", PAIR_MAX_MS / 1000U);
    pair = false;
    pbl_mutex_lock(&s_lock, PBL_FOREVER);
    s_pair_wanted = false;
    pbl_mutex_unlock(&s_lock);
  }

  // Pairing: nothing else
  if (pair != s_pairing) {
    (void)ble_gap_disc_cancel();
    s_pairing = pair;
    s_pair_since_ms = now;
  }
  if (pair) {
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
      (void)ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    (void)ble_gap_conn_cancel();
    prv_set_link(Link_Idle);
    if (!ble_gap_disc_active()) {
      rc = prv_scan(PAIR_ITVL, PAIR_WINDOW, active);
      if (rc != 0) {
        PBL_LOG_WRN("strap scan failed (%d)", rc);
        prv_kick(RETRY_MS);
        return;
      }
    }
    prv_kick(PAIR_MAX_MS);
    return;
  }

  if (!link) {
    (void)ble_gap_disc_cancel();
    (void)ble_gap_conn_cancel();
    if (s_conn != BLE_HS_CONN_HANDLE_NONE) {
      (void)ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    }
    prv_set_link(Link_Idle);
    return;
  }

  // A strap connected and forgotten is let go
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  const bool forgotten = prv_find_remembered(&s_peer.addr) == NULL;
  pbl_mutex_unlock(&s_lock);
  if (forgotten && s_conn != BLE_HS_CONN_HANDLE_NONE) {
    (void)ble_gap_terminate(s_conn, BLE_ERR_REM_USER_CONN_TERM);
    return;
  }

  switch (s_link) {
    case Link_Idle:
      s_search_fast = true;
      s_search_since_ms = now;
      prv_set_link(Link_Search);
      // fallthrough
    case Link_Search: {
      const bool fast = now - s_search_since_ms < SEARCH_FAST_MS;
      if (ble_gap_disc_active() && fast == s_search_fast) {
        break;
      }
      (void)ble_gap_disc_cancel();
      s_search_fast = fast;
      rc = fast ? prv_scan(SEARCH_FAST_ITVL, SEARCH_FAST_WINDOW, false)
                : prv_scan(SEARCH_SLOW_ITVL, SEARCH_SLOW_WINDOW, false);
      if (rc != 0) {
        PBL_LOG_DBG("strap search failed (%d)", rc);
        prv_kick(RETRY_MS);
        return;
      }
      if (fast) {
        prv_kick(SEARCH_FAST_MS - (uint32_t)(now - s_search_since_ms));
      }
      break;
    }
    default:
      break;
  }
}

// --- The tasks' side ---------------------------------------------------------------------------

// The straps are read, and the callout set, at the first use, once the filesystem and NimBLE's
// queue are up.
static void prv_init_once(void) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (!s_kick_ready) {
    prv_load();
    ble_npl_callout_init(&s_kick, nimble_port_get_dflt_eventq(), prv_kick_fn, NULL);
    s_kick_ready = true;
    PBL_LOG_DBG("%u straps remembered", s_remembered.count);
  }
  pbl_mutex_unlock(&s_lock);
}

int hr_strap_start(void) {
  int ret;

  prv_init_once();

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_users |= 1u << pebble_task_get_current();
  ret = s_remembered.count > 0 ? 0 : -ENOENT;
  pbl_mutex_unlock(&s_lock);
  prv_kick(0);

  return ret;
}

static void prv_stop_task(PebbleTask task) {
  bool kick;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  kick = (s_users & (1u << task)) != 0;
  s_users &= ~(1u << task);
  if (s_users == 0 && !s_held) {
    s_injected = false;
    s_bpm = 0;
    s_reading_ms = 0;
  }
  pbl_mutex_unlock(&s_lock);
  if (kick) {
    prv_kick(0);
  }
}

void hr_strap_hold(bool on) {
  prv_init_once();
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_held = on;
  pbl_mutex_unlock(&s_lock);
  prv_kick(0);
}

void hr_strap_stop(void) {
  prv_stop_task(pebble_task_get_current());
}

void hr_strap_process_cleanup(PebbleTask task) {
  prv_stop_task(task);
}

bool hr_strap_get_reading(HrStrapReading *out) {
  const uint64_t now = pbl_uptime_ms();
  bool ok;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (s_injected && s_reading_ms != 0 && now < s_injected_until_ms) {
    s_reading_ms = now;
  }
  const bool fresh = s_reading_ms != 0 && now - s_reading_ms <= HR_STRAP_MAX_AGE_MS;
  *out = (HrStrapReading){
    .bpm = s_bpm,
    .contact = s_contact,
    .age_ms = s_reading_ms != 0 ? (uint32_t)PBL_MIN(now - s_reading_ms, UINT32_MAX) : UINT32_MAX,
  };
  if (s_link == Link_Subscribed || (s_injected && fresh)) {
    out->state = HrStrapState_Connected;
    strncpy(out->name, s_injected ? "Test strap" : s_peer.name, sizeof(out->name) - 1);
  } else if (s_link != Link_Idle) {
    out->state = HrStrapState_Searching;
  } else {
    out->state = HrStrapState_Off;
  }
  ok = out->state == HrStrapState_Connected && s_reading_ms != 0 && s_bpm > 0;
  pbl_mutex_unlock(&s_lock);

  return ok;
}

uint32_t hr_strap_get_rr_cursor(void) {
  uint32_t c;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  c = s_rr_count;
  pbl_mutex_unlock(&s_lock);

  return c;
}

size_t hr_strap_read_rr(uint32_t *cursor, uint16_t *rr, size_t max) {
  size_t n = 0;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (s_rr_count - *cursor > HR_STRAP_RR_HISTORY) {
    *cursor = s_rr_count - HR_STRAP_RR_HISTORY;
  }
  while (*cursor != s_rr_count && n < max) {
    rr[n++] = s_rr[*cursor % HR_STRAP_RR_HISTORY];
    (*cursor)++;
  }
  pbl_mutex_unlock(&s_lock);

  return n;
}

int hr_strap_scan_start(bool active) {
  prv_init_once();
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_pair_wanted = true;
  s_pair_active = active;
  s_num_found = 0;
  pbl_mutex_unlock(&s_lock);
  prv_kick(0);

  return 0;
}

void hr_strap_scan_stop(void) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_pair_wanted = false;
  pbl_mutex_unlock(&s_lock);
  prv_kick(0);
}

static bool prv_ranks_before(const HrStrapDevice *a, const HrStrapDevice *b) {
  if (a->hrs != b->hrs) {
    return a->hrs;
  }
  return a->rssi > b->rssi;
}

size_t hr_strap_scan_results(HrStrapDevice *out, size_t max) {
  size_t n;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  n = s_num_found;
  for (size_t i = 0; i < n && i < max; i++) {
    out[i] = s_found[i];
  }
  pbl_mutex_unlock(&s_lock);

  // Insertion sort: a dozen at most
  for (size_t i = 1; i < PBL_MIN(n, max); i++) {
    const HrStrapDevice d = out[i];
    size_t j = i;
    while (j > 0 && prv_ranks_before(&d, &out[j - 1])) {
      out[j] = out[j - 1];
      j--;
    }
    out[j] = d;
  }

  return n;
}

int hr_strap_remember(const HrStrapDevice *device) {
  int ret = 0;

  prv_init_once();

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (prv_find_remembered(&device->addr) == NULL) {
    if (s_remembered.count == HR_STRAP_MAX_REMEMBERED) {
      ret = -ENOSPC;
    } else {
      HrStrapDevice *d = &s_remembered.devices[s_remembered.count++];
      *d = (HrStrapDevice){.addr = device->addr};
      strncpy(d->name, device->name[0] != '\0' ? device->name : "Heart rate strap",
              sizeof(d->name) - 1);
      ret = prv_save();
      for (size_t i = 0; i < s_num_found; i++) {
        if (prv_addr_eq(&s_found[i].addr, &device->addr)) {
          s_found[i].remembered = true;
        }
      }
    }
  }
  pbl_mutex_unlock(&s_lock);
  PBL_LOG_INFO("strap %s remembered: %d", device->name, ret);

  return ret;
}

int hr_strap_forget(const HrStrapAddr *addr) {
  int ret = -ENOENT;

  prv_init_once();

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (size_t i = 0; i < s_remembered.count; i++) {
    if (prv_addr_eq(&s_remembered.devices[i].addr, addr)) {
      memmove(&s_remembered.devices[i], &s_remembered.devices[i + 1],
              (s_remembered.count - i - 1) * sizeof(s_remembered.devices[0]));
      s_remembered.count--;
      ret = prv_save();
      break;
    }
  }
  for (size_t i = 0; i < s_num_found; i++) {
    if (prv_addr_eq(&s_found[i].addr, addr)) {
      s_found[i].remembered = false;
    }
  }
  pbl_mutex_unlock(&s_lock);
  prv_kick(0);

  return ret;
}

size_t hr_strap_get_remembered(HrStrapDevice *out, size_t max) {
  size_t n;

  prv_init_once();

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  n = s_remembered.count;
  for (size_t i = 0; i < n && i < max; i++) {
    out[i] = s_remembered.devices[i];
    out[i].remembered = true;
  }
  pbl_mutex_unlock(&s_lock);

  return n;
}

void hr_strap_inject(uint16_t bpm, HrStrapContact contact, const uint16_t *rr, size_t num_rr,
                     uint32_t hold_ms) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_injected = true;
  s_injected_until_ms = pbl_uptime_ms() + hold_ms;
  s_bpm = bpm;
  s_contact = contact;
  s_reading_ms = pbl_uptime_ms();
  for (size_t i = 0; i < num_rr; i++) {
    s_rr[s_rr_count % HR_STRAP_RR_HISTORY] = rr[i];
    s_rr_count++;
  }
  pbl_mutex_unlock(&s_lock);
}
