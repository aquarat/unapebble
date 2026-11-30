/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The store on PFS on a fake flash: a file written, read back and made current; replaced while a
// reader holds the old one; dropped; deleted; what a reboot keeps; its room.

#include "maps_test_util.h"

#include <pbl/fs/fs.h>

#include <fake_pfs.h>
#include <fake_spi_flash.h>

static const struct maps_store_ops *s_ops = &maps_store_fs_ops;
static uint8_t s_file[300 * 1024];
static uint8_t s_read[300 * 1024];

static bool prv_exists(const char *path) {
  struct pbl_fs_dirent e;
  return pbl_fs_stat(path, &e) == 0;
}

// A whole file through the store, in pieces of n
static MapsStatus prv_store(MapsKind kind, const uint8_t *file, size_t size, size_t n) {
  uint32_t off = 1U;
  MapsStatus st = s_ops->begin(kind, (uint32_t)size, pbl_crc32(0, file, size), &off);

  if (st != MapsStatus_Ok) {
    return st;
  }
  cl_assert_equal_i(off, 0);
  for (; off < size; off += n) {
    st = s_ops->write(off, &file[off], PBL_MIN(n, size - off));
    if (st != MapsStatus_Ok) {
      return st;
    }
  }
  return s_ops->commit();
}

static void prv_read_current(MapsKind kind, uint8_t *out, size_t size) {
  struct pbl_fs_file f;

  cl_assert_equal_i(maps_store_open(kind, &f), 0);
  cl_assert_equal_i(pbl_fs_read(&f, out, size), size);
  maps_store_close(kind, &f);
}

void test_maps_store__initialize(void) {
  fake_spi_flash_init(0, 0x1000000);
  fake_pfs_mount();
  maps_store_init();
}

void test_maps_store__empty(void) {
  struct pbl_fs_file f;
  struct maps_store_info info;

  cl_assert_equal_i(maps_store_open(MapsKind_Map, &f), -ENOENT);
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), -ENOENT);
  s_ops->info(&info);
  cl_assert_equal_i(info.size[0], 0);
  cl_assert_equal_i(info.size[1], 0);
  cl_assert_equal_i(info.map_cap, 4096 * 1024);
  cl_assert(info.free > 10U * 1024U * 1024U);
}

void test_maps_store__store_and_read(void) {
  const size_t size = prv_make_map(s_file, 20, 20, 500, 1, "Zurich");
  const uint32_t gen = maps_store_generation();
  struct maps_store_summary sum;

  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size, 4096), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_generation(), gen + 1U);
  prv_read_current(MapsKind_Map, s_read, size);
  cl_assert_equal_m(s_read, s_file, size);

  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.map.size, size);
  cl_assert_equal_i(sum.map.crc, pbl_crc32(0, s_file, size));
  cl_assert_equal_s(sum.map.name, "Zurich");
  cl_assert_equal_i(sum.map.count, 1);
  cl_assert_equal_i(sum.map.min_lat_e7, 514000000);
  cl_assert_equal_i(sum.route.size, 0);
  cl_assert_equal_i(sum.used, size);

  // A route beside it
  const size_t rsize = prv_make_route(s_file, 2048, "Loop");
  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, rsize, 210), MapsStatus_Ok);
  maps_store_get_summary(&sum);
  cl_assert_equal_s(sum.route.name, "Loop");
  cl_assert_equal_i(sum.route.count, 2048);
  cl_assert_equal_i(sum.route.length_dm, 12345);

  // A reboot keeps both
  fake_pfs_mount();
  maps_store_init();
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.map.size, size);
  cl_assert_equal_i(sum.route.size, rsize);
  prv_read_current(MapsKind_Route, s_read, rsize);
  cl_assert_equal_m(s_read, s_file, rsize);
}

