/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <string.h>

#include <aci_priv.h>
#include <clar.h>
#include <host/ble_gap.h>
#include <host/ble_hs.h>
#include <nimble/nimble_port.h>

// Fakes of the chip, the host and the porting layer
///////////////////////////////////////////////////////////

#define MAX_CMDS 8

static struct {
  uint16_t op;
  uint8_t par[32];
  uint8_t len;
} s_cmds[MAX_CMDS];
static int s_num_cmds;
static int s_cmd_status;

int aci_cmd(uint16_t op, const void *par, uint8_t par_len, void *rsp, size_t *rsp_len) {
  if (s_num_cmds < MAX_CMDS) {
    s_cmds[s_num_cmds].op = op;
    s_cmds[s_num_cmds].len = par_len;
    memcpy(s_cmds[s_num_cmds].par, par, par_len < 32U ? par_len : 32U);
    s_num_cmds++;
  }
  if (rsp_len != NULL) {
    *rsp_len = 0;
  }
  return s_cmd_status;
}

int aci_hs_err(int status) {
  return status == 0 ? 0 : BLE_HS_HCI_ERR(status);
}

static bool s_synced;
int ble_hs_synced(void) {
  return s_synced;
}

static struct ble_npl_eventq s_evq;
struct ble_npl_eventq *nimble_port_get_dflt_eventq(void) {
  return &s_evq;
}

#define MAX_CALLOUTS 4
static struct ble_npl_callout *s_callouts[MAX_CALLOUTS];
static bool s_callout_active[MAX_CALLOUTS];
static int s_num_callouts;

static int prv_callout_index(struct ble_npl_callout *co) {
  for (int i = 0; i < s_num_callouts; i++) {
    if (s_callouts[i] == co) {
      return i;
    }
  }
  return -1;
}

void npl_pebble_callout_init(struct ble_npl_callout *co, struct ble_npl_eventq *evq,
                             ble_npl_event_fn *ev_cb, void *ev_arg) {
  co->ev.fn = ev_cb;
  co->ev.arg = ev_arg;
  if (prv_callout_index(co) < 0) {
    s_callouts[s_num_callouts++] = co;
  }
}

ble_npl_error_t npl_pebble_callout_reset(struct ble_npl_callout *co, ble_npl_time_t ticks) {
  s_callout_active[prv_callout_index(co)] = true;
  co->ticks = ticks;
  return 0;
}

void npl_pebble_callout_stop(struct ble_npl_callout *co) {
  s_callout_active[prv_callout_index(co)] = false;
}

// Fires the active timers, as their time came
static void prv_fire_timers(void) {
  for (int i = 0; i < s_num_callouts; i++) {
    if (s_callout_active[i]) {
      s_callout_active[i] = false;
      s_callouts[i]->ev.fn(&s_callouts[i]->ev);
    }
  }
}

// What the porting layer's headers refer to and the code under test does not use
bool pbl_kernel_is_started(void) {
  return true;
}
struct ble_npl_event *npl_pebble_eventq_get(struct ble_npl_eventq *evq, ble_npl_time_t tmo) {
  return NULL;
}
void npl_pebble_eventq_put(struct ble_npl_eventq *evq, struct ble_npl_event *ev) {
}
void npl_pebble_eventq_remove(struct ble_npl_eventq *evq, struct ble_npl_event *ev) {
}
ble_npl_error_t npl_pebble_mutex_init(struct ble_npl_mutex *mu) {
  return 0;
}
ble_npl_error_t npl_pebble_mutex_pend(struct ble_npl_mutex *mu, ble_npl_time_t timeout) {
  return 0;
}
ble_npl_error_t npl_pebble_mutex_release(struct ble_npl_mutex *mu) {
  return 0;
}
ble_npl_error_t npl_pebble_sem_init(struct ble_npl_sem *sem, uint16_t tokens) {
  return 0;
}
ble_npl_error_t npl_pebble_sem_pend(struct ble_npl_sem *sem, ble_npl_time_t timeout) {
  return 0;
}
ble_npl_error_t npl_pebble_sem_release(struct ble_npl_sem *sem) {
  return 0;
}
bool npl_pebble_callout_is_active(struct ble_npl_callout *co) {
  return false;
}
ble_npl_time_t npl_pebble_callout_get_ticks(struct ble_npl_callout *co) {
  return 0;
}
ble_npl_time_t npl_pebble_callout_remaining_ticks(struct ble_npl_callout *co, ble_npl_time_t now) {
  return 0;
}
ble_npl_error_t npl_pebble_time_ms_to_ticks(uint32_t ms, ble_npl_time_t *out_ticks) {
  return 0;
}
ble_npl_error_t npl_pebble_time_ticks_to_ms(ble_npl_time_t ticks, uint32_t *out_ms) {
  return 0;
}
int ble_transport_to_ll_cmd_impl(void *buf) {
  return 0;
}
int ble_transport_to_ll_acl_impl(struct os_mbuf *om) {
  return 0;
}
int ble_transport_to_ll_iso_impl(struct os_mbuf *om) {
  return 0;
}
int ble_transport_to_hs_evt_impl(void *buf) {
  return 0;
}
int ble_transport_to_hs_acl_impl(struct os_mbuf *om) {
  return 0;
}
int ble_transport_to_hs_iso_impl(struct os_mbuf *om) {
  return 0;
}

