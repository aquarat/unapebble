/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The map, the route and the orbits in the filesystem. PFS has fixed-size files, no rename, one
// open per file, and removing an open file is fatal, so each kind has two slot files, /maps/map.0
// and .1 (likewise route and epo), and a small pointer file, /maps/current, says which slot is
// current: written with PBL_FS_O_REPLACE, it switches atomically, and a restart keeps either the
// old or the new. A new file goes to the other slot; the slot it replaces is deleted at once, or
// when its reader closes it, or at the next transfer. Slots the pointer does not name are deleted
// at boot.

#include "maps_priv.h"

#include <errno.h>
#include <stdatomic.h>
#include <stdio.h>
#include <string.h>

#include <pbl/crc/crc.h>
#include <pbl/fs/fs.h>
#include <pbl/fs/pfs.h>
#include <pbl/kernel/mutex.h>
#include <pbl/logging/logging.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>

#include <kernel/pebble_tasks.h>

PBL_LOG_MODULE_DECLARE(service_maps, CONFIG_SERVICE_MAPS_LOG_LEVEL);

#define POINTER_PATH    "/maps/current"
#define POINTER_MAGIC   "MCUR"
// Version 1 had the map and the route, in 32 bytes
#define POINTER_VERSION 2U
#define POINTER_LEN     48U
#define POINTER_V1_LEN  32U
#define NO_SLOT         0xffU

#ifdef CONFIG_APP_SPORT_FREE_RESERVE_KIB
#define RESERVE (CONFIG_APP_SPORT_FREE_RESERVE_KIB * 1024U)
#else
#define RESERVE (1024U * 1024U)
#endif

#define MAP_CAP ((uint32_t)CONFIG_SERVICE_MAPS_MAX_KIB * 1024U)

#define READ_CHUNK 1024U

struct prv_kind {
  uint8_t cur;
  bool open[2];
  // Who has it open, and the handle, for a process that ends without closing it
  PebbleTask opener[2];
  struct pbl_fs_file handle[2];
  // Replaced while open: deleted at its close
  bool stale[2];
  struct maps_file_summary sum;
};

static PBL_MUTEX_DEFINE(s_lock);
static struct prv_kind s_kinds[MAPS_NUM_KINDS];
static atomic_uint s_generation;

// The file being written: the worker's alone
static struct {
  bool active;
  MapsKind kind;
  uint8_t slot;
  uint32_t size;
  uint32_t crc;
  uint32_t stored;
  struct pbl_fs_file file;
} s_part;

static uint8_t s_buf[READ_CHUNK];

static struct prv_kind *prv_kind(MapsKind kind) {
  return &s_kinds[kind - MapsKind_Map];
}

static MapsKind prv_kind_of(size_t k) {
  return (MapsKind)(MapsKind_Map + k);
}

static const char *prv_name(MapsKind kind) {
  return kind == MapsKind_Map ? "map" : kind == MapsKind_Route ? "route" : "epo";
}

static void prv_path(char *out, size_t len, MapsKind kind, uint8_t slot) {
  snprintf(out, len, "/maps/%s.%u", prv_name(kind), (unsigned int)slot);
}

static bool prv_exists(const char *path) {
  struct pbl_fs_dirent e;

  return pbl_fs_stat(path, &e) == 0;
}

static void prv_unlink(MapsKind kind, uint8_t slot) {
  char path[24];

  prv_path(path, sizeof(path), kind, slot);
  if (prv_exists(path)) {
    int ret = pbl_fs_unlink(path);

    PBL_LOG_DBG("Removed %s (%d)", path, ret);
  }
}

// s_lock held
static int prv_write_pointer(void) {
  uint8_t buf[POINTER_LEN] = {0};
  struct pbl_fs_file f;
  int ret;

  memcpy(buf, POINTER_MAGIC, 4);
  buf[4] = POINTER_VERSION;
  for (size_t k = 0; k < MAPS_NUM_KINDS; k++) {
    buf[5U + k] = s_kinds[k].cur;
    pbl_put_le32(s_kinds[k].sum.size, &buf[8U + 8U * k]);
    pbl_put_le32(s_kinds[k].sum.crc, &buf[12U + 8U * k]);
  }
  pbl_put_le32(pbl_crc32(0, buf, POINTER_LEN - 4U), &buf[POINTER_LEN - 4U]);

  ret = pbl_fs_open(&f, POINTER_PATH, PBL_FS_O_REPLACE | PBL_FS_O_CREATE);
  if (ret < 0) {
    return ret;
  }
  ret = pbl_fs_truncate(&f, POINTER_LEN);
  if (ret == 0 && pbl_fs_write(&f, buf, POINTER_LEN) != (ssize_t)POINTER_LEN) {
    ret = -EIO;
  }
  if (ret != 0) {
    // Closed without its bytes: the current version stays
    (void)pbl_fs_close(&f);
    return ret;
  }

  return pbl_fs_close(&f);
}