void test_maps_store__replace_with_a_reader(void) {
  size_t size1 = prv_make_map(s_file, 10, 10, 300, 1, "Old");
  struct pbl_fs_file reader;
  uint8_t head[64];
  size_t size2;

  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size1, 4096), MapsStatus_Ok);
  cl_assert(prv_exists("/maps/map.0"));
  cl_assert_equal_i(maps_store_open(MapsKind_Map, &reader), 0);
  // One reader at a time
  struct pbl_fs_file other;
  cl_assert_equal_i(maps_store_open(MapsKind_Map, &other), -EBUSY);

  size2 = prv_make_map(s_file, 12, 12, 300, 2, "New");
  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size2, 4096), MapsStatus_Ok);
  cl_assert(prv_exists("/maps/map.1"));

  // The reader still has the old one, whole; a new reader gets the new one
  cl_assert(prv_exists("/maps/map.0"));
  cl_assert_equal_i(pbl_fs_seek(&reader, 0, PBL_FS_SEEK_SET), 0);
  cl_assert_equal_i(pbl_fs_read(&reader, head, sizeof(head)), sizeof(head));
  cl_assert_equal_s((const char *)&head[40], "Old");
  prv_read_current(MapsKind_Map, s_read, size2);
  cl_assert_equal_m(s_read, s_file, size2);

  // A third file has no slot while the reader holds the first
  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size2, 4096), MapsStatus_Busy);

  // Its close deletes the old one
  maps_store_close(MapsKind_Map, &reader);
  cl_assert(!prv_exists("/maps/map.0"));
  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size2, 4096), MapsStatus_Ok);
  cl_assert(prv_exists("/maps/map.0"));
  cl_assert(!prv_exists("/maps/map.1"));
}

void test_maps_store__reader_of_a_process_that_died(void) {
  const size_t size = prv_make_route(s_file, 100, "R");
  struct pbl_fs_file f;

  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, size, 512), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), 0);
  cl_assert_equal_i(maps_store_remove(MapsKind_Route), MapsStatus_Ok);
  cl_assert(prv_exists("/maps/route.0"));
  // Its process ends without closing it
  maps_store_process_cleanup(pebble_task_get_current());
  cl_assert(!prv_exists("/maps/route.0"));
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), -ENOENT);
}

void test_maps_store__abort_and_resume(void) {
  const size_t size = prv_make_map(s_file, 10, 10, 300, 3, "Part");
  const uint32_t crc = pbl_crc32(0, s_file, size);
  uint32_t off;
  struct maps_store_summary sum;

  cl_assert_equal_i(s_ops->begin(MapsKind_Map, (uint32_t)size, crc, &off), MapsStatus_Ok);
  cl_assert_equal_i(s_ops->write(0, s_file, 10000), MapsStatus_Ok);
  // The same file again: on from what is stored
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, (uint32_t)size, crc, &off), MapsStatus_Ok);
  cl_assert_equal_i(off, 10000);
  // Written again from before that: the same bytes
  cl_assert_equal_i(s_ops->write(8000, &s_file[8000], size - 8000), MapsStatus_Ok);
  cl_assert_equal_i(s_ops->commit(), MapsStatus_Ok);
  prv_read_current(MapsKind_Map, s_read, size);
  cl_assert_equal_m(s_read, s_file, size);

  // Another file drops the part of the first
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, (uint32_t)size, crc ^ 1U, &off), MapsStatus_Ok);
  cl_assert_equal_i(s_ops->write(0, s_file, 1000), MapsStatus_Ok);
  cl_assert(prv_exists("/maps/map.1"));
  s_ops->abort();
  cl_assert(!prv_exists("/maps/map.1"));
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.map.size, size);

  // A part left at a reboot is deleted
  struct pbl_fs_file part;
  cl_assert_equal_i(fake_pfs_create(&part, "/maps/map.1", 4096), 0);
  cl_assert_equal_i(pbl_fs_write(&part, s_file, 1000), 1000);
  pbl_fs_close(&part);
  fake_pfs_mount();
  maps_store_init();
  cl_assert(!prv_exists("/maps/map.1"));
  prv_read_current(MapsKind_Map, s_read, size);
  cl_assert_equal_m(s_read, s_file, size);
}

void test_maps_store__checks(void) {
  size_t size = prv_make_map(s_file, 10, 10, 300, 4, "Bad");
  struct maps_store_summary sum;

  // The CRC of the whole is not BEGIN's
  uint32_t off;
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, (uint32_t)size, 1234U, &off), MapsStatus_Ok);
  cl_assert_equal_i(s_ops->write(0, s_file, size), MapsStatus_Ok);
  cl_assert_equal_i(s_ops->commit(), MapsStatus_Crc);
  cl_assert(!prv_exists("/maps/map.0"));

  // The header's CRC does not match
  s_file[size - 1] ^= 0x55U;
  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size, 4096), MapsStatus_Crc);

  // A level's index past the end
  size = prv_make_map(s_file, 10, 10, 300, 4, "Bad");
  pbl_put_le16(60000U, &s_file[64 + 8]);
  pbl_put_le32(pbl_crc32(0, &s_file[16], size - 16U), &s_file[12]);
  cl_assert_equal_i(prv_store(MapsKind_Map, s_file, size, 4096), MapsStatus_Format);

  // A route whose size is not that of its points
  size = prv_make_route(s_file, 100, "R");
  pbl_put_le32(99U, &s_file[16]);
  pbl_put_le32(pbl_crc32(0, &s_file[16], size - 16U), &s_file[12]);
  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, size, 4096), MapsStatus_Format);

  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.map.size, 0);
  cl_assert_equal_i(sum.route.size, 0);
}

