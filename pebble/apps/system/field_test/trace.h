/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

// The PPG's raw samples and the accelerometer's with them, batch by batch, from the PAH8316
// driver's trace sink (on the system work queue) through a ring buffer to the app, which writes
// them to a file. The file is a header, then records, little-endian:
//
//   "FTPPG1\n\0"                      8 bytes
//   'B' u8, channels u8, n u16, accel u16, touch u16, t_ms u32, batch u32, dac[4] u8,
//   then channels * n int32 samples (channel by channel), accel * 3 int16 (x, y, z, mg)
//
// t_ms is the time since the test started.

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#define FT_TRACE_MAGIC     "FTPPG1\n"
#define FT_TRACE_MAGIC_LEN 8
#define FT_TRACE_RECORD    'B'
#define FT_TRACE_HEADER    20

//! Start taking the driver's batches, timed from @p t0_ms of uptime.
void ft_trace_start(uint64_t t0_ms);
void ft_trace_stop(void);
//! Take what is buffered. @return bytes copied.
size_t ft_trace_read(uint8_t *out, size_t max);
//! Batches dropped since the start because the buffer was full.
uint32_t ft_trace_dropped(void);
//! Batches taken since the start.
uint32_t ft_trace_batches(void);
