/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The transfer protocol (docs/boards/unawatch/maps-format.md): frames parsed from each link's
// bytes, split or merged as they come, one transfer at a time across the links, DATA staged and
// written to the store in pieces, ACKs as it is stored. Single-threaded: the service's worker, or a
// test.

#include "maps_priv.h"

#include <string.h>

#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>

#define FRAME_LEN_HDR 2U
#define DATA_HDR      7U

static uint32_t prv_window(const struct maps_proto *p) {
  return p->owner != nullptr ? p->owner->window : MAPS_WINDOW_BLE;
}

static void prv_send(struct maps_link *link, uint16_t tag, uint8_t type, const uint8_t *payload,
                     size_t len) {
  uint8_t frame[FRAME_LEN_HDR + 1U + MAPS_INFO_LEN];

  if (link == nullptr || len > MAPS_INFO_LEN) {
    return;
  }
  pbl_put_le16((uint16_t)(len + 1U), frame);
  frame[2] = type;
  if (len > 0U) {
    memcpy(&frame[3], payload, len);
  }
  link->ops->send(link, tag, frame, len + 3U);
}

static void prv_send_status_off(struct maps_link *link, uint16_t tag, uint8_t type,
                                MapsStatus status, uint32_t offset) {
  uint8_t pl[5] = {(uint8_t)status};

  pbl_put_le32(offset, &pl[1]);
  prv_send(link, tag, type, pl, sizeof(pl));
}

static void prv_send_done(struct maps_link *link, uint16_t tag, MapsStatus status) {
  const uint8_t pl = (uint8_t)status;

  prv_send(link, tag, MapsFrame_Done, &pl, 1U);
}

static void prv_event(struct maps_link *link, uint16_t tag, enum maps_link_event event) {
  if (link != nullptr && link->ops->event != nullptr) {
    link->ops->event(link, tag, event);
  }
}

static bool prv_is_owner(const struct maps_proto *p, const struct maps_link *link, uint16_t tag) {
  return p->owner == link && p->owner_tag == tag;
}

static void prv_release(struct maps_proto *p) {
  struct maps_link *owner = p->owner;

  p->owner = nullptr;
  prv_event(owner, p->owner_tag, MAPS_LINK_RELEASED);
}

// The transfer ends, its file kept by the store or dropped
static void prv_end(struct maps_proto *p, enum maps_xfer_state state, MapsStatus result) {
  if (p->active && state != MAPS_XFER_DONE) {
    p->store->abort();
  }
  p->active = false;
  p->stage_len = 0U;
  p->state = state;
  p->result = result;
  prv_release(p);
}

static void prv_ack(struct maps_proto *p) {
  uint8_t pl[4];

  if (p->owner == nullptr || p->stored <= p->acked) {
    return;
  }
  p->acked = p->stored;
  pbl_put_le32(p->acked, pl);
  prv_send(p->owner, p->owner_tag, MapsFrame_Ack, pl, sizeof(pl));
}

// What is staged, to the store
static bool prv_store_stage(struct maps_proto *p) {
  MapsStatus st;

  if (!p->active || p->stage_len == 0U) {
    return true;
  }

  st = p->store->write(p->stored, p->stage, p->stage_len);
  if (st != MapsStatus_Ok) {
    struct maps_link *owner = p->owner;
    const uint16_t tag = p->owner_tag;
    const uint32_t at = p->stored;

    prv_end(p, MAPS_XFER_FAILED, st);
    prv_send_status_off(owner, tag, MapsFrame_Error, st, at);
    return false;
  }

  p->stored += p->stage_len;
  p->stage_len = 0U;
  if (p->stored - p->acked >= prv_window(p) / 2U || p->stored == p->size) {
    prv_ack(p);
  }

  return true;
}