void test_maps_store__room(void) {
  uint32_t off;
  struct maps_store_info info;

  // Larger than a map may be, or than a route has
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, 4096U * 1024U + 1U, 0, &off), MapsStatus_TooBig);
  cl_assert_equal_i(s_ops->begin(MapsKind_Route, MAPS_ROUTE_MAX_SIZE + 8U, 0, &off),
                    MapsStatus_TooBig);
  cl_assert_equal_i(s_ops->begin(MapsKind_Route, 20U, 0, &off), MapsStatus_Format);

  // A filesystem nearly full: what does not fit with the reserve is refused
  struct pbl_fs_file filler;
  s_ops->info(&info);
  cl_assert(info.free > 3U * 1024U * 1024U);
  cl_assert_equal_i(fake_pfs_create(&filler, "/filler", info.free - 2U * 1024U * 1024U), 0);
  pbl_fs_close(&filler);
  s_ops->info(&info);
  cl_assert(info.free < 2U * 1024U * 1024U + 64U * 1024U);
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, info.free + 4096U, 0, &off), MapsStatus_NoSpace);
  cl_assert_equal_i(s_ops->begin(MapsKind_Map, 1024U * 1024U, 0, &off), MapsStatus_Ok);
  s_ops->abort();
  cl_assert_equal_i(pbl_fs_unlink("/filler"), 0);
}

void test_maps_store__delete(void) {
  const size_t size = prv_make_route(s_file, 100, "Del");
  const uint32_t gen = maps_store_generation();
  struct pbl_fs_file f;

  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, size, 512), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_remove(MapsKind_Route), MapsStatus_Ok);
  cl_assert_equal_i(maps_store_generation(), gen + 2U);
  cl_assert(!prv_exists("/maps/route.0"));
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), -ENOENT);
  // Nothing to delete
  cl_assert_equal_i(maps_store_remove(MapsKind_Route), MapsStatus_Ok);
  // A reboot keeps it deleted
  fake_pfs_mount();
  maps_store_init();
  cl_assert_equal_i(maps_store_open(MapsKind_Route, &f), -ENOENT);
}

void test_maps_store__pointer_lost(void) {
  const size_t size = prv_make_route(s_file, 100, "Lost");
  struct maps_store_summary sum;

  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, size, 512), MapsStatus_Ok);
  // As after a restart in the instant of the pointer's replacement: the slot that checks whole
  cl_assert_equal_i(pbl_fs_unlink("/maps/current"), 0);
  fake_pfs_mount();
  maps_store_init();
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.route.size, size);
  cl_assert(prv_exists("/maps/current"));
}

// Orbits ///////////////////////////////////////////////////////////////////////////////////////

// GPS hour 411120: 2026-11-30 00:00 GPS, 2026-11-29 23:59:42 UTC
#define EPO_HOUR 411120U

void test_maps_store__orbits(void) {
  const size_t size = prv_make_epo(s_file, EPO_HOUR, 28, 32, 3, "MediaTek EPO GPS");
  struct maps_store_summary sum;
  struct maps_store_info info;

  cl_assert_equal_i(size, 64 + 28 * 32 * 72);
  cl_assert_equal_i(prv_store(MapsKind_Epo, s_file, size, 4096), MapsStatus_Ok);
  prv_read_current(MapsKind_Epo, s_read, size);
  cl_assert_equal_m(s_read, s_file, size);

  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.epo.size, size);
  cl_assert_equal_s(sum.epo.name, "MediaTek EPO GPS");
  cl_assert_equal_i(sum.epo.count, 28);
  cl_assert_equal_i(sum.epo.start_utc, 1795996800 - 18);
  cl_assert_equal_i(sum.epo.end_utc, 1795996800 - 18 + 7 * 86400);
  cl_assert_equal_i(sum.used, size);
  s_ops->info(&info);
  cl_assert_equal_i(info.size[2], size);
  cl_assert_equal_i(info.epo_end, 1795996800 - 18 + 7 * 86400);

  // A map beside it, and a reboot keeps both
  const size_t msize = prv_make_map(s_read, 4, 4, 100, 1, "M");
  cl_assert_equal_i(prv_store(MapsKind_Map, s_read, msize, 4096), MapsStatus_Ok);
  fake_pfs_mount();
  maps_store_init();
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.epo.size, size);
  cl_assert_equal_i(sum.map.size, msize);

  cl_assert_equal_i(maps_store_remove(MapsKind_Epo), MapsStatus_Ok);
  cl_assert(!prv_exists("/maps/epo.0"));
  cl_assert(!prv_exists("/maps/epo.1"));
}

