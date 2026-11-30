/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/services/maps.h>
#include <pbl/services/maps_service.h>

// INFO's payload
#define MAPS_INFO_LEN 44U
// Windows: Bluetooth's fits the RAM of its queue; USB and the console stream
#define MAPS_WINDOW_BLE    8192U
#define MAPS_WINDOW_STREAM 16384U
#define MAPS_STREAM_DATA   4096U
// DATA is written to the file in pieces of up to this
#define MAPS_STAGE_LEN 4096U
// A route's largest file
#define MAPS_ROUTE_MAX_SIZE (MAPS_URTE_HEADER_SIZE + 8U * MAPS_URTE_MAX_POINTS)
// What a header check needs of a file's start, at most: the map's header and level table
#define MAPS_HEAD_LEN (MAPS_UMAP_HEADER_SIZE + MAPS_UMAP_MAX_LEVELS * MAPS_UMAP_LEVEL_SIZE)

////////////////////////////////////////////////////////////////////////////////////////////////////
// Formats (format.c)

//! Bytes of a file's start a header check reads: its header (and a map's level table).
size_t maps_format_head_len(MapsKind kind, uint32_t size);

//! Check a file's header against its size: the first maps_format_head_len() bytes in @p head.
//! @return MapsStatus_Ok or MapsStatus_Format.
MapsStatus maps_format_check(MapsKind kind, const uint8_t *head, size_t len, uint32_t size);

//! The summary of a file from its head.
void maps_format_summary(MapsKind kind, const uint8_t *head, size_t len,
                         struct maps_file_summary *out);

////////////////////////////////////////////////////////////////////////////////////////////////////
// The store, as the protocol drives it

struct maps_store_info {
  uint32_t size[MAPS_NUM_KINDS];
  uint32_t crc[MAPS_NUM_KINDS];
  //! The end of the orbits' time, Unix time, 0 for none.
  int64_t epo_end;
  uint32_t free;
  uint32_t map_cap;
};

struct maps_store_ops {
  void (*info)(struct maps_store_info *info);
  //! A new file, or the one held from an interrupted transfer: @p offset says where to carry on.
  MapsStatus (*begin)(MapsKind kind, uint32_t size, uint32_t crc, uint32_t *offset);
  //! Bytes of the file at @p offset, the end of what is written or before it.
  MapsStatus (*write)(uint32_t offset, const void *data, size_t len);
  //! Read the file back, check it, make it current. The file is dropped unless Ok.
  MapsStatus (*commit)(void);
  //! Drop the file being written.
  void (*abort)(void);
  MapsStatus (*remove)(MapsKind kind);
};

//! The store on the filesystem (store.c).
extern const struct maps_store_ops maps_store_fs_ops;

void maps_store_init(void);
void maps_store_get_summary(struct maps_store_summary *summary);
MapsStatus maps_store_remove(MapsKind kind);

////////////////////////////////////////////////////////////////////////////////////////////////////
// The protocol (proto.c), one instance, driven from one thread

enum maps_link_event {
  //! A HELLO came on it.
  MAPS_LINK_HELLO,
  //! It now carries the transfer.
  MAPS_LINK_OWNER,
  //! It no longer does.
  MAPS_LINK_RELEASED,
};

struct maps_link;

struct maps_link_ops {
  //! A frame to the host at @p tag (Bluetooth's connection) of the link.
  void (*send)(struct maps_link *link, uint16_t tag, const uint8_t *frame, size_t len);
  //! Most DATA bytes a frame.
  uint16_t (*max_data)(struct maps_link *link, uint16_t tag);
  //! Optional.
  void (*event)(struct maps_link *link, uint16_t tag, enum maps_link_event event);
};

struct maps_link {
  const struct maps_link_ops *ops;
  enum maps_transport transport;
  uint16_t window;
  // The frame being parsed
  uint8_t hdr[7];
  uint8_t hdr_len;
  uint8_t type;
  uint32_t left;
  uint8_t small[16];
  uint8_t small_len;
  bool oversize;
  // DATA: the file offset of its next byte, and bytes of it to drop or to take
  bool data_take;
  uint32_t data_off;
};

struct maps_proto {
  const struct maps_store_ops *store;
  uint64_t (*now_ms)(void);
  bool allowed;
  // The transfer: active, carried by owner (none once its link dropped)
  bool active;
  struct maps_link *owner;
  uint16_t owner_tag;
  MapsKind kind;
  uint32_t size;
  uint32_t crc;
  //! Bytes received, stored, and acknowledged.
  uint32_t received;
  uint32_t stored;
  uint32_t acked;
  //! The offset of the last ERROR for a gap, so that frames after it draw no more of them.
  uint32_t gap_reported;
  bool gap_pending;
  bool head_checked;
  uint8_t head[MAPS_HEAD_LEN];
  uint32_t stage_len;
  uint8_t stage[MAPS_STAGE_LEN];
  // What the screen shows
  enum maps_xfer_state state;
  enum maps_transport transport;
  MapsStatus result;
  uint64_t start_ms;
  uint32_t start_off;
  uint64_t last_activity_ms;
};

void maps_proto_init(struct maps_proto *p, const struct maps_store_ops *store,
                     uint64_t (*now_ms)(void));

//! Bytes from a link. A link with whole frames in each write (Bluetooth) passes @p framed.
void maps_proto_feed(struct maps_proto *p, struct maps_link *link, uint16_t tag, bool trusted,
                     bool framed, const uint8_t *data, size_t len);

//! Once what came is fed: store and acknowledge what is due. True when data waits to be stored,
//! for maps_proto_flush() a little later.
bool maps_proto_idle(struct maps_proto *p);

//! Store and acknowledge what came.
void maps_proto_flush(struct maps_proto *p);

//! A link, or one of its hosts, went away: the transfer it carried is kept for it to carry on.
void maps_proto_link_closed(struct maps_proto *p, struct maps_link *link, uint16_t tag);

//! Transfers allowed or not; disallowing drops the transfer and what it stored.
void maps_proto_set_allowed(struct maps_proto *p, bool allowed);

void maps_proto_get_status(const struct maps_proto *p, struct maps_status *status);

////////////////////////////////////////////////////////////////////////////////////////////////////
// The service (service.c) and its USB function (usb.c)

//! Wake the worker. Any context, interrupts included.
void maps_service_wake(void);

#ifdef CONFIG_SERVICE_MAPS_USB
void maps_usb_init(void);
//! On the worker: what came over USB, fed, and what waits to go, sent.
void maps_usb_poll(struct maps_proto *p);
void maps_usb_set_allowed(bool allowed);
#endif