// The header, once its bytes are in
static bool prv_check_head(struct maps_proto *p) {
  const size_t need = maps_format_head_len(p->kind, p->size);
  MapsStatus st;

  if (p->head_checked || p->received < need) {
    return true;
  }
  p->head_checked = true;

  st = maps_format_check(p->kind, p->head, need, p->size);
  if (st != MapsStatus_Ok) {
    struct maps_link *owner = p->owner;
    const uint16_t tag = p->owner_tag;

    prv_end(p, MAPS_XFER_FAILED, st);
    prv_send_status_off(owner, tag, MapsFrame_Error, st, 0U);
    return false;
  }

  return true;
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// Frames

static void prv_hello(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted) {
  struct maps_store_info info;
  uint8_t pl[MAPS_INFO_LEN] = {MAPS_PROTO_VERSION};

  p->store->info(&info);
  pl[1] = p->allowed && trusted ? MAPS_INFO_F_ALLOWED : 0U;
  pbl_put_le16(link->ops->max_data(link, tag), &pl[2]);
  pbl_put_le16(link->window, &pl[4]);
  pbl_put_le32(info.map_cap, &pl[8]);
  pbl_put_le32(info.free, &pl[12]);
  pbl_put_le32(info.size[0], &pl[16]);
  pbl_put_le32(info.crc[0], &pl[20]);
  pbl_put_le32(info.size[1], &pl[24]);
  pbl_put_le32(info.crc[1], &pl[28]);
  pbl_put_le32(info.size[2], &pl[32]);
  pbl_put_le32(info.crc[2], &pl[36]);
  pbl_put_le32(info.epo_end > 0 ? (uint32_t)info.epo_end : 0U, &pl[40]);

  prv_event(link, tag, MAPS_LINK_HELLO);
  prv_send(link, tag, MapsFrame_Info, pl, sizeof(pl));
}

static MapsStatus prv_begin_status(struct maps_proto *p, struct maps_link *link, uint16_t tag,
                                   bool trusted, MapsKind kind) {
  if (!p->allowed || !trusted) {
    return MapsStatus_NotAllowed;
  }
  if (p->active && p->owner != nullptr && !prv_is_owner(p, link, tag)) {
    return MapsStatus_Busy;
  }
  if (!maps_kind_valid(kind)) {
    return MapsStatus_Invalid;
  }

  return MapsStatus_Ok;
}

static void prv_begin(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted,
                      const uint8_t *pl, size_t len) {
  const MapsKind kind = len >= 10U ? (MapsKind)pl[0] : (MapsKind)0;
  const uint32_t size = len >= 10U ? pbl_get_le32(&pl[2]) : 0U;
  const uint32_t crc = len >= 10U ? pbl_get_le32(&pl[6]) : 0U;
  uint32_t offset = 0U;
  MapsStatus st = prv_begin_status(p, link, tag, trusted, kind);

  if (st == MapsStatus_Ok) {
    // What came of the transfer this one may carry on, stored first
    if (p->active && !prv_store_stage(p)) {
      prv_send_status_off(link, tag, MapsFrame_Ready, p->result, 0U);
      return;
    }
    st = p->store->begin(kind, size, crc, &offset);
  }
  if (st != MapsStatus_Ok) {
    // A refused BEGIN leaves the transfer of another link alone
    if (st != MapsStatus_Busy && st != MapsStatus_NotAllowed) {
      p->state = MAPS_XFER_FAILED;
      p->result = st;
      if (p->active) {
        p->active = false;
        prv_release(p);
      }
    }
    prv_send_status_off(link, tag, MapsFrame_Ready, st, 0U);
    return;
  }

  if (!prv_is_owner(p, link, tag)) {
    prv_release(p);
    p->owner = link;
    p->owner_tag = tag;
    prv_event(link, tag, MAPS_LINK_OWNER);
  }
  p->active = true;
  p->kind = kind;
  p->size = size;
  p->crc = crc;
  p->received = p->stored = p->acked = offset;
  p->stage_len = 0U;
  p->gap_pending = false;
  // A transfer carried on has had its header checked
  p->head_checked = offset > 0U;
  p->state = MAPS_XFER_RUNNING;
  p->transport = link->transport;
  p->result = MapsStatus_Ok;
  p->start_ms = p->now_ms();
  p->start_off = offset;

  prv_send_status_off(link, tag, MapsFrame_Ready, MapsStatus_Ok, offset);
}

static void prv_finish(struct maps_proto *p, struct maps_link *link, uint16_t tag) {
  MapsStatus st;

  if (!p->active) {
    prv_send_done(link, tag, MapsStatus_NoTransfer);
    return;
  }
  if (!prv_is_owner(p, link, tag)) {
    prv_send_done(link, tag, p->owner != nullptr ? MapsStatus_Busy : MapsStatus_NoTransfer);
    return;
  }
  if (!prv_store_stage(p)) {
    return;
  }
  if (p->stored != p->size) {
    // Not all here: the host carries on from the last ACK
    prv_ack(p);
    prv_send_done(link, tag, MapsStatus_Invalid);
    return;
  }

  st = p->store->commit();
  p->active = false;
  prv_end(p, st == MapsStatus_Ok ? MAPS_XFER_DONE : MAPS_XFER_FAILED, st);
  prv_send_done(link, tag, st);
}

static void prv_cancel(struct maps_proto *p, struct maps_link *link, uint16_t tag) {
  if (p->active && p->owner != nullptr && !prv_is_owner(p, link, tag)) {
    prv_send_done(link, tag, MapsStatus_Busy);
    return;
  }
  if (!p->active) {
    // Whatever the store holds of an earlier transfer goes too
    p->store->abort();
    prv_send_done(link, tag, MapsStatus_NoTransfer);
    return;
  }

  prv_end(p, MAPS_XFER_FAILED, MapsStatus_Ok);
  p->state = MAPS_XFER_IDLE;
  prv_send_done(link, tag, MapsStatus_Ok);
}

static void prv_delete(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted,
                       const uint8_t *pl, size_t len) {
  const MapsKind kind = len >= 1U ? (MapsKind)pl[0] : (MapsKind)0;
  MapsStatus st;

  if (!p->allowed || !trusted) {
    st = MapsStatus_NotAllowed;
  } else if (!maps_kind_valid(kind)) {
    st = MapsStatus_Invalid;
  } else if (p->active && p->owner != nullptr && !prv_is_owner(p, link, tag)) {
    st = MapsStatus_Busy;
  } else {
    st = p->store->remove(kind);
  }

  prv_send_done(link, tag, st);
}

static void prv_control(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted) {
  const uint8_t *pl = link->small;
  const size_t len = link->small_len;

  if (link->oversize) {
    prv_send_status_off(link, tag, MapsFrame_Error, MapsStatus_Invalid, 0U);
    return;
  }

  switch (link->type) {
    case MapsFrame_Hello:
      prv_hello(p, link, tag, trusted);
      break;
    case MapsFrame_Begin:
      prv_begin(p, link, tag, trusted, pl, len);
      break;
    case MapsFrame_End:
      prv_finish(p, link, tag);
      break;
    case MapsFrame_Cancel:
      prv_cancel(p, link, tag);
      break;
    case MapsFrame_Delete:
      prv_delete(p, link, tag, trusted, pl, len);
      break;
    default:
      prv_send_status_off(link, tag, MapsFrame_Error, MapsStatus_Invalid, 0U);
      break;
  }
}

// A DATA frame's header: whether its bytes are taken, and where they go
static void prv_data_start(struct maps_proto *p, struct maps_link *link, uint16_t tag,
                           bool trusted) {
  const uint32_t off = pbl_get_le32(&link->hdr[3]);
  MapsStatus st = MapsStatus_Ok;

  link->data_take = false;
  link->data_off = off;

  if (!p->allowed || !trusted) {
    st = MapsStatus_NotAllowed;
  } else if (!p->active || p->owner == nullptr) {
    st = MapsStatus_NoTransfer;
  } else if (!prv_is_owner(p, link, tag)) {
    st = MapsStatus_Busy;
  }
  if (st != MapsStatus_Ok) {
    prv_send_status_off(link, tag, MapsFrame_Error, st, 0U);
    return;
  }

  if (off > p->received) {
    // A gap: once per offset, as the frames after it all have one
    if (!p->gap_pending || p->gap_reported != p->received) {
      p->gap_pending = true;
      p->gap_reported = p->received;
      prv_send_status_off(link, tag, MapsFrame_Error, MapsStatus_Offset, p->received);
    }
    return;
  }

  // What the frame has of what came already is dropped
  link->data_take = true;
}

static void prv_data_bytes(struct maps_proto *p, struct maps_link *link, const uint8_t *d,
                           size_t n) {
  while (n > 0U && link->data_take && p->active) {
    size_t take;

    if (link->data_off < p->received) {
      const size_t skip = PBL_MIN(n, (size_t)(p->received - link->data_off));

      link->data_off += skip;
      d += skip;
      n -= skip;
      continue;
    }

    // Past the end of the file: dropped
    take = PBL_MIN(n, (size_t)(p->size - p->received));
    take = PBL_MIN(take, (size_t)(MAPS_STAGE_LEN - p->stage_len));
    if (take == 0U && p->received == p->size) {
      break;
    }

    if (p->received < sizeof(p->head)) {
      const size_t h = PBL_MIN(take, sizeof(p->head) - p->received);

      memcpy(&p->head[p->received], d, h);
    }
    memcpy(&p->stage[p->stage_len], d, take);
    p->stage_len += take;
    p->received += take;
    p->gap_pending = false;
    link->data_off += take;
    d += take;
    n -= take;

    if (!prv_check_head(p)) {
      return;
    }
    if (p->stage_len == MAPS_STAGE_LEN && !prv_store_stage(p)) {
      return;
    }
  }
}

static void prv_parser_reset(struct maps_link *link) {
  link->hdr_len = 0U;
  link->left = 0U;
  link->small_len = 0U;
  link->oversize = false;
  link->data_take = false;
}

void maps_proto_feed(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted,
                     bool framed, const uint8_t *data, size_t len) {
  if (framed) {
    prv_parser_reset(link);
  }
  if (len > 0U) {
    p->last_activity_ms = p->now_ms();
  }

  while (len > 0U) {
    if (link->hdr_len < 3U) {
      link->hdr[link->hdr_len++] = *data++;
      len--;
      if (link->hdr_len == 2U && pbl_get_le16(link->hdr) == 0U) {
        // Not a frame: skipped
        link->hdr_len = 0U;
      } else if (link->hdr_len == 3U) {
        link->type = link->hdr[2];
        link->left = pbl_get_le16(link->hdr) - 1U;
        link->small_len = 0U;
        link->oversize = false;
        if (link->type == MapsFrame_Data && link->left < 4U) {
          link->type = 0U;
        }
        if (link->type != MapsFrame_Data && link->left == 0U) {
          prv_control(p, link, tag, trusted);
          prv_parser_reset(link);
        }
      }
      continue;
    }

    if (link->type == MapsFrame_Data) {
      size_t n;

      if (link->hdr_len < DATA_HDR) {
        link->hdr[link->hdr_len++] = *data++;
        len--;
        link->left--;
        if (link->hdr_len == DATA_HDR) {
          prv_data_start(p, link, tag, trusted);
        }
      } else {
        n = PBL_MIN(len, (size_t)link->left);
        prv_data_bytes(p, link, data, n);
        data += n;
        len -= n;
        link->left -= n;
      }
      if (link->hdr_len == DATA_HDR && link->left == 0U) {
        prv_parser_reset(link);
      }
      continue;
    }

    // A control frame's payload, kept
    {
      const size_t n = PBL_MIN(len, (size_t)link->left);
      const size_t room = sizeof(link->small) - link->small_len;
      const size_t keep = PBL_MIN(n, room);

      memcpy(&link->small[link->small_len], data, keep);
      link->small_len += keep;
      link->oversize |= keep < n;
      data += n;
      len -= n;
      link->left -= n;
      if (link->left == 0U) {
        prv_control(p, link, tag, trusted);
        prv_parser_reset(link);
      }
    }
  }

  if (framed && link->hdr_len != 0U) {
    // A write with less than its frame
    prv_parser_reset(link);
    prv_send_status_off(link, tag, MapsFrame_Error, MapsStatus_Invalid, 0U);
  }
}

bool maps_proto_idle(struct maps_proto *p) {
  if (!p->active || p->owner == nullptr) {
    return false;
  }

  if (p->received - p->acked >= prv_window(p) / 2U || p->received == p->size) {
    maps_proto_flush(p);
    return false;
  }

  return p->stage_len > 0U || p->stored > p->acked;
}

void maps_proto_flush(struct maps_proto *p) {
  if (prv_store_stage(p)) {
    prv_ack(p);
  }
}

void maps_proto_link_closed(struct maps_proto *p, struct maps_link *link, uint16_t tag) {
  prv_parser_reset(link);
  if (!p->active || !prv_is_owner(p, link, tag)) {
    return;
  }

  // What came is kept, for the host to carry on from
  if (prv_store_stage(p)) {
    p->state = MAPS_XFER_PAUSED;
    prv_release(p);
  }
}

void maps_proto_set_allowed(struct maps_proto *p, bool allowed) {
  if (p->allowed == allowed) {
    return;
  }
  p->allowed = allowed;
  if (!allowed) {
    if (p->active) {
      prv_end(p, MAPS_XFER_FAILED, MapsStatus_NotAllowed);
    } else {
      p->store->abort();
    }
  }
  p->state = allowed ? MAPS_XFER_IDLE : p->state;
}

void maps_proto_get_status(const struct maps_proto *p, struct maps_status *s) {
  const uint64_t ms = p->now_ms() - p->start_ms;

  *s = (struct maps_status){
    .allowed = p->allowed,
    .state = p->state,
    .transport = p->transport,
    .kind = p->kind,
    .size = p->size,
    .stored = p->state == MAPS_XFER_DONE ? p->size : p->stored,
    .result = p->result,
    .last_activity_ms = p->last_activity_ms,
  };
  if (p->state == MAPS_XFER_RUNNING && ms > 0U && p->stored > p->start_off) {
    s->rate = (uint32_t)((uint64_t)(p->stored - p->start_off) * 1000U / ms);
  }
}

void maps_proto_init(struct maps_proto *p, const struct maps_store_ops *store,
                     uint64_t (*now_ms)(void)) {
  memset(p, 0, sizeof(*p));
  p->store = store;
  p->now_ms = now_ms;
}
