/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "log.h"

#include <stdio.h>
#include <string.h>

void ft_log_init(FtLog *log, FtLogWriteFn write, void *ctx) {
  memset(log, 0, sizeof(*log));
  log->write = write;
  log->ctx = ctx;
}

int ft_log_flush(FtLog *log) {
  if (log->len == 0 || log->error) {
    log->len = 0;
    return log->error;
  }
  const int ret = log->write(log->ctx, log->buf, log->len);
  if (ret < 0) {
    log->error = ret;
  } else {
    log->written += log->len;
  }
  log->len = 0;
  return log->error;
}

void ft_log_vline(FtLog *log, const char *fmt, va_list args) {
  char line[FT_LOG_LINE + 1];
  int n = vsnprintf(line, sizeof(line) - 1, fmt, args);

  if (n < 0) {
    return;
  }
  if ((size_t)n > sizeof(line) - 2) {
    n = (int)(sizeof(line) - 2);
  }
  line[n++] = '\n';
  if (log->len + (size_t)n > sizeof(log->buf)) {
    (void)ft_log_flush(log);
  }
  memcpy(&log->buf[log->len], line, (size_t)n);
  log->len = (uint16_t)(log->len + n);
}

void ft_log_line(FtLog *log, const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  ft_log_vline(log, fmt, args);
  va_end(args);
}

uint32_t ft_log_size(const FtLog *log) {
  return log->written + log->len;
}
