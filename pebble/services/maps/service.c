/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The maps service: one worker thread runs the protocol and writes the store, fed by the links.
// Bluetooth's writes come on NimBLE's host thread, which cannot wait for the eMMC: they are copied
// to a queue the size of its window. USB's come from the controller's interrupt into a buffer the
// worker drains before taking more (the host waits meanwhile). The console's come from the shell,
// which waits for the worker. Frames to the hosts go out from the worker, which may wait for the
// Bluetooth chip's transmit pool.

#include "maps_priv.h"

#include <errno.h>
#include <stdatomic.h>
#include <string.h>

#include <pbl/kernel/mutex.h>
#include <pbl/kernel/sem.h>
#include <pbl/kernel/thread.h>
#include <pbl/kernel/time.h>
#include <pbl/logging/logging.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>

#ifdef CONFIG_BT_SERVICE_MAPS
#include <pbl/bluetooth/responsiveness.h>
#include <pbl/services/bluetooth/advertising.h>
#include <pbl/services/bluetooth/link.h>
#include <pbl/services/bluetooth/pairability.h>

#include <host/ble_gap.h>
#include <host/ble_hs.h>
#endif

PBL_LOG_MODULE_DEFINE(service_maps, CONFIG_SERVICE_MAPS_LOG_LEVEL);

#define STACK_SIZE 3072U
// Data that came short of half a window is stored and acknowledged this long after the last
#define FLUSH_MS 200U
// The console waits this long for its frames to be handled: a map's read back included
#define CONSOLE_WAIT_MS 60000U

static struct maps_proto s_proto;
static struct pbl_thread s_thread;
PBL_THREAD_STACK_DEFINE(s_stack, STACK_SIZE);
static PBL_SEM_DEFINE(s_wake, 0, 1);
static atomic_bool s_allowed;
static atomic_bool s_allowed_dirty;
static atomic_bool s_started;

static PBL_MUTEX_DEFINE(s_status_lock);
static struct maps_status s_status;

void maps_service_wake(void) {
  pbl_sem_give(&s_wake);
}

