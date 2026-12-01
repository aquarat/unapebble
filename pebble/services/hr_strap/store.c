/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "store.h"

#include <errno.h>
#include <string.h>

#include <pbl/fs/fs.h>

#define MAGIC 0x31535248U // "HRS1"

typedef struct StoreFile {
  uint32_t magic;
  uint32_t count;
  HrStrapDevice devices[HR_STRAP_MAX_REMEMBERED];
} StoreFile;

size_t hr_strap_store_load(HrStrapDevice *out, size_t max) {
  struct pbl_fs_file file;
  StoreFile f = {};
  size_t n = 0;

  if (pbl_fs_open(&file, HR_STRAP_STORE_PATH, PBL_FS_O_READ) < 0) {
    return 0;
  }
  if (pbl_fs_read(&file, &f, sizeof(f)) == sizeof(f) && f.magic == MAGIC &&
      f.count <= HR_STRAP_MAX_REMEMBERED) {
    for (n = 0; n < f.count && n < max; n++) {
      out[n] = f.devices[n];
      out[n].name[HR_STRAP_NAME_LEN - 1] = '\0';
    }
  }
  pbl_fs_close(&file);

  return n;
}

int hr_strap_store_save(const HrStrapDevice *devices, size_t count) {
  struct pbl_fs_file file;
  StoreFile f = {.magic = MAGIC};
  int ret;

  if (count > HR_STRAP_MAX_REMEMBERED) {
    return -EINVAL;
  }
  f.count = (uint32_t)count;
  memcpy(f.devices, devices, count * sizeof(devices[0]));

  ret = pbl_fs_open(&file, HR_STRAP_STORE_PATH, PBL_FS_O_REPLACE | PBL_FS_O_CREATE);
  if (ret < 0) {
    return ret;
  }
  // Some formats have files of a fixed size, given first
  ret = pbl_fs_truncate(&file, sizeof(f));
  if (ret == 0 && pbl_fs_write(&file, &f, sizeof(f)) != sizeof(f)) {
    ret = -EIO;
  }
  pbl_fs_close(&file);

  return ret;
}
