/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The headers of map and route files, checked against the size they come with
// (docs/boards/unawatch/maps-format.md).

#include "maps_priv.h"

#include <string.h>

#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>

const char *maps_status_text(MapsStatus status) {
  static const char *const s_text[] = {
    [MapsStatus_Ok] = "OK",
    [MapsStatus_Busy] = "Busy",
    [MapsStatus_NoSpace] = "No space",
    [MapsStatus_Invalid] = "Invalid request",
    [MapsStatus_Crc] = "CRC mismatch",
    [MapsStatus_NotAllowed] = "Not allowed",
    [MapsStatus_Io] = "Storage error",
    [MapsStatus_NoTransfer] = "No transfer",
    [MapsStatus_Offset] = "Wrong offset",
    [MapsStatus_TooBig] = "Too big",
    [MapsStatus_Format] = "Not a map or route",
  };

  return (size_t)status < sizeof(s_text) / sizeof(s_text[0]) && s_text[status] != nullptr
             ? s_text[status]
             : "Error";
}

size_t maps_format_head_len(MapsKind kind, uint32_t size) {
  const size_t want = kind == MapsKind_Map ? MAPS_HEAD_LEN : MAPS_URTE_HEADER_SIZE;

  return PBL_MIN(want, (size_t)size);
}

static MapsStatus prv_check_map(const uint8_t *h, size_t len, uint32_t size) {
  const uint8_t levels = h[16];
  const uint32_t table_end = MAPS_UMAP_HEADER_SIZE + (uint32_t)levels * MAPS_UMAP_LEVEL_SIZE;

  if (memcmp(h, MAPS_UMAP_MAGIC, 4) != 0 || pbl_get_le16(&h[4]) != MAPS_UMAP_VERSION ||
      pbl_get_le16(&h[6]) != MAPS_UMAP_HEADER_SIZE || pbl_get_le32(&h[8]) != size || levels < 1U ||
      levels > MAPS_UMAP_MAX_LEVELS || table_end > size || table_end > len) {
    return MapsStatus_Format;
  }

  for (uint8_t i = 0; i < levels; i++) {
    const uint8_t *l = &h[MAPS_UMAP_HEADER_SIZE + i * MAPS_UMAP_LEVEL_SIZE];
    const uint64_t tiles = (uint64_t)pbl_get_le16(&l[8]) * pbl_get_le16(&l[10]);
    const uint64_t index = pbl_get_le32(&l[12]);

    // The index of tiles + 1 offsets, inside the file, after the table
    if (l[0] > 28U || l[1] < 1U || l[1] > 16U || tiles == 0U || index < table_end ||
        index + (tiles + 1U) * 4U > size) {
      return MapsStatus_Format;
    }
  }

  return MapsStatus_Ok;
}

static MapsStatus prv_check_route(const uint8_t *h, size_t len, uint32_t size) {
  uint32_t points;

  if (len < MAPS_URTE_HEADER_SIZE || memcmp(h, MAPS_URTE_MAGIC, 4) != 0 ||
      pbl_get_le16(&h[4]) != MAPS_URTE_VERSION || pbl_get_le16(&h[6]) != MAPS_URTE_HEADER_SIZE ||
      pbl_get_le32(&h[8]) != size) {
    return MapsStatus_Format;
  }

  points = pbl_get_le32(&h[16]);
  if (points < 2U || points > MAPS_URTE_MAX_POINTS ||
      size != MAPS_URTE_HEADER_SIZE + points * sizeof(MapsUrtePoint)) {
    return MapsStatus_Format;
  }

  return MapsStatus_Ok;
}

MapsStatus maps_format_check(MapsKind kind, const uint8_t *head, size_t len, uint32_t size) {
  if (len < 20U) {
    return MapsStatus_Format;
  }

  switch (kind) {
    case MapsKind_Map:
      return len >= MAPS_UMAP_HEADER_SIZE ? prv_check_map(head, len, size) : MapsStatus_Format;
    case MapsKind_Route:
      return prv_check_route(head, len, size);
    default:
      return MapsStatus_Invalid;
  }
}

void maps_format_summary(MapsKind kind, const uint8_t *head, size_t len,
                         struct maps_file_summary *out) {
  *out = (struct maps_file_summary){0};
  if (maps_format_check(kind, head, len, pbl_get_le32(&head[8])) != MapsStatus_Ok) {
    return;
  }

  out->size = pbl_get_le32(&head[8]);
  if (kind == MapsKind_Map) {
    memcpy(out->name, &head[40], MAPS_NAME_LEN);
    out->count = head[16];
    out->min_lat_e7 = (int32_t)pbl_get_le32(&head[20]);
    out->min_lon_e7 = (int32_t)pbl_get_le32(&head[24]);
    out->max_lat_e7 = (int32_t)pbl_get_le32(&head[28]);
    out->max_lon_e7 = (int32_t)pbl_get_le32(&head[32]);
  } else {
    memcpy(out->name, &head[24], MAPS_NAME_LEN);
    out->count = pbl_get_le32(&head[16]);
    out->length_dm = pbl_get_le32(&head[20]);
  }
  out->name[MAPS_NAME_LEN] = '\0';
}
