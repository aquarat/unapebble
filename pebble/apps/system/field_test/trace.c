/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "trace.h"

#include <string.h>

#include <pbl/drivers/hrm/pah8316.h>
#include <pbl/kernel/time.h>

// About 25 s of the heart rate profile's batches with their accelerometer samples. Static, not the
// app's: the driver may still be in the sink as the app exits.
#define RING_SIZE 8192U

static struct {
  uint8_t buf[RING_SIZE];
  // Written by the sink only, read by the app only
  volatile uint32_t head;
  volatile uint32_t tail;
  volatile uint32_t dropped;
  volatile uint32_t batches;
  uint64_t t0_ms;
} s_ring;

static void prv_put(uint32_t *pos, const void *data, size_t len) {
  const uint8_t *p = data;

  for (size_t i = 0; i < len; i++) {
    s_ring.buf[(*pos)++ % RING_SIZE] = p[i];
  }
}

static void prv_put_u16(uint32_t *pos, uint16_t v) {
  const uint8_t b[2] = {(uint8_t)v, (uint8_t)(v >> 8)};
  prv_put(pos, b, sizeof(b));
}

static void prv_put_u32(uint32_t *pos, uint32_t v) {
  const uint8_t b[4] = {(uint8_t)v, (uint8_t)(v >> 8), (uint8_t)(v >> 16), (uint8_t)(v >> 24)};
  prv_put(pos, b, sizeof(b));
}

static void prv_sink(const PAH8316TraceBatch *b, void *context) {
  const uint8_t channels = b->channels > 4 ? 4 : b->channels;
  const size_t size = FT_TRACE_HEADER + (size_t)channels * b->n * 4U + (size_t)b->num_accel * 6U;
  const uint32_t head = s_ring.head;
  const uint32_t used = head - s_ring.tail;

  if (size > RING_SIZE - used) {
    s_ring.dropped++;
    return;
  }

  uint32_t pos = head;
  const uint8_t kind[2] = {FT_TRACE_RECORD, channels};
  prv_put(&pos, kind, sizeof(kind));
  prv_put_u16(&pos, b->n);
  prv_put_u16(&pos, b->num_accel);
  prv_put_u16(&pos, b->touch);
  prv_put_u32(&pos, (uint32_t)(pbl_uptime_ms() - s_ring.t0_ms));
  prv_put_u32(&pos, b->batch);
  prv_put(&pos, b->dac, sizeof(b->dac));
  for (uint8_t ch = 0; ch < channels; ch++) {
    for (uint16_t i = 0; i < b->n; i++) {
      prv_put_u32(&pos, (uint32_t)b->samples[ch][i]);
    }
  }
  for (uint16_t i = 0; i < b->num_accel; i++) {
    prv_put_u16(&pos, (uint16_t)b->accel[i].x);
    prv_put_u16(&pos, (uint16_t)b->accel[i].y);
    prv_put_u16(&pos, (uint16_t)b->accel[i].z);
  }
  __atomic_thread_fence(__ATOMIC_RELEASE);
  s_ring.head = pos;
  s_ring.batches++;
}

void ft_trace_start(uint64_t t0_ms) {
  pah8316_set_trace_sink(NULL, NULL);
  s_ring.t0_ms = t0_ms;
  s_ring.tail = s_ring.head;
  s_ring.dropped = 0;
  s_ring.batches = 0;
  pah8316_set_trace_sink(prv_sink, NULL);
}

void ft_trace_stop(void) {
  pah8316_set_trace_sink(NULL, NULL);
}

size_t ft_trace_read(uint8_t *out, size_t max) {
  const uint32_t head = s_ring.head;
  uint32_t tail = s_ring.tail;
  size_t n = 0;

  __atomic_thread_fence(__ATOMIC_ACQUIRE);
  while (tail != head && n < max) {
    out[n++] = s_ring.buf[tail++ % RING_SIZE];
  }
  s_ring.tail = tail;
  return n;
}

uint32_t ft_trace_dropped(void) {
  return s_ring.dropped;
}

uint32_t ft_trace_batches(void) {
  return s_ring.batches;
}