void test_maps_store__orbit_checks(void) {
  size_t size;
  uint32_t off;

  // Not on a set's hour, no sets, a size not that of its records, an unknown flag, no system
  const struct {
    size_t at;
    uint8_t value;
  } bad[] = {{16, 0xF1}, {20, 0}, {22, 31}, {25, 1}, {24, 0}, {24, 0x20}};
  for (size_t i = 0; i < sizeof(bad) / sizeof(bad[0]); i++) {
    size = prv_make_epo(s_file, EPO_HOUR, 4, 32, 1, "Bad");
    s_file[bad[i].at] = bad[i].value;
    pbl_put_le32(pbl_crc32(0, &s_file[16], size - 16U), &s_file[12]);
    cl_assert_equal_i(prv_store(MapsKind_Epo, s_file, size, 4096), MapsStatus_Format);
  }

  cl_assert_equal_i(s_ops->begin(MapsKind_Epo, MAPS_UEPO_MAX_SIZE + 72U, 0, &off),
                    MapsStatus_TooBig);
  cl_assert_equal_i(s_ops->begin(MapsKind_Epo, 63U, 0, &off), MapsStatus_Format);
}

void test_maps_store__orbit_sets(void) {
  MapsUepoHeader h;

  prv_make_epo(s_file, EPO_HOUR, 4, 32, 1, "Sets");
  memcpy(&h, s_file, sizeof(h));
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR - 1U), -1);
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR), 0);
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR + 5U), 0);
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR + 6U), 1);
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR + 23U), 3);
  cl_assert_equal_i(maps_epo_set_for(&h, EPO_HOUR + 24U), -1);

  // Unix time to GPS hours and back, 18 leap seconds apart
  cl_assert_equal_i(maps_epo_gps_hour(1795996800 - 18), EPO_HOUR);
  cl_assert_equal_i(maps_epo_gps_hour(1795996800 - 19), EPO_HOUR - 1U);
  cl_assert_equal_i(maps_epo_hour_utc(EPO_HOUR), 1795996800 - 18);
}

// A store of version 1, before the orbits: its pointer of 32 bytes is read, and replaced at the
// next change
void test_maps_store__pointer_of_version_1(void) {
  const size_t size = prv_make_route(s_file, 100, "Old");
  uint8_t ptr[32] = {'M', 'C', 'U', 'R', 1, 0xff, 0};
  struct pbl_fs_file f;
  struct maps_store_summary sum;

  cl_assert_equal_i(prv_store(MapsKind_Route, s_file, size, 512), MapsStatus_Ok);
  // The route in slot 0, as version 1 would have had it
  cl_assert(prv_exists("/maps/route.0"));
  pbl_put_le32((uint32_t)size, &ptr[16]);
  pbl_put_le32(pbl_crc32(0, s_file, size), &ptr[20]);
  pbl_put_le32(pbl_crc32(0, ptr, 28), &ptr[28]);
  cl_assert(pbl_fs_open(&f, "/maps/current", PBL_FS_O_REPLACE | PBL_FS_O_CREATE) >= 0);
  cl_assert_equal_i(pbl_fs_truncate(&f, 32), 0);
  cl_assert_equal_i(pbl_fs_write(&f, ptr, 32), 32);
  cl_assert_equal_i(pbl_fs_close(&f), 0);

  fake_pfs_mount();
  maps_store_init();
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.route.size, size);
  cl_assert_equal_i(sum.map.size, 0);
  cl_assert_equal_i(sum.epo.size, 0);

  // Orbits stored: the pointer of version 2 keeps the route
  const size_t esize = prv_make_epo(s_read, EPO_HOUR, 2, 32, 1, "E");
  cl_assert_equal_i(prv_store(MapsKind_Epo, s_read, esize, 4096), MapsStatus_Ok);
  fake_pfs_mount();
  maps_store_init();
  maps_store_get_summary(&sum);
  cl_assert_equal_i(sum.route.size, size);
  cl_assert_equal_i(sum.epo.size, esize);
}
