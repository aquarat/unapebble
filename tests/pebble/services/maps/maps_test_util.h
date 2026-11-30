/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Files and frames for the maps tests, and a link that keeps what the watch sends.

#pragma once

#include "maps_priv.h"

#include <errno.h>
#include <stdint.h>
#include <string.h>

#include <pbl/crc/crc.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>

#include <clar.h>

// A route of n points
[[maybe_unused]] static size_t prv_make_route(uint8_t *out, uint32_t n, const char *name) {
  const size_t size = MAPS_URTE_HEADER_SIZE + 8U * n;

  memset(out, 0, size);
  memcpy(out, MAPS_URTE_MAGIC, 4);
  pbl_put_le16(MAPS_URTE_VERSION, &out[4]);
  pbl_put_le16(MAPS_URTE_HEADER_SIZE, &out[6]);
  pbl_put_le32((uint32_t)size, &out[8]);
  pbl_put_le32(n, &out[16]);
  pbl_put_le32(12345U, &out[20]);
  strncpy((char *)&out[24], name, MAPS_NAME_LEN);
  for (uint32_t i = 0; i < n; i++) {
    pbl_put_le32(515000000U + i * 100U, &out[48U + 8U * i]);
    pbl_put_le32((uint32_t)-1000000 + i * 100U, &out[52U + 8U * i]);
  }
  pbl_put_le32(pbl_crc32(0, &out[16], size - 16U), &out[12]);

  return size;
}

// A map of one level of cols x rows tiles, each tile_len bytes, a pattern of seed
[[maybe_unused]] static size_t prv_make_map(uint8_t *out, uint16_t cols, uint16_t rows,
                                            uint32_t tile_len, uint8_t seed, const char *name) {
  const uint32_t tiles = (uint32_t)cols * rows;
  const uint32_t index = MAPS_UMAP_HEADER_SIZE + MAPS_UMAP_LEVEL_SIZE;
  const uint32_t data = index + 4U * (tiles + 1U);
  const size_t size = data + tiles * tile_len;
  uint8_t *l = &out[MAPS_UMAP_HEADER_SIZE];

  memset(out, 0, data);
  memcpy(out, MAPS_UMAP_MAGIC, 4);
  pbl_put_le16(MAPS_UMAP_VERSION, &out[4]);
  pbl_put_le16(MAPS_UMAP_HEADER_SIZE, &out[6]);
  pbl_put_le32((uint32_t)size, &out[8]);
  out[16] = 1U;
  pbl_put_le32(514000000U, &out[20]);
  pbl_put_le32((uint32_t)-2000000, &out[24]);
  pbl_put_le32(516000000U, &out[28]);
  pbl_put_le32(0U, &out[32]);
  strncpy((char *)&out[40], name, MAPS_NAME_LEN);
  l[0] = 14U;
  l[1] = 10U;
  pbl_put_le16(8000U, &l[4]);
  pbl_put_le16(5400U, &l[6]);
  pbl_put_le16(cols, &l[8]);
  pbl_put_le16(rows, &l[10]);
  pbl_put_le32(index, &l[12]);
  for (uint32_t i = 0; i <= tiles; i++) {
    pbl_put_le32(data + i * tile_len, &out[index + 4U * i]);
  }
  for (size_t i = data; i < size; i++) {
    out[i] = (uint8_t)(i * 7U + seed);
  }
  pbl_put_le32(pbl_crc32(0, &out[16], size - 16U), &out[12]);

  return size;
}

// Orbits: sets of per_set records from first_hour, satellites 1 on, each record's hour that of its
// set and its other bytes a pattern of seed
[[maybe_unused]] static size_t prv_make_epo(uint8_t *out, uint32_t first_hour, uint16_t sets,
                                            uint16_t per_set, uint8_t seed, const char *name) {
  const size_t size = MAPS_UEPO_HEADER_SIZE + (size_t)sets * per_set * MAPS_EPO_RECORD_LEN;

  memset(out, 0, MAPS_UEPO_HEADER_SIZE);
  memcpy(out, MAPS_UEPO_MAGIC, 4);
  pbl_put_le16(MAPS_UEPO_VERSION, &out[4]);
  pbl_put_le16(MAPS_UEPO_HEADER_SIZE, &out[6]);
  pbl_put_le32((uint32_t)size, &out[8]);
  pbl_put_le32(first_hour, &out[16]);
  pbl_put_le16(sets, &out[20]);
  pbl_put_le16(per_set, &out[22]);
  out[24] = 0x01U;
  pbl_put_le32(1795996800U, &out[28]);
  strncpy((char *)&out[40], name, MAPS_NAME_LEN);
  for (uint32_t i = 0; i < (uint32_t)sets * per_set; i++) {
    uint8_t *r = &out[MAPS_UEPO_HEADER_SIZE + i * MAPS_EPO_RECORD_LEN];
    const uint32_t hour = first_hour + (i / per_set) * MAPS_EPO_SET_HOURS;

    r[0] = (uint8_t)hour;
    r[1] = (uint8_t)(hour >> 8);
    r[2] = (uint8_t)(hour >> 16);
    r[3] = (uint8_t)(1U + i % per_set);
    for (size_t k = 4; k < MAPS_EPO_RECORD_LEN; k++) {
      r[k] = (uint8_t)(i * 3U + k + seed);
    }
  }
  pbl_put_le32(pbl_crc32(0, &out[16], size - 16U), &out[12]);

  return size;
}

