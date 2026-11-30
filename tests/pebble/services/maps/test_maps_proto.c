/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The transfer protocol on a store in RAM: the frame parser, the state machine, the window and
// its ACKs, errors, transports competing, resuming.

#include "maps_test_util.h"

#define CAP      (256U * 1024U)
#define BIG_FILE (40U * 1024U)

static struct maps_proto s_p;
static struct test_link s_usb;
static struct test_link s_ble;
static uint64_t s_now;

// The store
static struct {
  bool active;
  MapsKind kind;
  uint32_t size;
  uint32_t crc;
  uint32_t stored;
  uint8_t data[CAP];
  uint32_t writes;
  MapsStatus fail_write;
  MapsStatus fail_begin;
  uint32_t committed[3];
  uint32_t removed;
  uint32_t aborts;
} s_st;

static void prv_info(struct maps_store_info *info) {
  *info = (struct maps_store_info){
    .size = {s_st.committed[0], s_st.committed[1], s_st.committed[2]},
    .epo_end = s_st.committed[2] != 0U ? 1796601582 : 0,
    .free = 1000000U,
    .map_cap = CAP,
  };
}

static MapsStatus prv_st_begin(MapsKind kind, uint32_t size, uint32_t crc, uint32_t *offset) {
  *offset = 0U;
  if (s_st.fail_begin != MapsStatus_Ok) {
    return s_st.fail_begin;
  }
  if (s_st.active && s_st.kind == kind && s_st.size == size && s_st.crc == crc) {
    *offset = s_st.stored;
    return MapsStatus_Ok;
  }
  if (size > CAP) {
    return MapsStatus_TooBig;
  }
  s_st.active = true;
  s_st.kind = kind;
  s_st.size = size;
  s_st.crc = crc;
  s_st.stored = 0U;
  return MapsStatus_Ok;
}

static MapsStatus prv_st_write(uint32_t offset, const void *data, size_t len) {
  cl_assert(s_st.active);
  cl_assert(offset <= s_st.stored);
  cl_assert(offset + len <= s_st.size);
  if (s_st.fail_write != MapsStatus_Ok) {
    return s_st.fail_write;
  }
  memcpy(&s_st.data[offset], data, len);
  s_st.stored = offset + (uint32_t)len;
  s_st.writes++;
  return MapsStatus_Ok;
}

static MapsStatus prv_st_commit(void) {
  cl_assert(s_st.active);
  s_st.active = false;
  if (pbl_crc32(0, s_st.data, s_st.size) != s_st.crc) {
    return MapsStatus_Crc;
  }
  s_st.committed[s_st.kind - 1] = s_st.size;
  return MapsStatus_Ok;
}

static void prv_st_abort(void) {
  s_st.active = false;
  s_st.aborts++;
}

static MapsStatus prv_st_remove(MapsKind kind) {
  s_st.committed[kind - 1] = 0U;
  s_st.removed++;
  return MapsStatus_Ok;
}

static const struct maps_store_ops s_ops = {
  .info = prv_info,
  .begin = prv_st_begin,
  .write = prv_st_write,
  .commit = prv_st_commit,
  .abort = prv_st_abort,
  .remove = prv_st_remove,
};

static uint64_t prv_now(void) {
  return s_now;
}

static uint8_t s_file[BIG_FILE + 1024];
static uint8_t s_buf[8192];

static void prv_feed(struct test_link *t, uint16_t tag, const uint8_t *d, size_t n) {
  maps_proto_feed(&s_p, &t->link, tag, true, t == &s_ble, d, n);
}

static void prv_send_hello(struct test_link *t) {
  prv_feed(t, 0, s_buf, prv_hello(s_buf));
}

static void prv_send_begin(struct test_link *t, MapsKind kind, size_t size) {
  prv_feed(t, 0, s_buf, prv_begin(s_buf, kind, s_file, size));
}

