/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The fieldtest shell command: list the field test's logs, send one in base64 lines checked by a
// CRC-32, delete them. tools/una/fieldtest.py drives it.

#include "store.h"

#include <errno.h>
#include <inttypes.h>
#include <stdlib.h>
#include <string.h>

#include <pbl/crc/crc.h>
#include <pbl/shell/shell.h>
#include <pbl/util/base64.h>

#define MAX_LISTED 64
// Bytes a data line carries: 96 characters of base64, within the shell's line.
#define LINE_BYTES 72

static int prv_list(const struct pbl_shell *sh) {
  static FtListEntry s_entries[MAX_LISTED];
  const size_t n = ft_store_list(s_entries, MAX_LISTED);

  pbl_shell_print(sh, "%u files, %" PRIu32 " KiB free: name size used", (unsigned)n,
                  ft_store_free() / 1024U);
  for (size_t i = 0; i < n && i < MAX_LISTED; i++) {
    pbl_shell_print(sh, "%s %" PRIu32 " %" PRId32, s_entries[i].name, s_entries[i].size,
                    ft_store_used(s_entries[i].name));
  }
  return 0;
}

static int prv_get(const struct pbl_shell *sh, const char *name, uint32_t from, uint32_t len) {
  // Read 20 lines at a time; the shell runs on the system work queue, whose stack is small
  static uint8_t s_data[20 * LINE_BYTES];
  char b64[2 * LINE_BYTES];
  uint32_t crc = 0;
  uint32_t sent = 0;
  const int32_t used = ft_store_used(name);

  if (used < 0) {
    pbl_shell_error(sh, "no file %s (%" PRId32 ")", name, used);
    return (int)used;
  }
  // Up to what is written: the rest of a log reads erased
  const uint32_t end = (len == 0 || from + len > (uint32_t)used) ? (uint32_t)used : from + len;
  for (uint32_t off = from; off < end;) {
    const size_t want = end - off > sizeof(s_data) ? sizeof(s_data) : end - off;
    const int n = ft_store_read(name, off, s_data, want);
    if (n <= 0) {
      pbl_shell_error(sh, "read %s at %" PRIu32 " (%d)", name, off, n);
      return n < 0 ? n : -EIO;
    }
    for (int i = 0; i < n; i += LINE_BYTES) {
      const size_t k = (size_t)(n - i) > LINE_BYTES ? LINE_BYTES : (size_t)(n - i);
      pbl_base64_encode(b64, sizeof(b64), &s_data[i], k);
      pbl_shell_print(sh, "D %08" PRIx32 " %s", off + (uint32_t)i, b64);
    }
    crc = pbl_crc32(crc, s_data, (size_t)n);
    sent += (uint32_t)n;
    off += (uint32_t)n;
  }
  pbl_shell_print(sh, "E %s %" PRId32 " %08" PRIx32 " %" PRIu32 " %08" PRIx32, name, used, from,
                  sent, crc);
  return 0;
}

static int prv_cmd(const struct pbl_shell *sh, size_t argc, char **argv) {
  if (argc < 2 || strcmp(argv[1], "list") == 0) {
    return prv_list(sh);
  }
  if (strcmp(argv[1], "get") == 0 && argc >= 3) {
    const uint32_t from = argc > 3 ? (uint32_t)strtoul(argv[3], NULL, 0) : 0;
    const uint32_t len = argc > 4 ? (uint32_t)strtoul(argv[4], NULL, 0) : 0;
    return prv_get(sh, argv[2], from, len);
  }
  if (strcmp(argv[1], "rm") == 0 && argc >= 3) {
    if (ft_store_is_running()) {
      pbl_shell_error(sh, "a test is running");
      return -EBUSY;
    }
    const bool all = strcmp(argv[2], "all") == 0;
    const int ret = ft_store_delete(all ? NULL : argv[2]);
    if (ret != 0) {
      pbl_shell_error(sh, "could not delete %s (%d)", argv[2], ret);
      return ret;
    }
    pbl_shell_print(sh, "deleted %s", argv[2]);
    return 0;
  }
  pbl_shell_error(sh, "fieldtest [list|get NAME [OFFSET [LEN]]|rm NAME|rm all]");
  return -EINVAL;
}

PBL_SHELL_CMD_ARG_REGISTER(fieldtest, nullptr,
                           "Field test logs: fieldtest [list|get NAME [OFFSET [LEN]]|rm NAME|"
                           "rm all]",
                           prv_cmd, 1, 4);
