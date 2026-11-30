/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The protocol and the store together on PFS: the web app's recorded session
// (tests/fixtures/maps/session.bin, written by tools/una/maploader) replayed as a byte stream, and
// a map sent over a stream that drops and comes back over Bluetooth.

#include "maps_test_util.h"

#include <stdio.h>
#include <stdlib.h>

#include <pbl/fs/fs.h>

#include <fake_pfs.h>
#include <fake_spi_flash.h>

static struct maps_proto s_p;
static struct test_link s_usb;
static struct test_link s_ble;
static uint8_t s_file[200 * 1024];
static uint8_t s_buf[8192];

static uint64_t prv_now(void) {
  return 0U;
}

static size_t prv_load(const char *name, uint8_t *out, size_t room) {
  char path[256];
  FILE *f;
  size_t n;

  snprintf(path, sizeof(path), "%s/%s", MAPS_FIXTURES, name);
  f = fopen(path, "rb");
  cl_assert_(f != nullptr, path);
  n = fread(out, 1, room, f);
  fclose(f);
  return n;
}

void test_maps_session__initialize(void) {
  fake_spi_flash_init(0, 0x1000000);
  fake_pfs_mount();
  maps_store_init();
  maps_proto_init(&s_p, &maps_store_fs_ops, prv_now);
  maps_proto_set_allowed(&s_p, true);
  prv_link_init(&s_usb, MAPS_WINDOW_STREAM, MAPS_STREAM_DATA);
  prv_link_init(&s_ble, MAPS_WINDOW_BLE, 210U);
}

void test_maps_session__replay_fixture(void) {
  uint8_t session[4096];
  uint8_t route[1024];
  const size_t n = prv_load("session.bin", session, sizeof(session));
  const size_t size = prv_load("small.urte", route, sizeof(route));
  struct maps_store_summary sum;
  struct pbl_fs_file f;

  // As the console takes it: in pieces that do not respect the frames
  for (size_t off = 0; off < n; off += 7) {
    maps_proto_feed(&s_p, &s_usb.link, 0, true, false, &session[off], PBL_MIN((size_t)7, n - off));
  }
  maps_proto_idle(&s_p);

  cl_assert_equal_i(s_usb.type[0], MapsFrame_Info);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Ready), MapsStatus_Ok);
  cl_assert_equal_i(prv_offset(&s_usb, MapsFrame_Ack), size);
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  cl_assert_equal_i(prv_count(&s_usb, MapsFrame_Error), 0);

  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.route.size, size);
  cl_assert_equal_i(sum.route.crc, pbl_crc32(0, route, size));
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), 0);
  cl_assert_equal_i(pbl_fs_read(&f, s_buf, size), size);
  maps_store_close(MapsKind_Route, &f);
  cl_assert_equal_m(s_buf, route, size);
}

void test_maps_session__fixture_map(void) {
  const size_t size = prv_load("small.umap", s_file, sizeof(s_file));
  struct maps_store_summary sum;

  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_begin(s_buf, MapsKind_Map, s_file, size));
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf, prv_data(s_buf, 0, s_file, size));
  maps_proto_idle(&s_p);
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_frame(s_buf, MapsFrame_End, nullptr, 0U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.map.size, size);
}

// The browser's orbit file, as its fixture: taken, and its time from its header
void test_maps_session__fixture_orbits(void) {
  const size_t size = prv_load("small.uepo", s_file, sizeof(s_file));
  struct maps_store_summary sum;

  cl_assert_equal_i(size, 64 + 2 * 32 * 72);
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_begin(s_buf, MapsKind_Epo, s_file, size));
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf, prv_data(s_buf, 0, s_file, 4096));
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_data(s_buf, 4096, &s_file[4096], size - 4096));
  maps_proto_idle(&s_p);
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_frame(s_buf, MapsFrame_End, nullptr, 0U));
  cl_assert_equal_i(prv_status(&s_usb, MapsFrame_Done), MapsStatus_Ok);
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.epo.size, size);
  cl_assert_equal_s(sum.epo.name, "Fixture EPO");
  cl_assert_equal_i(sum.epo.count, 2);
  cl_assert_equal_i(sum.epo.start_utc, 1795996800 - 18);
  cl_assert_equal_i(sum.epo.end_utc, 1795996800 - 18 + 12 * 3600);
}

void test_maps_session__dropped_and_resumed(void) {
  const size_t size = prv_make_map(s_file, 20, 20, 400, 9, "Resumed");
  struct pbl_fs_file f;
  uint32_t from;

  // Over USB, a third of it, then the cable goes
  maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                  prv_begin(s_buf, MapsKind_Map, s_file, size));
  for (uint32_t off = 0; off < size / 3U; off += 4096) {
    maps_proto_feed(&s_p, &s_usb.link, 0, true, false, s_buf,
                    prv_data(s_buf, off, &s_file[off], PBL_MIN((size_t)4096, size / 3U - off)));
  }
  maps_proto_link_closed(&s_p, &s_usb.link, 0);

  // Over Bluetooth, from where the watch says
  maps_proto_feed(&s_p, &s_ble.link, 1, true, true, s_buf,
                  prv_begin(s_buf, MapsKind_Map, s_file, size));
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Ready), MapsStatus_Ok);
  from = prv_offset(&s_ble, MapsFrame_Ready);
  cl_assert_equal_i(from, size / 3U);
  for (uint32_t off = from; off < size; off += 210) {
    maps_proto_feed(&s_p, &s_ble.link, 1, true, true, s_buf,
                    prv_data(s_buf, off, &s_file[off], PBL_MIN((size_t)210, size - off)));
    maps_proto_idle(&s_p);
  }
  maps_proto_feed(&s_p, &s_ble.link, 1, true, true, s_buf,
                  prv_frame(s_buf, MapsFrame_End, nullptr, 0U));
  cl_assert_equal_i(prv_status(&s_ble, MapsFrame_Done), MapsStatus_Ok);

  cl_assert_equal_i(maps_store_open(MapsKind_Map, &f), 0);
  static uint8_t s_read[200 * 1024];
  cl_assert_equal_i(pbl_fs_read(&f, s_read, size), size);
  maps_store_close(MapsKind_Map, &f);
  cl_assert_equal_m(s_read, s_file, size);
}
