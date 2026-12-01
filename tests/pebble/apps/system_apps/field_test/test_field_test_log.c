/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <stdio.h>
#include <string.h>

#include <apps/system/field_test/log.h>
#include <clar.h>

static char s_out[8192];
static size_t s_out_len;
static int s_writes;
static int s_fail_at;

static int prv_write(void *ctx, const void *data, size_t len) {
  s_writes++;
  if (s_fail_at && s_writes >= s_fail_at) {
    return -EIO;
  }
  cl_assert(s_out_len + len <= sizeof(s_out));
  memcpy(&s_out[s_out_len], data, len);
  s_out_len += len;
  return 0;
}

void test_field_test_log__initialize(void) {
  s_out_len = 0;
  s_writes = 0;
  s_fail_at = 0;
  memset(s_out, 0, sizeof(s_out));
}

void test_field_test_log__cleanup(void) {
}

void test_field_test_log__lines_buffered_until_flushed(void) {
  static FtLog log;

  ft_log_init(&log, prv_write, NULL);
  ft_log_line(&log, "I,0,test,%s", "hr");
  ft_log_line(&log, "S,base,%d,%d", 1000, -42);
  cl_assert_equal_i(s_writes, 0);
  cl_assert_equal_i(ft_log_size(&log), strlen("I,0,test,hr\nS,base,1000,-42\n"));
  cl_assert_equal_i(ft_log_flush(&log), 0);
  cl_assert_equal_i(s_writes, 1);
  cl_assert_equal_s(s_out, "I,0,test,hr\nS,base,1000,-42\n");
  // Nothing more to write
  cl_assert_equal_i(ft_log_flush(&log), 0);
  cl_assert_equal_i(s_writes, 1);
}

void test_field_test_log__full_buffer_writes_out(void) {
  static FtLog log;
  char expect[8192] = "";

  ft_log_init(&log, prv_write, NULL);
  for (int i = 0; i < 200; i++) {
    char line[32];
    snprintf(line, sizeof(line), "S,x,%d,%d\n", i, i * 7);
    strcat(expect, line);
    ft_log_line(&log, "S,x,%d,%d", i, i * 7);
  }
  cl_assert(s_writes >= 2);
  ft_log_flush(&log);
  cl_assert_equal_i(s_out_len, strlen(expect));
  cl_assert_equal_s(s_out, expect);
  cl_assert_equal_i(log.written, strlen(expect));
}

void test_field_test_log__long_line_cut(void) {
  static FtLog log;
  char big[400];

  memset(big, 'a', sizeof(big) - 1);
  big[sizeof(big) - 1] = '\0';
  ft_log_init(&log, prv_write, NULL);
  ft_log_line(&log, "E,1,%s", big);
  ft_log_flush(&log);
  cl_assert_equal_i(s_out_len, FT_LOG_LINE);
  cl_assert_equal_i(s_out[s_out_len - 1], '\n');
  cl_assert_equal_i(memchr(s_out, '\n', s_out_len - 1) == NULL, 1);
}

void test_field_test_log__error_stops_writing(void) {
  static FtLog log;

  s_fail_at = 2;
  ft_log_init(&log, prv_write, NULL);
  ft_log_line(&log, "one");
  cl_assert_equal_i(ft_log_flush(&log), 0);
  ft_log_line(&log, "two");
  cl_assert_equal_i(ft_log_flush(&log), -EIO);
  ft_log_line(&log, "three");
  cl_assert_equal_i(ft_log_flush(&log), -EIO);
  cl_assert_equal_i(s_writes, 2);
  cl_assert_equal_s(s_out, "one\n");
}