// The kinds the pointer file holds, 0 without a good one
static size_t prv_read_pointer(uint8_t buf[POINTER_LEN]) {
  struct pbl_fs_file f;
  size_t len;
  off_t size;

  if (pbl_fs_open(&f, POINTER_PATH, PBL_FS_O_READ) < 0) {
    return 0U;
  }
  size = pbl_fs_size(&f);
  len = size == (off_t)POINTER_V1_LEN ? POINTER_V1_LEN : POINTER_LEN;
  if (size != (off_t)len || pbl_fs_read(&f, buf, len) != (ssize_t)len) {
    len = 0U;
  }
  (void)pbl_fs_close(&f);

  if (len == 0U || memcmp(buf, POINTER_MAGIC, 4) != 0 ||
      buf[4] != (len == POINTER_LEN ? POINTER_VERSION : 1U) ||
      pbl_get_le32(&buf[len - 4U]) != pbl_crc32(0, buf, len - 4U)) {
    return 0U;
  }

  return len == POINTER_LEN ? MAPS_NUM_KINDS : 2U;
}

// Read a whole file back: its header against its size, the header's CRC of bytes 16 on, the CRC of
// the whole against @p crc unless it is null. Fills @p sum.
static MapsStatus prv_verify(struct pbl_fs_file *f, MapsKind kind, uint32_t size,
                             const uint32_t *crc, struct maps_file_summary *sum) {
  uint8_t head[MAPS_HEAD_LEN];
  const size_t head_len = maps_format_head_len(kind, size);
  uint32_t crc_all = 0U;
  uint32_t crc_tail = 0U;
  uint32_t off = 0U;
  MapsStatus st;

  if (pbl_fs_seek(f, 0, PBL_FS_SEEK_SET) != 0) {
    return MapsStatus_Io;
  }

  while (off < size) {
    const size_t n = PBL_MIN((size_t)(size - off), sizeof(s_buf));

    if (pbl_fs_read(f, s_buf, n) != (ssize_t)n) {
      return MapsStatus_Io;
    }
    if (off < head_len) {
      memcpy(&head[off], s_buf, PBL_MIN(n, head_len - off));
    }
    crc_all = pbl_crc32(crc_all, s_buf, n);
    if (off + n > MAPS_CRC_START) {
      const size_t skip = off >= MAPS_CRC_START ? 0U : MAPS_CRC_START - off;

      crc_tail = pbl_crc32(crc_tail, &s_buf[skip], n - skip);
    }
    off += n;
  }

  st = maps_format_check(kind, head, head_len, size);
  if (st != MapsStatus_Ok) {
    return st;
  }
  if (pbl_get_le32(&head[12]) != crc_tail || (crc != nullptr && *crc != crc_all)) {
    return MapsStatus_Crc;
  }

  maps_format_summary(kind, head, head_len, sum);
  sum->crc = crc_all;

  return MapsStatus_Ok;
}

static MapsStatus prv_verify_path(MapsKind kind, uint8_t slot, const uint32_t *size,
                                  const uint32_t *crc, struct maps_file_summary *sum) {
  char path[24];
  struct pbl_fs_file f;
  struct pbl_fs_dirent e;
  MapsStatus st;

  prv_path(path, sizeof(path), kind, slot);
  if (pbl_fs_stat(path, &e) != 0 || (size != nullptr && e.size != *size)) {
    return MapsStatus_Io;
  }
  if (pbl_fs_open(&f, path, PBL_FS_O_READ) < 0) {
    return MapsStatus_Io;
  }
  st = prv_verify(&f, kind, (uint32_t)e.size, crc, sum);
  (void)pbl_fs_close(&f);

  return st;
}

