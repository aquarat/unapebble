/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

// The field test's files on the filesystem: each test run's log, /ftNNN-<test>.csv, and the PPG
// trace of the heart rate tests, /ftNNN-<test>.ppg, both sized when created (files cannot grow)
// and written in order (what is not written yet reads 0xff); and the state, /ftstate: the next
// run's number, each test's last result, and a run handed to the Sport app.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FT_PREFIX      "ft"
#define FT_NAME_LEN    24
#define FT_SUMMARY_LEN 40
#define FT_NUM_TESTS   8
//! Left free for the workouts, above their own reserve.
#define FT_FREE_KEEP (2U * 1024U * 1024U)

typedef struct FtFile {
  char path[FT_NAME_LEN + 1];
  uint32_t size;
  uint32_t pos;
  bool full;
} FtFile;

//! Create a file of @p size bytes. @return 0, -ENOSPC if the filesystem would be left too full.
int ft_file_create(FtFile *f, const char *name, uint32_t size);
//! Open a file created before, to append after what is written in it.
int ft_file_reopen(FtFile *f, const char *name);
//! Append, up to the file's size. @return bytes written, or a negative errno.
int ft_file_append(FtFile *f, const void *data, size_t len);

//! A run of the Sport app the field test started, to finish when the app comes back.
typedef struct FtPending {
  uint16_t run;
  uint8_t sport;
  bool active;
  //! Workouts that existed before, by start time: the run's is the newest after them.
  uint32_t newest_before;
  uint32_t utc;
} FtPending;

typedef struct FtState {
  uint32_t magic;
  uint16_t next_run;
  uint16_t reserved;
  FtPending pending;
  char summary[FT_NUM_TESTS][FT_SUMMARY_LEN];
} FtState;

void ft_state_load(FtState *st);
void ft_state_save(const FtState *st);

typedef struct FtListEntry {
  char name[FT_NAME_LEN + 1];
  uint32_t size;
} FtListEntry;

//! The field test's files, by name. @return how many there are (may exceed @p max).
size_t ft_store_list(FtListEntry *out, size_t max);
//! How much of a log is written: up to the last byte that is not 0xff.
int32_t ft_store_used(const char *name);
//! Read part of a file. @return bytes read or a negative errno.
int ft_store_read(const char *name, uint32_t offset, void *buf, size_t len);
//! Delete one file, or with NULL all of the field test's but the state.
int ft_store_delete(const char *name);
//! Free space, bytes.
uint32_t ft_store_free(void);
//! A test is writing its files: the shell does not delete any meanwhile.
void ft_store_set_running(bool running);
bool ft_store_is_running(void);