static int s_listener_calls;
int aci_gap_call(struct ble_gap_event *event, ble_gap_event_fn *cb, void *arg) {
  s_listener_calls++;
  return cb != NULL ? cb(event, arg) : 0;
}

// The application's callback
///////////////////////////////////////////////////////////

#define MAX_EVENTS 8

static struct ble_gap_event s_events[MAX_EVENTS];
static uint8_t s_event_data[MAX_EVENTS][32];
static int s_num_events;
static bool s_cancel_on_disc;

static int prv_cb(struct ble_gap_event *event, void *arg) {
  cl_assert(s_num_events < MAX_EVENTS);
  s_events[s_num_events] = *event;
  if (event->type == BLE_GAP_EVENT_DISC) {
    memcpy(s_event_data[s_num_events], event->disc.data, event->disc.length_data);
  }
  s_num_events++;
  if (s_cancel_on_disc && event->type == BLE_GAP_EVENT_DISC) {
    cl_assert_equal_i(ble_gap_disc_cancel(), 0);
  }
  return 0;
}

// Tests
///////////////////////////////////////////////////////////

void test_aci_central__initialize(void) {
  memset(s_cmds, 0, sizeof(s_cmds));
  s_num_cmds = 0;
  s_cmd_status = 0;
  s_synced = true;
  s_num_events = 0;
  s_listener_calls = 0;
  s_cancel_on_disc = false;
  memset(s_callout_active, 0, sizeof(s_callout_active));
  aci_central_init();
  aci_central_set_supported(true);
}

void test_aci_central__cleanup(void) {
  aci_central_reset();
}

void test_aci_central__refused_without_the_roles(void) {
  const struct ble_gap_disc_params params = {0};
  const ble_addr_t peer = {0};

  aci_central_set_supported(false);
  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, 1000, &params, prv_cb, NULL), BLE_HS_ENOTSUP);
  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 1000, NULL, prv_cb, NULL),
                    BLE_HS_ENOTSUP);
  s_synced = false;
  aci_central_set_supported(true);
  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, 1000, &params, prv_cb, NULL),
                    BLE_HS_ENOTSYNCED);
  cl_assert_equal_i(s_num_cmds, 0);
}

void test_aci_central__scan_command(void) {
  const struct ble_gap_disc_params params = {
    .itvl = 0x0800,
    .window = 0x0060,
    .passive = 0,
    .filter_duplicates = 1,
  };
  const uint8_t expected[] = {0x00, 0x08, 0x60, 0x00, 0x01, BLE_OWN_ADDR_RANDOM, 0x01, 0x00};

  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, BLE_HS_FOREVER, &params, prv_cb, NULL), 0);
  cl_assert(ble_gap_disc_active());
  cl_assert_equal_i(s_num_cmds, 1);
  cl_assert_equal_i(s_cmds[0].op, ACI_OP_GAP_START_OBSERVATION);
  cl_assert_equal_i(s_cmds[0].len, sizeof(expected));
  cl_assert(memcmp(s_cmds[0].par, expected, sizeof(expected)) == 0);
  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, BLE_HS_FOREVER, &params, prv_cb, NULL),
                    BLE_HS_EALREADY);

  // No timer: forever, until cancelled, which reports nothing
  cl_assert_equal_i(ble_gap_disc_cancel(), 0);
  cl_assert(!ble_gap_disc_active());
  cl_assert_equal_i(s_cmds[1].op, ACI_OP_GAP_TERMINATE_PROC);
  cl_assert_equal_i(s_cmds[1].par[0], ACI_GAP_PROC_OBSERVATION);
  cl_assert_equal_i(s_num_events, 0);
  cl_assert_equal_i(ble_gap_disc_cancel(), BLE_HS_EALREADY);
}

void test_aci_central__scan_refused_by_the_chip(void) {
  const struct ble_gap_disc_params params = {0};

  s_cmd_status = ACI_STATUS_NOT_ALLOWED;
  cl_assert(ble_gap_disc(BLE_OWN_ADDR_RANDOM, 1000, &params, prv_cb, NULL) != 0);
  cl_assert(!ble_gap_disc_active());
}