static void prv_send_data(struct test_link *t, uint32_t off, size_t n) {
  prv_feed(t, 0, s_buf, prv_data(s_buf, off, &s_file[off], n));
}

static void prv_send_type(struct test_link *t, uint8_t type) {
  prv_feed(t, 0, s_buf, prv_frame(s_buf, type, nullptr, 0U));
}

// Send [from, to) in frames of n, the way a host fills a window and waits for ACKs
static void prv_send_range(struct test_link *t, uint32_t from, uint32_t to, size_t n) {
  for (uint32_t off = from; off < to; off += n) {
    prv_send_data(t, off, PBL_MIN(n, (size_t)(to - off)));
  }
}

void test_maps_proto__initialize(void) {
  memset(&s_st, 0, sizeof(s_st));
  s_now = 1000U;
  maps_proto_init(&s_p, &s_ops, prv_now);
  maps_proto_set_allowed(&s_p, true);
  prv_link_init(&s_usb, MAPS_WINDOW_STREAM, MAPS_STREAM_DATA);
  s_usb.link.transport = MAPS_TRANSPORT_USB;
  prv_link_init(&s_ble, MAPS_WINDOW_BLE, 210U);
  s_ble.link.transport = MAPS_TRANSPORT_BLE;
}

void test_maps_proto__hello_info(void) {
  prv_send_hello(&s_usb);

  cl_assert_equal_i(s_usb.num, 1);
  cl_assert_equal_i(s_usb.type[0], MapsFrame_Info);
  cl_assert_equal_i(s_usb.len[0], MAPS_INFO_LEN);
  cl_assert_equal_i(s_usb.pl[0][0], 1);
  cl_assert_equal_i(s_usb.pl[0][1], MAPS_INFO_F_ALLOWED);
  cl_assert_equal_i(pbl_get_le16(&s_usb.pl[0][2]), 4096);
  cl_assert_equal_i(pbl_get_le16(&s_usb.pl[0][4]), 16384);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[0][8]), CAP);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[0][12]), 1000000);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[0][32]), 0);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[0][40]), 0);
  cl_assert_equal_i(s_usb.events[MAPS_LINK_HELLO], 1);

  // Untrusted, as a Bluetooth peer without a bond: not allowed
  maps_proto_feed(&s_p, &s_ble.link, 7, false, true, s_buf, prv_hello(s_buf));
  cl_assert_equal_i(s_ble.pl[0][1], 0);
  cl_assert_equal_i(pbl_get_le16(&s_ble.pl[0][2]), 210);
  cl_assert_equal_i(s_ble.tag[0], 7);

  maps_proto_set_allowed(&s_p, false);
  prv_send_hello(&s_usb);
  cl_assert_equal_i(s_usb.pl[1][1], 0);
}

void test_maps_proto__split_and_merged_frames(void) {
  const size_t size = prv_make_route(s_file, 100, "Split");
  uint8_t stream[2048];
  size_t n = 0;

  n += prv_hello(&stream[n]);
  n += prv_begin(&stream[n], MapsKind_Route, s_file, size);
  // Merged: everything in one write; then split: one byte at a time
  prv_feed(&s_usb, 0, stream, n);
  cl_assert_equal_i(s_usb.num, 2);
  cl_assert_equal_i(s_usb.type[1], MapsFrame_Ready);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Ok);

  n = 0;
  n += prv_data(&stream[n], 0, s_file, 300);
  n += prv_data(&stream[n], 300, &s_file[300], size - 300);
  n += prv_frame(&stream[n], MapsFrame_End, nullptr, 0U);
  for (size_t i = 0; i < n; i++) {
    prv_feed(&s_usb, 0, &stream[i], 1);
  }
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Ack), size);
  cl_assert_equal_i(s_st.committed[1], size);
  cl_assert_equal_m(s_st.data, s_file, size);
}