void maps_store_init(void) {
  uint8_t ptr[POINTER_LEN];
  const size_t kinds = prv_read_pointer(ptr);
  const bool have = kinds > 0U;
  bool rewrite = false;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (uint8_t k = 0; k < MAPS_NUM_KINDS; k++) {
    const MapsKind kind = prv_kind_of(k);
    struct prv_kind *pk = &s_kinds[k];

    *pk = (struct prv_kind){.cur = NO_SLOT};
    if (have && k < kinds && ptr[5U + k] <= 1U) {
      const uint32_t size = pbl_get_le32(&ptr[8U + 8U * k]);
      const uint32_t crc = pbl_get_le32(&ptr[12U + 8U * k]);

      // Its whole CRC was checked when it came: the header and the size will do
      char path[24];
      struct pbl_fs_file f;

      prv_path(path, sizeof(path), kind, ptr[5U + k]);
      if (pbl_fs_open(&f, path, PBL_FS_O_READ) >= 0) {
        uint8_t head[MAPS_HEAD_LEN];
        const size_t head_len = maps_format_head_len(kind, size);

        if (pbl_fs_size(&f) == (off_t)size &&
            pbl_fs_read(&f, head, head_len) == (ssize_t)head_len &&
            maps_format_check(kind, head, head_len, size) == MapsStatus_Ok) {
          pk->cur = ptr[5U + k];
          maps_format_summary(kind, head, head_len, &pk->sum);
          pk->sum.crc = crc;
        }
        (void)pbl_fs_close(&f);
      }
      if (pk->cur == NO_SLOT) {
        PBL_LOG_WRN("Stored %s unreadable: dropped", prv_name(kind));
        rewrite = true;
      }
    } else if (!have) {
      // No pointer, as after a restart in the instant of its replacement: a slot that checks
      // whole is taken
      for (uint8_t slot = 0; slot < 2U && pk->cur == NO_SLOT; slot++) {
        if (prv_verify_path(kind, slot, nullptr, nullptr, &pk->sum) == MapsStatus_Ok) {
          pk->cur = slot;
          rewrite = true;
        }
      }
    }

    for (uint8_t slot = 0; slot < 2U; slot++) {
      if (slot != pk->cur) {
        prv_unlink(kind, slot);
      }
    }
  }
  if (rewrite && prv_write_pointer() != 0) {
    PBL_LOG_ERR("Maps pointer not written");
  }
  pbl_mutex_unlock(&s_lock);

  PBL_LOG_DBG("Maps: map %lu bytes, route %lu bytes, orbits %lu bytes",
              (unsigned long)s_kinds[0].sum.size, (unsigned long)s_kinds[1].sum.size,
              (unsigned long)s_kinds[2].sum.size);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Readers

int maps_store_open(MapsKind kind, struct pbl_fs_file *file) {
  struct prv_kind *pk;
  char path[24];
  int ret;

  if (!maps_kind_valid(kind)) {
    return -EINVAL;
  }
  pk = prv_kind(kind);

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (pk->cur == NO_SLOT) {
    ret = -ENOENT;
  } else if (pk->open[pk->cur]) {
    ret = -EBUSY;
  } else {
    prv_path(path, sizeof(path), kind, pk->cur);
    ret = pbl_fs_open(file, path, PBL_FS_O_READ | PBL_FS_O_PFS_USE_PAGE_CACHE);
    if (ret >= 0) {
      pk->open[pk->cur] = true;
      pk->opener[pk->cur] = pebble_task_get_current();
      pk->handle[pk->cur] = *file;
      ret = 0;
    }
  }
  pbl_mutex_unlock(&s_lock);

  return ret;
}

// s_lock held
static void prv_closed(MapsKind kind, uint8_t slot) {
  struct prv_kind *pk = prv_kind(kind);

  pk->open[slot] = false;
  if (pk->stale[slot]) {
    pk->stale[slot] = false;
    prv_unlink(kind, slot);
  }
}

void maps_store_close(MapsKind kind, struct pbl_fs_file *file) {
  struct prv_kind *pk;
  uint8_t slot;
  size_t len;

  if (!maps_kind_valid(kind) || file->name == nullptr) {
    return;
  }
  pk = prv_kind(kind);
  len = strlen(file->name);
  slot = len > 0U && file->name[len - 1U] == '1' ? 1U : 0U;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  if (pk->open[slot]) {
    (void)pbl_fs_close(file);
    prv_closed(kind, slot);
  }
  pbl_mutex_unlock(&s_lock);
}

void maps_store_process_cleanup(PebbleTask task) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  for (uint8_t k = 0; k < MAPS_NUM_KINDS; k++) {
    for (uint8_t slot = 0; slot < 2U; slot++) {
      if (s_kinds[k].open[slot] && s_kinds[k].opener[slot] == task) {
        PBL_LOG_WRN("A %s left open by its process: closed", prv_name(prv_kind_of(k)));
        (void)pbl_fs_close(&s_kinds[k].handle[slot]);
        prv_closed(prv_kind_of(k), slot);
      }
    }
  }
  pbl_mutex_unlock(&s_lock);
}