void test_aci_central__adv_reports(void) {
  const struct ble_gap_disc_params params = {.passive = 1};
  // Two reports: an ADV_IND from a random address with flags and the Heart Rate service, then
  // a scan response with a name
  const uint8_t evt[] = {
    0x02, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0xc6, 0x07, 0x02,
    0x01, 0x06, 0x03, 0x03, 0x0d, 0x18, 0xc4, 0x04, 0x00, 0x01, 0x02,
    0x03, 0x04, 0x05, 0x06, 0x05, 0x04, 0x09, 'H',  '1',  '0',  0xb0,
  };

  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, 5000, &params, prv_cb, NULL), 0);
  cl_assert_equal_i(s_cmds[0].par[4], 0x00);
  aci_central_rx_adv_report(evt, sizeof(evt));

  cl_assert_equal_i(s_num_events, 2);
  cl_assert_equal_i(s_events[0].type, BLE_GAP_EVENT_DISC);
  cl_assert_equal_i(s_events[0].disc.event_type, BLE_HCI_ADV_RPT_EVTYPE_ADV_IND);
  cl_assert_equal_i(s_events[0].disc.addr.type, BLE_ADDR_RANDOM);
  cl_assert_equal_i(s_events[0].disc.addr.val[0], 0x11);
  cl_assert_equal_i(s_events[0].disc.addr.val[5], 0xc6);
  cl_assert_equal_i(s_events[0].disc.rssi, -60);
  cl_assert_equal_i(s_events[0].disc.length_data, 7);
  cl_assert_equal_i(s_event_data[0][5], 0x0d);
  cl_assert_equal_i(s_events[1].disc.event_type, BLE_HCI_ADV_RPT_EVTYPE_SCAN_RSP);
  cl_assert_equal_i(s_events[1].disc.addr.type, BLE_ADDR_PUBLIC);
  cl_assert_equal_i(s_events[1].disc.rssi, -80);
  cl_assert(memcmp(&s_event_data[1][2], "H10", 3) == 0);

  // A report cut short is dropped
  aci_central_rx_adv_report(evt, 12);
  cl_assert_equal_i(s_num_events, 2);

  // The duration ends it, with an event
  prv_fire_timers();
  cl_assert_equal_i(s_num_events, 3);
  cl_assert_equal_i(s_events[2].type, BLE_GAP_EVENT_DISC_COMPLETE);
  cl_assert_equal_i(s_events[2].disc_complete.reason, 0);
  cl_assert(!ble_gap_disc_active());
  cl_assert_equal_i(s_cmds[s_num_cmds - 1].op, ACI_OP_GAP_TERMINATE_PROC);

  // After the scan, reports are not passed on
  aci_central_rx_adv_report(evt, sizeof(evt));
  cl_assert_equal_i(s_num_events, 3);
}

void test_aci_central__cancel_from_the_callback(void) {
  const struct ble_gap_disc_params params = {0};
  const uint8_t evt[] = {
    0x02, 0x00, 0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0xc6, 0x00, 0xc4,
    0x00, 0x01, 0x11, 0x22, 0x33, 0x44, 0x55, 0xc7, 0x00, 0xc4,
  };

  s_cancel_on_disc = true;
  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, BLE_HS_FOREVER, &params, prv_cb, NULL), 0);
  aci_central_rx_adv_report(evt, sizeof(evt));
  cl_assert_equal_i(s_num_events, 1);
}

void test_aci_central__scan_ended_by_the_chip(void) {
  const struct ble_gap_disc_params params = {0};
  const uint8_t complete[] = {ACI_GAP_PROC_OBSERVATION, 0x00, 0x00};

  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, BLE_HS_FOREVER, &params, prv_cb, NULL), 0);
  cl_assert(aci_central_rx_vs(ACI_VS_GAP_PROC_COMPLETE, complete, sizeof(complete)));
  cl_assert_equal_i(s_num_events, 1);
  cl_assert_equal_i(s_events[0].type, BLE_GAP_EVENT_DISC_COMPLETE);
  cl_assert(!ble_gap_disc_active());
}