void test_maps_proto__begin_refused(void) {
  const size_t size = prv_make_route(s_file, 10, "R");
  uint8_t pl[10] = {9};

  // A kind neither map nor route
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Begin, pl, sizeof(pl)));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Invalid);

  // What the store refuses
  s_st.fail_begin = MapsStatus_NoSpace;
  prv_send_begin(&s_usb, MapsKind_Route, size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_NoSpace);
  s_st.fail_begin = MapsStatus_Ok;
  pl[0] = MapsKind_Map;
  pbl_put_le32(CAP + 1U, &pl[2]);
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Begin, pl, sizeof(pl)));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_TooBig);

  // Not allowed
  maps_proto_set_allowed(&s_p, false);
  prv_send_begin(&s_usb, MapsKind_Route, size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_NotAllowed);
  maps_proto_set_allowed(&s_p, true);
  maps_proto_feed(&s_p, &s_ble.link, 3, false, true, s_buf,
                  prv_begin(s_buf, MapsKind_Route, s_file, size));
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Ready), MapsStatus_NotAllowed);
}

void test_maps_proto__busy_across_transports(void) {
  const size_t size = prv_make_route(s_file, 100, "Busy");

  prv_send_begin(&s_usb, MapsKind_Route, size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Ok);
  cl_assert_equal_i(s_usb.events[MAPS_LINK_OWNER], 1);

  // Bluetooth's BEGIN, DATA, END, CANCEL and DELETE meet the USB transfer
  prv_feed(&s_ble, 5, s_buf, prv_begin(s_buf, MapsKind_Route, s_file, size));
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Ready), MapsStatus_Busy);
  prv_feed(&s_ble, 5, s_buf, prv_data(s_buf, 0, s_file, 100));
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Error), MapsStatus_Busy);
  prv_send_type(&s_ble, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Done), MapsStatus_Busy);
  prv_send_type(&s_ble, MapsFrame_Cancel);
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Done), MapsStatus_Busy);
  cl_assert_equal_i(s_st.stored, 0);

  // Bluetooth's other connection is another host too
  prv_send_range(&s_usb, 0, (uint32_t)size, 4096);
  maps_proto_idle(&s_p);
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(s_usb.events[MAPS_LINK_RELEASED], 1);

  prv_send_begin(&s_ble, MapsKind_Route, size);
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Ready), MapsStatus_Ok);
}

void test_maps_proto__window_and_acks(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 1, "Window");
  uint32_t last = 0;

  cl_assert(size > BIG_FILE / 2);
  prv_send_begin(&s_ble, MapsKind_Map, size);
  cl_assert_equal_i(prv_offset(&s_ble, MapsFrame_Ready), 0);

  // A window's worth: an ACK at each half window at least, as the data is stored
  for (uint32_t off = 0; off < size; off += 210) {
    prv_send_data(&s_ble, off, PBL_MIN((size_t)210, size - off));
    if (!maps_proto_idle(&s_p)) {
      continue;
    }
  }
  cl_assert_equal_i(prv_offset(&s_ble, MapsFrame_Ack), size);
  for (int i = 0; i < s_ble.num; i++) {
    if (s_ble.type[i] == MapsFrame_Ack) {
      const uint32_t ack = pbl_get_le32(s_ble.pl[i]);

      cl_assert(ack > last);
      cl_assert(ack - last >= MAPS_WINDOW_BLE / 2U || ack == size);
      cl_assert(ack - last <= MAPS_WINDOW_BLE);
      last = ack;
    }
  }
  cl_assert_equal_i(prv_count(&s_ble, MapsFrame_Error), 0);

  prv_send_type(&s_ble, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(s_st.committed[0], size);
  cl_assert_equal_m(s_st.data, s_file, size);
}

void test_maps_proto__short_of_half_a_window_is_flushed(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 2, "Flush");

  prv_send_begin(&s_usb, MapsKind_Map, size);
  prv_send_data(&s_usb, 0, 1000);
  cl_assert(maps_proto_idle(&s_p));
  cl_assert_equal_i(prv_count(&s_usb, MapsFrame_Ack), 0);
  maps_proto_flush(&s_p);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Ack), 1000);
  cl_assert(!maps_proto_idle(&s_p));
}