uint32_t maps_store_generation(void) {
  return atomic_load(&s_generation);
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// The protocol's store

static uint32_t prv_fs_free(void) {
  struct pbl_fs_statvfs st;

  if (pbl_fs_statvfs("/", &st) != 0) {
    return 0U;
  }

  return (uint32_t)PBL_MIN((uint64_t)st.f_bfree * st.f_frsize, (uint64_t)UINT32_MAX);
}

// s_lock held. Room for a new file, the reserve kept, counting the file being written.
static uint32_t prv_free(void) {
  uint64_t room = prv_fs_free();

  if (s_part.active) {
    room += s_part.size;
  }

  return room > RESERVE ? (uint32_t)PBL_MIN(room - RESERVE, (uint64_t)UINT32_MAX) : 0U;
}

static void prv_info(struct maps_store_info *info) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  *info = (struct maps_store_info){
    .size = {s_kinds[0].sum.size, s_kinds[1].sum.size, s_kinds[2].sum.size},
    .crc = {s_kinds[0].sum.crc, s_kinds[1].sum.crc, s_kinds[2].sum.crc},
    .epo_end = s_kinds[2].sum.end_utc,
    .free = prv_free(),
    .map_cap = MAP_CAP,
  };
  pbl_mutex_unlock(&s_lock);
}

static void prv_abort(void) {
  if (!s_part.active) {
    return;
  }
  s_part.active = false;
  (void)pbl_fs_close(&s_part.file);
  prv_unlink(s_part.kind, s_part.slot);
  PBL_LOG_DBG("Partial %s dropped", prv_name(s_part.kind));
}

static MapsStatus prv_errno_status(int ret) {
  return ret == -ENOSPC ? MapsStatus_NoSpace : MapsStatus_Io;
}