void test_aci_central__connect(void) {
  const ble_addr_t peer = {.type = BLE_ADDR_RANDOM, .val = {1, 2, 3, 4, 5, 0xc6}};
  const struct ble_gap_conn_params params = {
    .scan_itvl = 0x0060,
    .scan_window = 0x0030,
    .itvl_min = 400,
    .itvl_max = 400,
    .latency = 0,
    .supervision_timeout = 600,
    .min_ce_len = 0,
    .max_ce_len = 8,
  };
  const uint8_t expected[] = {
    0x60,
    0x00,
    0x30,
    0x00,
    BLE_ADDR_RANDOM,
    1,
    2,
    3,
    4,
    5,
    0xc6,
    BLE_OWN_ADDR_RANDOM,
    0x90,
    0x01,
    0x90,
    0x01,
    0x00,
    0x00,
    0x58,
    0x02,
    0x00,
    0x00,
    0x08,
    0x00,
  };
  ble_gap_event_fn *cb = NULL;
  void *arg = NULL;
  int marker;

  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 10000, &params, prv_cb, &marker),
                    0);
  cl_assert(ble_gap_conn_active());
  cl_assert_equal_i(s_cmds[0].op, ACI_OP_GAP_CREATE_CONNECTION);
  cl_assert_equal_i(s_cmds[0].len, 25);
  cl_assert(memcmp(s_cmds[0].par, expected, sizeof(expected)) == 0);

  // A scan waits for the connection
  const struct ble_gap_disc_params disc = {0};
  cl_assert_equal_i(ble_gap_disc(BLE_OWN_ADDR_RANDOM, 1000, &disc, prv_cb, NULL), BLE_HS_EBUSY);

  // A peripheral's connection is not ours
  cl_assert(!aci_central_conn_complete(0x00, 0x01, &cb, &arg));
  // An advertising's timeout is not ours either
  cl_assert(!aci_central_conn_complete(BLE_ERR_DIR_ADV_TMO, 0x00, &cb, &arg));

  // Ours: gap.c takes the connection, with the callback
  cl_assert(aci_central_conn_complete(0x00, 0x00, &cb, &arg));
  cl_assert(cb == prv_cb);
  cl_assert(arg == &marker);
  cl_assert(!ble_gap_conn_active());
  prv_fire_timers();
  cl_assert_equal_i(s_num_events, 0);

  // The procedure's end follows, and is nothing more
  const uint8_t complete[] = {ACI_GAP_PROC_DIRECT_CONN, 0x00, 0x00};
  cl_assert(aci_central_rx_vs(ACI_VS_GAP_PROC_COMPLETE, complete, sizeof(complete)));
  cl_assert_equal_i(s_num_events, 0);
}

void test_aci_central__connect_timeout_and_cancel(void) {
  const ble_addr_t peer = {.type = BLE_ADDR_PUBLIC, .val = {1, 2, 3, 4, 5, 6}};
  ble_gap_event_fn *cb = NULL;
  void *arg = NULL;

  // A strap taken off stops advertising: the attempt times out
  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 5000, NULL, prv_cb, NULL), 0);
  prv_fire_timers();
  cl_assert_equal_i(s_num_events, 1);
  cl_assert_equal_i(s_events[0].type, BLE_GAP_EVENT_CONNECT);
  cl_assert_equal_i(s_events[0].connect.status, BLE_HS_ETIMEOUT);
  cl_assert_equal_i(s_events[0].connect.conn_handle, BLE_HS_CONN_HANDLE_NONE);
  cl_assert_equal_i(s_listener_calls, 1);
  cl_assert(!ble_gap_conn_active());
  cl_assert_equal_i(s_cmds[1].op, ACI_OP_GAP_TERMINATE_PROC);
  cl_assert_equal_i(s_cmds[1].par[0], ACI_GAP_PROC_DIRECT_CONN);

  // A connection that comes after is not the procedure's
  cl_assert(!aci_central_conn_complete(0x00, 0x00, &cb, &arg));

  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 5000, NULL, prv_cb, NULL), 0);
  cl_assert_equal_i(ble_gap_conn_cancel(), 0);
  cl_assert_equal_i(s_num_events, 2);
  cl_assert_equal_i(s_events[1].connect.status, BLE_HS_EAPP);
  cl_assert_equal_i(ble_gap_conn_cancel(), BLE_HS_EALREADY);

  // Failed by the chip
  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 5000, NULL, prv_cb, NULL), 0);
  cl_assert(aci_central_conn_complete(0x3e, 0x00, &cb, &arg));
  cl_assert_equal_i(s_num_events, 3);
  cl_assert_equal_i(s_events[2].connect.status, BLE_HS_HCI_ERR(0x3e));

  // Ended by the chip's procedure
  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 5000, NULL, prv_cb, NULL), 0);
  const uint8_t complete[] = {ACI_GAP_PROC_DIRECT_CONN, 0x0c, 0x00};
  cl_assert(aci_central_rx_vs(ACI_VS_GAP_PROC_COMPLETE, complete, sizeof(complete)));
  cl_assert_equal_i(s_num_events, 4);
  cl_assert_equal_i(s_events[3].connect.status, BLE_HS_HCI_ERR(0x0c));

  // The chip went down while connecting
  cl_assert_equal_i(ble_gap_connect(BLE_OWN_ADDR_RANDOM, &peer, 5000, NULL, prv_cb, NULL), 0);
  aci_central_reset();
  cl_assert_equal_i(s_num_events, 5);
  cl_assert_equal_i(s_events[4].connect.status, BLE_HS_ECONTROLLER);
}