void test_maps_proto__out_of_order(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 3, "Order");

  prv_send_begin(&s_usb, MapsKind_Map, size);
  prv_send_data(&s_usb, 0, 1000);
  // 1000 to 2000 lost: the frames after it draw one ERROR with the offset expected
  prv_send_data(&s_usb, 2000, 1000);
  prv_send_data(&s_usb, 3000, 1000);
  cl_assert_equal_i(prv_count(&s_usb, MapsFrame_Error), 1);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_Offset);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Error), 1000);

  // The host goes back to its last ACK: what came already is dropped, the rest taken
  prv_send_data(&s_usb, 0, 1500);
  prv_send_range(&s_usb, 1500, (uint32_t)size, 1000);
  maps_proto_idle(&s_p);
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_m(s_st.data, s_file, size);
  cl_assert_equal_i(prv_count(&s_usb, MapsFrame_Error), 1);
}

void test_maps_proto__end_checks(void) {
  size_t size = prv_make_route(s_file, 100, "End");

  // END before everything came
  prv_send_begin(&s_usb, MapsKind_Route, size);
  prv_send_data(&s_usb, 0, 100);
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Invalid);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Ack), 100);

  // A file whose bytes are not those of its CRC
  prv_send_range(&s_usb, 100, (uint32_t)size, 500);
  maps_proto_flush(&s_p);
  s_st.data[60] ^= 1U;
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Crc);
  cl_assert_equal_i(s_st.committed[1], 0);

  // END with no transfer
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_NoTransfer);
  (void)size;
}

void test_maps_proto__bad_header(void) {
  const size_t size = prv_make_route(s_file, 100, "Bad");

  s_file[0] = 'X';
  prv_send_begin(&s_usb, MapsKind_Route, size);
  prv_send_data(&s_usb, 0, 100);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_Format);
  cl_assert(!s_p.active);
  cl_assert_equal_i(s_st.aborts, 1);

  // A route sent as a map
  prv_make_route(s_file, 100, "Bad");
  prv_send_begin(&s_usb, MapsKind_Map, size);
  prv_send_data(&s_usb, 0, 200);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_Format);
}

void test_maps_proto__write_error(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 4, "Io");

  prv_send_begin(&s_usb, MapsKind_Map, size);
  s_st.fail_write = MapsStatus_NoSpace;
  prv_send_range(&s_usb, 0, 4096, 1024);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_NoSpace);
  cl_assert(!s_p.active);
  // What follows has no transfer
  prv_send_data(&s_usb, 4096, 1024);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_NoTransfer);
}

void test_maps_proto__cancel_and_delete(void) {
  const size_t size = prv_make_route(s_file, 100, "C");
  uint8_t kind = MapsKind_Map;

  prv_send_type(&s_usb, MapsFrame_Cancel);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_NoTransfer);

  prv_send_begin(&s_usb, MapsKind_Route, size);
  prv_send_data(&s_usb, 0, 200);
  prv_send_type(&s_usb, MapsFrame_Cancel);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert(!s_st.active);
  prv_send_data(&s_usb, 200, 100);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_NoTransfer);

  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Delete, &kind, 1U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(s_st.removed, 1);
  kind = 7;
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Delete, &kind, 1U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Invalid);
  maps_proto_set_allowed(&s_p, false);
  kind = MapsKind_Route;
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Delete, &kind, 1U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_NotAllowed);
  cl_assert_equal_i(s_st.removed, 1);
}