static MapsStatus prv_begin(MapsKind kind, uint32_t size, uint32_t crc, uint32_t *offset) {
  const uint32_t max = kind == MapsKind_Map     ? MAP_CAP
                       : kind == MapsKind_Route ? MAPS_ROUTE_MAX_SIZE
                                                : MAPS_UEPO_MAX_SIZE;
  const uint32_t min = kind == MapsKind_Map     ? MAPS_UMAP_HEADER_SIZE
                       : kind == MapsKind_Route ? MAPS_URTE_HEADER_SIZE
                                                : MAPS_UEPO_HEADER_SIZE;
  struct prv_kind *pk = prv_kind(kind);
  char path[24];
  uint8_t slot;
  int ret;

  *offset = 0U;
  if (s_part.active && s_part.kind == kind && s_part.size == size && s_part.crc == crc) {
    // The same file, interrupted: on from what is stored. Rewriting bytes already there writes
    // the same bits.
    *offset = s_part.stored;
    return MapsStatus_Ok;
  }
  prv_abort();

  if (size > max) {
    return MapsStatus_TooBig;
  }
  if (size < min) {
    return MapsStatus_Format;
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  slot = pk->cur == 0U ? 1U : 0U;
  if (pk->open[slot]) {
    // A reader still has the file this slot held
    pbl_mutex_unlock(&s_lock);
    return MapsStatus_Busy;
  }
  pk->stale[slot] = false;
  prv_unlink(kind, slot);
  if (size > prv_free()) {
    pbl_mutex_unlock(&s_lock);
    return MapsStatus_NoSpace;
  }
  pbl_mutex_unlock(&s_lock);

  prv_path(path, sizeof(path), kind, slot);
  ret = pbl_fs_open(&s_part.file, path, PBL_FS_O_RDWR | PBL_FS_O_CREATE);
  if (ret < 0) {
    return prv_errno_status(ret);
  }
  ret = pbl_fs_truncate(&s_part.file, size);
  if (ret != 0) {
    (void)pbl_fs_close(&s_part.file);
    prv_unlink(kind, slot);
    PBL_LOG_WRN("No room for %lu bytes (%d)", (unsigned long)size, ret);
    return prv_errno_status(ret);
  }

  s_part.active = true;
  s_part.kind = kind;
  s_part.slot = slot;
  s_part.size = size;
  s_part.crc = crc;
  s_part.stored = 0U;
  PBL_LOG_DBG("Receiving a %s of %lu bytes into slot %u", prv_name(kind), (unsigned long)size,
              slot);

  return MapsStatus_Ok;
}

static MapsStatus prv_write(uint32_t offset, const void *data, size_t len) {
  ssize_t n;

  if (!s_part.active || offset > s_part.stored || offset + len > s_part.size) {
    return MapsStatus_Invalid;
  }
  if (pbl_fs_tell(&s_part.file) != (off_t)offset &&
      pbl_fs_seek(&s_part.file, (off_t)offset, PBL_FS_SEEK_SET) != (off_t)offset) {
    return MapsStatus_Io;
  }

  n = pbl_fs_write(&s_part.file, data, len);
  if (n != (ssize_t)len) {
    PBL_LOG_ERR("Write at %lu failed (%d)", (unsigned long)offset, (int)n);
    return n < 0 ? prv_errno_status((int)n) : MapsStatus_Io;
  }
  s_part.stored = PBL_MAX(s_part.stored, offset + (uint32_t)len);

  return MapsStatus_Ok;
}

static MapsStatus prv_commit(void) {
  struct maps_file_summary sum;
  struct prv_kind *pk;
  MapsStatus st;
  uint8_t old;
  int ret;

  if (!s_part.active || s_part.stored != s_part.size) {
    return MapsStatus_NoTransfer;
  }
  pk = prv_kind(s_part.kind);

  st = prv_verify(&s_part.file, s_part.kind, s_part.size, &s_part.crc, &sum);
  ret = pbl_fs_close(&s_part.file);
  s_part.active = false;
  if (st == MapsStatus_Ok && ret != 0) {
    st = MapsStatus_Io;
  }
  if (st != MapsStatus_Ok) {
    PBL_LOG_WRN("Received %s refused: %s", prv_name(s_part.kind), maps_status_text(st));
    prv_unlink(s_part.kind, s_part.slot);
    return st;
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  old = pk->cur;
  const struct maps_file_summary prev = pk->sum;
  pk->cur = s_part.slot;
  pk->sum = sum;
  ret = prv_write_pointer();
  if (ret != 0) {
    pk->cur = old;
    pk->sum = prev;
    pbl_mutex_unlock(&s_lock);
    prv_unlink(s_part.kind, s_part.slot);
    PBL_LOG_ERR("Maps pointer not written (%d)", ret);
    return MapsStatus_Io;
  }
  if (old != NO_SLOT) {
    if (pk->open[old]) {
      pk->stale[old] = true;
    } else {
      prv_unlink(s_part.kind, old);
    }
  }
  atomic_fetch_add(&s_generation, 1U);
  pbl_mutex_unlock(&s_lock);

  PBL_LOG_INFO("New %s: %lu bytes", prv_name(s_part.kind), (unsigned long)sum.size);

  return MapsStatus_Ok;
}

MapsStatus maps_store_remove(MapsKind kind) {
  struct prv_kind *pk;
  struct maps_file_summary prev;
  uint8_t old;
  MapsStatus st = MapsStatus_Ok;

  if (!maps_kind_valid(kind)) {
    return MapsStatus_Invalid;
  }
  pk = prv_kind(kind);

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  old = pk->cur;
  if (old != NO_SLOT) {
    prev = pk->sum;
    pk->cur = NO_SLOT;
    pk->sum = (struct maps_file_summary){0};
    if (prv_write_pointer() != 0) {
      pk->cur = old;
      pk->sum = prev;
      st = MapsStatus_Io;
    } else if (pk->open[old]) {
      pk->stale[old] = true;
    } else {
      prv_unlink(kind, old);
    }
    if (st == MapsStatus_Ok) {
      atomic_fetch_add(&s_generation, 1U);
    }
  }
  pbl_mutex_unlock(&s_lock);

  return st;
}

void maps_store_get_summary(struct maps_store_summary *summary) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  *summary = (struct maps_store_summary){
    .map = s_kinds[0].sum,
    .route = s_kinds[1].sum,
    .epo = s_kinds[2].sum,
    .used = s_kinds[0].sum.size + s_kinds[1].sum.size + s_kinds[2].sum.size,
    .map_cap = MAP_CAP,
    .free = prv_free(),
  };
  pbl_mutex_unlock(&s_lock);
}

const struct maps_store_ops maps_store_fs_ops = {
  .info = prv_info,
  .begin = prv_begin,
  .write = prv_write,
  .commit = prv_commit,
  .abort = prv_abort,
  .remove = maps_store_remove,
};