static uint64_t prv_now_ms(void) {
  return pbl_uptime_ms();
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Bluetooth

#ifdef CONFIG_BT_SERVICE_MAPS
#define RING_LEN  CONFIG_SERVICE_MAPS_BLE_QUEUE
#define ENTRY_HDR 5U
#define F_TRUSTED 0x01U
#define F_CLOSED  0x02U
#define MAX_WRITE 256U
// Kept free of writes, for the connections' ends
#define RING_SPARE (4U * ENTRY_HDR)

static PBL_MUTEX_DEFINE(s_ring_lock);
static uint8_t s_ring[RING_LEN];
static size_t s_ring_head;
static size_t s_ring_used;
static uint32_t s_ring_dropped;
static uint16_t s_ble_peer = BLE_HS_CONN_HANDLE_NONE;
static struct pbl_bt_responsiveness_req s_resp;

// s_ring_lock held
static void prv_ring_put(const uint8_t *src, size_t n) {
  for (size_t i = 0; i < n; i++) {
    s_ring[(s_ring_head + s_ring_used + i) % RING_LEN] = src[i];
  }
  s_ring_used += n;
}

static void prv_ring_get(uint8_t *dst, size_t n) {
  for (size_t i = 0; i < n; i++) {
    dst[i] = s_ring[(s_ring_head + i) % RING_LEN];
  }
  s_ring_head = (s_ring_head + n) % RING_LEN;
  s_ring_used -= n;
}

static void prv_ring_entry(uint16_t conn, uint8_t flags, const uint8_t *data, size_t len) {
  uint8_t hdr[ENTRY_HDR];

  pbl_put_le16(conn, hdr);
  hdr[2] = flags;
  pbl_put_le16((uint16_t)len, &hdr[3]);
  prv_ring_put(hdr, sizeof(hdr));
  prv_ring_put(data, len);
}

void maps_ble_rx(uint16_t conn, bool trusted, const uint8_t *data, size_t len) {
  bool queued = false;

  if (len == 0U || len > MAX_WRITE || !atomic_load(&s_started)) {
    return;
  }

  pbl_mutex_lock(&s_ring_lock, PBL_FOREVER);
  if (s_ring_used + ENTRY_HDR + len + RING_SPARE <= RING_LEN) {
    prv_ring_entry(conn, trusted ? F_TRUSTED : 0U, data, len);
    queued = true;
  } else {
    // Past the window: the gap draws an ERROR, from which the host sends again
    s_ring_dropped++;
  }
  pbl_mutex_unlock(&s_ring_lock);

  if (!queued) {
    PBL_LOG_DBG("Write from %u dropped: queue full", conn);
  }
  maps_service_wake();
}

void maps_ble_closed(uint16_t conn) {
  pbl_mutex_lock(&s_ring_lock, PBL_FOREVER);
  if (s_ring_used + ENTRY_HDR <= RING_LEN) {
    prv_ring_entry(conn, F_CLOSED, nullptr, 0U);
  }
  pbl_mutex_unlock(&s_ring_lock);
  maps_service_wake();
}

static void prv_ble_send(struct maps_link *link, uint16_t tag, const uint8_t *frame, size_t len) {
  int ret = pbl_bt_maps_send(tag, frame, len);

  if (ret != 0) {
    PBL_LOG_WRN("Frame %02x to %u not sent (%d)", frame[2], tag, ret);
  }
}

static uint16_t prv_ble_max_data(struct maps_link *link, uint16_t tag) {
  return pbl_bt_maps_max_data(tag);
}

static void prv_ble_event(struct maps_link *link, uint16_t tag, enum maps_link_event event) {
  switch (event) {
    case MAPS_LINK_HELLO:
      if (s_ble_peer != tag) {
        s_ble_peer = tag;
        // Not the phone's link: the phone keeps its own
        bt_link_handle_other_use(tag);
      }
      break;
    case MAPS_LINK_OWNER:
      pbl_bt_responsiveness_request(tag, &s_resp, PBL_BT_RESPONSE_TIME_MIN,
                                    PBL_BT_RESPONSE_TIME_FOREVER);
      break;
    case MAPS_LINK_RELEASED:
      pbl_bt_responsiveness_request(tag, &s_resp, PBL_BT_RESPONSE_TIME_MAX, 0);
      break;
  }
}

static const struct maps_link_ops s_ble_ops = {
  .send = prv_ble_send,
  .max_data = prv_ble_max_data,
  .event = prv_ble_event,
};

static struct maps_link s_ble_link = {
  .ops = &s_ble_ops,
  .transport = MAPS_TRANSPORT_BLE,
  .window = MAPS_WINDOW_BLE,
};

static void prv_ble_poll(void) {
  static uint8_t s_write[MAX_WRITE];

  for (;;) {
    uint8_t hdr[ENTRY_HDR];
    uint16_t conn;
    uint16_t len;

    pbl_mutex_lock(&s_ring_lock, PBL_FOREVER);
    if (s_ring_used < ENTRY_HDR) {
      pbl_mutex_unlock(&s_ring_lock);
      return;
    }
    prv_ring_get(hdr, sizeof(hdr));
    len = pbl_get_le16(&hdr[3]);
    prv_ring_get(s_write, len);
    pbl_mutex_unlock(&s_ring_lock);

    conn = pbl_get_le16(hdr);
    if ((hdr[2] & F_CLOSED) != 0U) {
      maps_proto_link_closed(&s_proto, &s_ble_link, conn);
      if (conn == s_ble_peer) {
        s_ble_peer = BLE_HS_CONN_HANDLE_NONE;
      }
    } else {
      maps_proto_feed(&s_proto, &s_ble_link, conn, (hdr[2] & F_TRUSTED) != 0U, true, s_write, len);
    }
  }
}

// The Load maps screen closed: the browser's connection goes, so that the phone has the room
static void prv_ble_disallowed(void) {
  const uint16_t peer = s_ble_peer;

  s_ble_peer = BLE_HS_CONN_HANDLE_NONE;
  if (peer != BLE_HS_CONN_HANDLE_NONE && peer != bt_link_get_conn_handle()) {
    (void)ble_gap_terminate(peer, BLE_ERR_REM_USER_CONN_TERM);
  }
}
#endif // CONFIG_BT_SERVICE_MAPS

////////////////////////////////////////////////////////////////////////////////////////////////////
// The console

#ifdef CONFIG_SERVICE_MAPS_SHELL
#define CON_IN_LEN  1024U
#define CON_OUT_LEN 1024U

static uint8_t s_con_in[CON_IN_LEN];
static size_t s_con_in_len;
static atomic_bool s_con_pending;
static PBL_SEM_DEFINE(s_con_done, 0, 1);
static PBL_MUTEX_DEFINE(s_con_lock);
static uint8_t s_con_out[CON_OUT_LEN];
static size_t s_con_out_len;

static void prv_con_send(struct maps_link *link, uint16_t tag, const uint8_t *frame, size_t len) {
  pbl_mutex_lock(&s_con_lock, PBL_FOREVER);
  if (s_con_out_len + len <= sizeof(s_con_out)) {
    memcpy(&s_con_out[s_con_out_len], frame, len);
    s_con_out_len += len;
  }
  pbl_mutex_unlock(&s_con_lock);
}

static uint16_t prv_con_max_data(struct maps_link *link, uint16_t tag) {
  return MAPS_STREAM_DATA;
}

static const struct maps_link_ops s_con_ops = {
  .send = prv_con_send,
  .max_data = prv_con_max_data,
};

static struct maps_link s_con_link = {
  .ops = &s_con_ops,
  .transport = MAPS_TRANSPORT_CONSOLE,
  .window = MAPS_WINDOW_STREAM,
};

int maps_console_rx(const uint8_t *data, size_t len,
                    void (*out)(const uint8_t *frame, size_t len, void *ctx), void *ctx) {
  size_t off = 0U;

  if (len > sizeof(s_con_in)) {
    return -E2BIG;
  }
  if (!atomic_load(&s_started)) {
    return -EAGAIN;
  }
  if (len > 0U) {
    memcpy(s_con_in, data, len);
    s_con_in_len = len;
    pbl_sem_reset(&s_con_done);
    atomic_store(&s_con_pending, true);
    maps_service_wake();
    if (pbl_sem_take(&s_con_done, PBL_MSEC(CONSOLE_WAIT_MS)) != 0) {
      return -ETIMEDOUT;
    }
  }

  pbl_mutex_lock(&s_con_lock, PBL_FOREVER);
  while (off + 3U <= s_con_out_len) {
    const size_t n = 2U + pbl_get_le16(&s_con_out[off]);

    if (off + n > s_con_out_len) {
      break;
    }
    out(&s_con_out[off], n, ctx);
    off += n;
  }
  s_con_out_len = 0U;
  pbl_mutex_unlock(&s_con_lock);

  return 0;
}

static bool prv_con_poll(void) {
  if (!atomic_load(&s_con_pending)) {
    return false;
  }
  maps_proto_feed(&s_proto, &s_con_link, 0U, true, false, s_con_in, s_con_in_len);
  atomic_store(&s_con_pending, false);

  return true;
}
#endif // CONFIG_SERVICE_MAPS_SHELL

////////////////////////////////////////////////////////////////////////////////////////////////////
// The worker

static void prv_publish(void) {
  struct maps_status st;

  maps_proto_get_status(&s_proto, &st);
  pbl_mutex_lock(&s_status_lock, PBL_FOREVER);
  st.allowed = atomic_load(&s_allowed);
  s_status = st;
  pbl_mutex_unlock(&s_status_lock);
}

static void prv_apply_allowed(void) {
  bool allowed;

  if (!atomic_exchange(&s_allowed_dirty, false)) {
    return;
  }
  allowed = atomic_load(&s_allowed);
  maps_proto_set_allowed(&s_proto, allowed);
#ifdef CONFIG_BT_SERVICE_MAPS
  if (!allowed) {
    prv_ble_disallowed();
  }
#endif
}

static void prv_main(void *arg) {
  bool flush_wanted = false;

  maps_store_init();
  atomic_store(&s_started, true);
  prv_publish();

  for (;;) {
    [[maybe_unused]] bool console = false;

    if (pbl_sem_take(&s_wake, flush_wanted ? PBL_MSEC(FLUSH_MS) : PBL_FOREVER) != 0) {
      maps_proto_flush(&s_proto);
      flush_wanted = false;
      prv_publish();
      continue;
    }

    prv_apply_allowed();
#ifdef CONFIG_BT_SERVICE_MAPS
    prv_ble_poll();
#endif
#ifdef CONFIG_SERVICE_MAPS_USB
    maps_usb_poll(&s_proto);
#endif
#ifdef CONFIG_SERVICE_MAPS_SHELL
    console = prv_con_poll();
#endif
    flush_wanted = maps_proto_idle(&s_proto);
#ifdef CONFIG_SERVICE_MAPS_USB
    // ACKs of the flush
    maps_usb_poll(&s_proto);
#endif
    prv_publish();
#ifdef CONFIG_SERVICE_MAPS_SHELL
    if (console) {
      pbl_sem_give(&s_con_done);
    }
#endif
  }
}

void maps_service_init(void) {
  const struct pbl_thread_attr attr = {
    .name = "Maps",
    .entry = prv_main,
    .prio = CONFIG_SERVICE_MAPS_THREAD_PRIO,
    .privileged = true,
    .stack = s_stack,
    .stack_size = sizeof(s_stack),
  };

  maps_proto_init(&s_proto, &maps_store_fs_ops, prv_now_ms);
#ifdef CONFIG_SERVICE_MAPS_USB
  maps_usb_init();
#endif
  if (pbl_thread_create(&s_thread, &attr) != 0) {
    PBL_LOG_ERR("No maps thread");
  }
}

void maps_service_set_allowed(bool allowed) {
  if (atomic_exchange(&s_allowed, allowed) == allowed) {
    return;
  }
  PBL_LOG_DBG("Map transfers %s", allowed ? "allowed" : "off");

  pbl_mutex_lock(&s_status_lock, PBL_FOREVER);
  s_status.allowed = allowed;
  if (allowed) {
    s_status.state = MAPS_XFER_IDLE;
    s_status.last_activity_ms = pbl_uptime_ms();
  }
  pbl_mutex_unlock(&s_status_lock);

#ifdef CONFIG_BT_SERVICE_MAPS
  bt_advertising_set_maps(allowed);
  // A computer pairs while the screen is open
  if (allowed) {
    bt_pairability_use();
  } else {
    bt_pairability_release();
  }
#endif
#ifdef CONFIG_SERVICE_MAPS_USB
  maps_usb_set_allowed(allowed);
#endif

  atomic_store(&s_allowed_dirty, true);
  maps_service_wake();
}

void maps_service_get_status(struct maps_status *status) {
  pbl_mutex_lock(&s_status_lock, PBL_FOREVER);
  *status = s_status;
  pbl_mutex_unlock(&s_status_lock);
}

void maps_service_get_summary(struct maps_store_summary *summary) {
  maps_store_get_summary(summary);
}

MapsStatus maps_service_delete(MapsKind kind) {
  return maps_store_remove(kind);
}