void test_maps_proto__resume_after_a_dropped_link(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 5, "Resume");
  struct maps_status st;

  prv_feed(&s_ble, 9, s_buf, prv_begin(s_buf, MapsKind_Map, s_file, size));
  for (uint32_t off = 0; off < 5000; off += 200) {
    prv_feed(&s_ble, 9, s_buf, prv_data(s_buf, off, &s_file[off], 200));
  }
  maps_proto_idle(&s_p);
  // The link drops: what came is stored, and kept
  maps_proto_link_closed(&s_p, &s_ble.link, 9);
  cl_assert_equal_i(s_st.stored, 5000);
  maps_proto_get_status(&s_p, &st);
  cl_assert_equal_i(st.state, MAPS_XFER_PAUSED);
  cl_assert_equal_i(s_ble.events[MAPS_LINK_RELEASED], 1);

  // Over USB now: the same file goes on from there
  prv_send_begin(&s_usb, MapsKind_Map, size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Ok);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Ready), 5000);
  prv_send_range(&s_usb, 5000, (uint32_t)size, 4096);
  maps_proto_idle(&s_p);
  prv_send_type(&s_usb, MapsFrame_End);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_m(s_st.data, s_file, size);
}

void test_maps_proto__disallowing_cancels(void) {
  const size_t size = prv_make_route(s_file, 100, "Off");
  struct maps_status st;

  prv_send_begin(&s_usb, MapsKind_Route, size);
  prv_send_data(&s_usb, 0, 100);
  maps_proto_set_allowed(&s_p, false);
  cl_assert(!s_p.active);
  cl_assert(!s_st.active);
  maps_proto_get_status(&s_p, &st);
  cl_assert_equal_i(st.state, MAPS_XFER_FAILED);
  cl_assert_equal_i(st.result, MapsStatus_NotAllowed);
}

void test_maps_proto__status(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 400, 6, "Rate");
  struct maps_status st;

  prv_send_begin(&s_usb, MapsKind_Map, size);
  prv_send_range(&s_usb, 0, 20000, 4096);
  maps_proto_flush(&s_p);
  s_now += 2000U;
  maps_proto_get_status(&s_p, &st);
  cl_assert_equal_i(st.state, MAPS_XFER_RUNNING);
  cl_assert_equal_i(st.transport, MAPS_TRANSPORT_USB);
  cl_assert_equal_i(st.stored, 20000);
  cl_assert_equal_i(st.rate, 10000);
}

void test_maps_proto__garbage(void) {
  // Unknown frames and a control frame too long
  uint8_t junk[40] = {0};

  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, 0x42, junk, 3));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_Invalid);
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Begin, junk, sizeof(junk)));
  cl_assert_equal_i(s_usb.num, 2);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Error), MapsStatus_Invalid);
  // A Bluetooth write cut short
  prv_feed(&s_ble, 0, s_buf, 2);
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Error), MapsStatus_Invalid);
  // The stream still parses
  prv_send_hello(&s_usb);
  cl_assert_equal_i(s_usb.type[s_usb.num - 1], MapsFrame_Info);
}

// Orbits come as a third kind, and INFO says what is stored and until when it holds
void test_maps_proto__orbits(void) {
  const size_t size = prv_make_epo(s_file, 411120U, 2, 32, 5, "Orbits");
  uint8_t pl[1] = {MapsKind_Epo};

  prv_send_hello(&s_usb);
  prv_send_begin(&s_usb, MapsKind_Epo, size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Ok);
  prv_feed(&s_usb, 0, s_buf, prv_data(s_buf, 0, s_file, 4000));
  prv_feed(&s_usb, 0, s_buf, prv_data(s_buf, 4000, &s_file[4000], size - 4000));
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_End, nullptr, 0U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(s_st.committed[2], size);

  prv_send_hello(&s_usb);
  const int i = prv_last(&s_usb, MapsFrame_Info);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[i][32]), size);
  cl_assert_equal_i(pbl_get_le32(&s_usb.pl[i][40]), 1796601582);

  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Delete, pl, sizeof(pl)));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(s_st.committed[2], 0);

  // A fourth kind there is not
  pl[0] = 4;
  prv_feed(&s_usb, 0, s_buf, prv_frame(s_buf, MapsFrame_Delete, pl, sizeof(pl)));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Invalid);
}
