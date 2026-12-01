/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

// A field test's log: text lines, comma-separated, buffered and written out through a callback.
// The first field says what a line is:
//
//   I,<ms>,<key>,<value>          information: firmware, test, time, battery, ...
//   P,<ms>,<step>,<name>          a step starts
//   C,<kind>,<column>,...         the columns of the samples of a kind, once before them
//   S,<kind>,<ms>,<value>,...     a sample
//   E,<ms>,<what>,<detail>        an event
//   R,<ms>,<source>,<interval>    a beat-to-beat interval in ms, wrist or strap
//   X,<ms>,<key>,<value>          a result
//
// <ms> is the time since the test started. tools/una/fieldtest.py reads them.

#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FT_LOG_VERSION 1
#define FT_LOG_BUF     1024
#define FT_LOG_LINE    200

typedef int (*FtLogWriteFn)(void *ctx, const void *data, size_t len);

typedef struct FtLog {
  FtLogWriteFn write;
  void *ctx;
  uint32_t written;
  //! The first error a write returned; nothing is written after one.
  int error;
  uint16_t len;
  char buf[FT_LOG_BUF];
} FtLog;

void ft_log_init(FtLog *log, FtLogWriteFn write, void *ctx);
//! Add a line; "\n" is added. A line longer than FT_LOG_LINE is cut.
void ft_log_line(FtLog *log, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void ft_log_vline(FtLog *log, const char *fmt, va_list args);
//! Write out what is buffered. @return 0 or the first error.
int ft_log_flush(FtLog *log);
//! Bytes taken, written and buffered.
uint32_t ft_log_size(const FtLog *log);
