/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "store.h"

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <pbl/fs/fs.h>

#define STATE_PATH  "/ftstate"
#define STATE_MAGIC 0x46545331U // "FTS1"

static bool prv_is_ours(const char *name) {
  // ftNNN-...
  return strncmp(name, FT_PREFIX, 2) == 0 && name[2] >= '0' && name[2] <= '9' && name[3] >= '0' &&
         name[3] <= '9' && name[4] >= '0' && name[4] <= '9' && name[5] == '-';
}

static void prv_path(char *path, size_t len, const char *name) {
  snprintf(path, len, "/%s", name[0] == '/' ? name + 1 : name);
}

uint32_t ft_store_free(void) {
  struct pbl_fs_statvfs st;

  if (pbl_fs_statvfs("/", &st) != 0) {
    return 0;
  }
  return (uint32_t)st.f_bfree * (uint32_t)st.f_frsize;
}

int ft_file_create(FtFile *f, const char *name, uint32_t size) {
  struct pbl_fs_file file;
  int ret;

  memset(f, 0, sizeof(*f));
  prv_path(f->path, sizeof(f->path), name);
  if (ft_store_free() < size + FT_FREE_KEEP) {
    return -ENOSPC;
  }
  ret = pbl_fs_open(&file, f->path, PBL_FS_O_WRITE | PBL_FS_O_CREATE);
  if (ret < 0) {
    return ret;
  }
  ret = pbl_fs_truncate(&file, (off_t)size);
  pbl_fs_close(&file);
  if (ret != 0) {
    pbl_fs_unlink(f->path);
    return ret;
  }
  f->size = size;
  return 0;
}

int ft_file_reopen(FtFile *f, const char *name) {
  struct pbl_fs_dirent e;

  memset(f, 0, sizeof(*f));
  prv_path(f->path, sizeof(f->path), name);
  const int ret = pbl_fs_stat(f->path, &e);
  if (ret != 0) {
    return ret;
  }
  const int32_t used = ft_store_used(name);
  if (used < 0) {
    return (int)used;
  }
  f->size = (uint32_t)e.size;
  f->pos = (uint32_t)used;
  return 0;
}

int ft_file_append(FtFile *f, const void *data, size_t len) {
  struct pbl_fs_file file;
  ssize_t n = -EIO;

  if (f->size == 0) {
    return -EBADF;
  }
  if (len > f->size - f->pos) {
    len = f->size - f->pos;
    f->full = true;
  }
  if (len == 0) {
    return 0;
  }
  if (pbl_fs_open(&file, f->path, PBL_FS_O_WRITE) == 0) {
    if (pbl_fs_seek(&file, (off_t)f->pos, PBL_FS_SEEK_SET) >= 0) {
      n = pbl_fs_write(&file, data, len);
    }
    pbl_fs_close(&file);
  }
  // Written or not, that space is used: never program it twice
  f->pos += (uint32_t)len;
  return (int)n;
}

static volatile bool s_running;

void ft_store_set_running(bool running) {
  s_running = running;
}

bool ft_store_is_running(void) {
  return s_running;
}

void ft_state_load(FtState *st) {
  struct pbl_fs_file f;

  memset(st, 0, sizeof(*st));
  if (pbl_fs_open(&f, STATE_PATH, PBL_FS_O_READ) == 0) {
    if (pbl_fs_read(&f, st, sizeof(*st)) != (ssize_t)sizeof(*st) || st->magic != STATE_MAGIC) {
      memset(st, 0, sizeof(*st));
    }
    pbl_fs_close(&f);
  }
  st->magic = STATE_MAGIC;
  if (st->next_run == 0 || st->next_run > 999) {
    st->next_run = 1;
  }
  for (size_t i = 0; i < FT_NUM_TESTS; i++) {
    st->summary[i][FT_SUMMARY_LEN - 1] = '\0';
  }
}

void ft_state_save(const FtState *st) {
  struct pbl_fs_file f;

  if (pbl_fs_open(&f, STATE_PATH, PBL_FS_O_REPLACE | PBL_FS_O_CREATE) < 0) {
    return;
  }
  if (pbl_fs_truncate(&f, sizeof(*st)) == 0) {
    (void)pbl_fs_write(&f, st, sizeof(*st));
  }
  pbl_fs_close(&f);
}

