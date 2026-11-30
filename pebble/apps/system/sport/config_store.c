/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "config.h"

#include <errno.h>
#include <stdio.h>

#include <pbl/fs/fs.h>
#include <pbl/logging/logging.h>

void sport_config_path(char *path, uint8_t sport) {
  snprintf(path, SPORT_CONFIG_PATH_LEN, "/sportcfg.%u", sport);
}

bool sport_config_load(uint8_t sport, SportConfig *cfg) {
  char path[SPORT_CONFIG_PATH_LEN];
  struct pbl_fs_file file;
  uint8_t buf[SPORT_CONFIG_FILE_SIZE + 1];
  ssize_t n;

  sport_config_path(path, sport);
  if (pbl_fs_open(&file, path, PBL_FS_O_READ) < 0) {
    return false;
  }
  // One byte more than a file has: a longer file is not one
  n = pbl_fs_read(&file, buf, sizeof(buf));
  pbl_fs_close(&file);

  if (n < 0 || !sport_config_decode(buf, (size_t)n, sport, cfg)) {
    PBL_LOG_WRN("settings of sport %u unreadable: defaults", sport);
    return false;
  }

  return true;
}

int sport_config_save(uint8_t sport, const SportConfig *cfg) {
  char path[SPORT_CONFIG_PATH_LEN];
  struct pbl_fs_file file;
  uint8_t buf[SPORT_CONFIG_FILE_SIZE];
  int ret;

  if (!sport_config_valid(cfg) || sport_config_encode(cfg, sport, buf, sizeof(buf)) == 0) {
    return -EINVAL;
  }

  sport_config_path(path, sport);
  ret = pbl_fs_open(&file, path, PBL_FS_O_REPLACE | PBL_FS_O_CREATE);
  if (ret < 0) {
    return ret;
  }
  // Some formats have files of a fixed size, given first
  ret = pbl_fs_truncate(&file, sizeof(buf));
  if (ret == 0 && pbl_fs_write(&file, buf, sizeof(buf)) != (ssize_t)sizeof(buf)) {
    ret = -EIO;
  }
  pbl_fs_close(&file);

  return ret;
}

void sport_config_delete(uint8_t sport) {
  char path[SPORT_CONFIG_PATH_LEN];

  sport_config_path(path, sport);
  (void)pbl_fs_unlink(path);
}