// Frames

[[maybe_unused]] static size_t prv_frame(uint8_t *out, uint8_t type, const void *pl, size_t len) {
  pbl_put_le16((uint16_t)(len + 1U), out);
  out[2] = type;
  if (len > 0U) {
    memcpy(&out[3], pl, len);
  }
  return len + 3U;
}

[[maybe_unused]] static size_t prv_hello(uint8_t *out) {
  const uint8_t v = MAPS_PROTO_VERSION;
  return prv_frame(out, MapsFrame_Hello, &v, 1U);
}

[[maybe_unused]] static size_t prv_begin(uint8_t *out, MapsKind kind, const uint8_t *file,
                                         size_t size) {
  uint8_t pl[10] = {(uint8_t)kind, 0};

  pbl_put_le32((uint32_t)size, &pl[2]);
  pbl_put_le32(pbl_crc32(0, file, size), &pl[6]);
  return prv_frame(out, MapsFrame_Begin, pl, sizeof(pl));
}

[[maybe_unused]] static size_t prv_data(uint8_t *out, uint32_t off, const uint8_t *d, size_t n) {
  pbl_put_le16((uint16_t)(n + 5U), out);
  out[2] = MapsFrame_Data;
  pbl_put_le32(off, &out[3]);
  memcpy(&out[7], d, n);
  return n + 7U;
}

// A link that keeps the frames sent to it

#define LINK_FRAMES 512

struct test_link {
  struct maps_link link;
  uint16_t max_data;
  int num;
  uint8_t type[LINK_FRAMES];
  uint16_t tag[LINK_FRAMES];
  uint8_t pl[LINK_FRAMES][48];
  size_t len[LINK_FRAMES];
  int events[3];
};

static void prv_link_send(struct maps_link *link, uint16_t tag, const uint8_t *frame, size_t len) {
  struct test_link *t = (struct test_link *)link;

  cl_assert(len >= 3U && len - 2U == pbl_get_le16(frame));
  cl_assert(t->num < LINK_FRAMES);
  t->type[t->num] = frame[2];
  t->tag[t->num] = tag;
  t->len[t->num] = len - 3U;
  memcpy(t->pl[t->num], &frame[3], len - 3U < 48U ? len - 3U : 48U);
  t->num++;
}

static uint16_t prv_link_max_data(struct maps_link *link, uint16_t tag) {
  return ((struct test_link *)link)->max_data;
}

static void prv_link_event(struct maps_link *link, uint16_t tag, enum maps_link_event event) {
  ((struct test_link *)link)->events[event]++;
}

static const struct maps_link_ops s_test_link_ops = {
  .send = prv_link_send,
  .max_data = prv_link_max_data,
  .event = prv_link_event,
};

[[maybe_unused]] static void prv_link_init(struct test_link *t, uint16_t window,
                                           uint16_t max_data) {
  memset(t, 0, sizeof(*t));
  t->link.ops = &s_test_link_ops;
  t->link.window = window;
  t->max_data = max_data;
}

// The last frame of a type, or -1
[[maybe_unused]] static int prv_last(const struct test_link *t, uint8_t type) {
  for (int i = t->num - 1; i >= 0; i--) {
    if (t->type[i] == type) {
      return i;
    }
  }
  return -1;
}

[[maybe_unused]] static int prv_count(const struct test_link *t, uint8_t type) {
  int n = 0;

  for (int i = 0; i < t->num; i++) {
    n += t->type[i] == type;
  }
  return n;
}

// The status of the last frame of a type
[[maybe_unused]] static int prv_status(const struct test_link *t, uint8_t type) {
  const int i = prv_last(t, type);
  return i < 0 ? -1 : t->pl[i][0];
}

// The offset of the last READY or ERROR, or of the last ACK
[[maybe_unused]] static uint32_t prv_offset(const struct test_link *t, uint8_t type) {
  const int i = prv_last(t, type);

  cl_assert(i >= 0);
  return pbl_get_le32(type == MapsFrame_Ack ? t->pl[i] : &t->pl[i][1]);
}