size_t ft_store_list(FtListEntry *out, size_t max) {
  struct pbl_fs_dir dir;
  struct pbl_fs_dirent e;
  size_t n = 0;

  if (pbl_fs_opendir(&dir, "/") != 0) {
    return 0;
  }
  while (pbl_fs_readdir(&dir, &e) == 0 && e.name[0] != '\0') {
    const char *name = e.name[0] == '/' ? e.name + 1 : e.name;
    if (!prv_is_ours(name) || strlen(name) > FT_NAME_LEN) {
      continue;
    }
    if (n < max) {
      // Sorted by name, which is by run
      size_t i = n;
      while (i > 0 && strcmp(out[i - 1].name, name) > 0) {
        out[i] = out[i - 1];
        i--;
      }
      strcpy(out[i].name, name);
      out[i].size = (uint32_t)e.size;
    }
    n++;
  }
  pbl_fs_closedir(&dir);
  return n;
}

int ft_store_read(const char *name, uint32_t offset, void *buf, size_t len) {
  char path[FT_NAME_LEN + 2];
  struct pbl_fs_file f;
  ssize_t n = -EIO;

  prv_path(path, sizeof(path), name);
  const int ret = pbl_fs_open(&f, path, PBL_FS_O_READ);
  if (ret < 0) {
    return ret;
  }
  if (pbl_fs_seek(&f, (off_t)offset, PBL_FS_SEEK_SET) >= 0) {
    n = pbl_fs_read(&f, buf, len);
  }
  pbl_fs_close(&f);
  return (int)n;
}

int32_t ft_store_used(const char *name) {
  char path[FT_NAME_LEN + 2];
  struct pbl_fs_file f;
  uint8_t buf[256];
  int32_t used = 0;

  prv_path(path, sizeof(path), name);
  int ret = pbl_fs_open(&f, path, PBL_FS_O_READ);
  if (ret < 0) {
    return ret;
  }
  const off_t size = pbl_fs_size(&f);
  // Written from the start, erased after: the first block that is all erased, by bisection, then
  // the last byte written before it
  uint32_t lo = 0;
  uint32_t hi = (uint32_t)((size + (off_t)sizeof(buf) - 1) / (off_t)sizeof(buf));
  while (lo < hi && used >= 0) {
    const uint32_t mid = lo + (hi - lo) / 2U;
    const off_t start = (off_t)mid * (off_t)sizeof(buf);
    const size_t len =
        (size_t)(size - start > (off_t)sizeof(buf) ? (off_t)sizeof(buf) : size - start);
    bool erased = true;
    if (pbl_fs_seek(&f, start, PBL_FS_SEEK_SET) < 0 || pbl_fs_read(&f, buf, len) != (ssize_t)len) {
      used = -EIO;
      break;
    }
    for (size_t i = 0; i < len && erased; i++) {
      erased = buf[i] == 0xff;
    }
    if (erased) {
      hi = mid;
    } else {
      lo = mid + 1U;
    }
  }
  if (used == 0 && lo > 0) {
    const off_t start = (off_t)(lo - 1U) * (off_t)sizeof(buf);
    const size_t len =
        (size_t)(size - start > (off_t)sizeof(buf) ? (off_t)sizeof(buf) : size - start);
    used = (int32_t)start;
    if (pbl_fs_seek(&f, start, PBL_FS_SEEK_SET) < 0 || pbl_fs_read(&f, buf, len) != (ssize_t)len) {
      used = -EIO;
    } else {
      for (size_t i = len; i > 0; i--) {
        if (buf[i - 1] != 0xff) {
          used = (int32_t)(start + (off_t)i);
          break;
        }
      }
    }
  }
  pbl_fs_close(&f);
  return used;
}

int ft_store_delete(const char *name) {
  char path[FT_NAME_LEN + 2];

  if (name != NULL) {
    if (!prv_is_ours(name[0] == '/' ? name + 1 : name)) {
      return -EINVAL;
    }
    prv_path(path, sizeof(path), name);
    return pbl_fs_unlink(path);
  }

  // Name by name: the directory is not read while it changes
  for (;;) {
    FtListEntry e;
    if (ft_store_list(&e, 1) == 0) {
      return 0;
    }
    prv_path(path, sizeof(path), e.name);
    const int ret = pbl_fs_unlink(path);
    if (ret != 0) {
      return ret;
    }
  }
}
