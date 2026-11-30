/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/services/maps.h>

#include <kernel/pebble_tasks.h>

/**
 * @defgroup maps_service Maps transfer service
 * @ingroup maps
 * @brief The map and route store's transfers (docs/boards/unawatch/maps-format.md) over Bluetooth,
 * USB and the console, run on a worker thread of their own, and what the Maps app shows of them.
 * @{
 */

/** @brief The maps service's GATT UUIDs, 1d6a00NN-8f2b-4c49-a1b5-6f6e6d617073, least octet first.
 */
#define MAPS_BLE_UUID128(nn) \
  0x73, 0x70, 0x61, 0x6d, 0x6e, 0x6f, 0xb5, 0xa1, 0x49, 0x4c, 0x2b, 0x8f, (nn), 0x00, 0x6a, 0x1d

/** @brief The WinUSB device interface GUID of the USB function. */
#define MAPS_WINUSB_GUID "{8b4f6c2a-1d6a-4e57-9a3c-6d6170730001}"

/** @brief What a stored file is, from its header. */
struct maps_file_summary {
  /** Size in bytes, 0 for none. */
  uint32_t size;
  uint32_t crc;
  /** UTF-8, NUL terminated. */
  char name[MAPS_NAME_LEN + 1];
  /** Map: bounding box, 1e-7 degrees. */
  int32_t min_lat_e7, min_lon_e7, max_lat_e7, max_lon_e7;
  /** Map: levels. Route: points. */
  uint32_t count;
  /** Route: length in decimetres. */
  uint32_t length_dm;
  /** Orbits: the time they cover, Unix time. */
  int64_t start_utc;
  int64_t end_utc;
};

/** @brief The store: its files and its room. */
struct maps_store_summary {
  struct maps_file_summary map;
  struct maps_file_summary route;
  /** Satellite orbit predictions. */
  struct maps_file_summary epo;
  /** Bytes the files take. */
  uint32_t used;
  /** The largest map taken. */
  uint32_t map_cap;
  /** Bytes a new file may take, the reserve left free. */
  uint32_t free;
};

/** @brief The state of the transfer the Load maps screen shows. */
enum maps_xfer_state {
  /** None yet. */
  MAPS_XFER_IDLE,
  /** Data coming. */
  MAPS_XFER_RUNNING,
  /** The link dropped: the data so far is kept, for the host to carry on. */
  MAPS_XFER_PAUSED,
  /** Stored, the file now current. */
  MAPS_XFER_DONE,
  /** Refused or failed: @ref maps_status.result says why. */
  MAPS_XFER_FAILED,
};

/** @brief The transports. */
enum maps_transport {
  MAPS_TRANSPORT_NONE,
  MAPS_TRANSPORT_BLE,
  MAPS_TRANSPORT_USB,
  MAPS_TRANSPORT_CONSOLE,
};

/** @brief A snapshot of the service. */
struct maps_status {
  /** Transfers allowed: the Load maps screen is open. */
  bool allowed;
  enum maps_xfer_state state;
  enum maps_transport transport;
  MapsKind kind;
  uint32_t size;
  /** Bytes stored. */
  uint32_t stored;
  /** Bytes a second since this link began. */
  uint32_t rate;
  /** Of the last transfer that ended or was refused. */
  MapsStatus result;
  /** Uptime of the last frame from any host, in ms. */
  uint64_t last_activity_ms;
};

/** @brief Start the service and its worker, at boot. */
void maps_service_init(void);

/**
 * @brief Allow transfers, as the Load maps screen does while it is open: advertise the Bluetooth
 * service, bring the USB up while plugged in. Disallowing cancels a running transfer. Any thread.
 */
void maps_service_set_allowed(bool allowed);

/** @brief The transfer's state. Any thread; never waits for the storage. */
void maps_service_get_status(struct maps_status *status);

/** @brief What is stored. Any thread. */
void maps_service_get_summary(struct maps_store_summary *summary);

/** @brief Delete the stored map, route or orbits. Any thread but the worker. */
MapsStatus maps_service_delete(MapsKind kind);

/**
 * @brief A process ended: the map or route it left open (maps_store_open()) is closed, as a fault
 * keeps it from doing so itself.
 */
void maps_store_process_cleanup(PebbleTask task);

/** @brief A status as a short phrase, for the screen and the shell. */
const char *maps_status_text(MapsStatus status);

////////////////////////////////////////////////////////////////////////////////////////////////////
// Transports, for subsys/bluetooth/services/maps and the shell

/**
 * @brief A write to the Bluetooth service: one frame, from @p conn, @p trusted when the link is
 * encrypted and the peer bonded. On NimBLE's host thread: copied, then handled by the worker.
 */
void maps_ble_rx(uint16_t conn, bool trusted, const uint8_t *data, size_t len);

/** @brief A Bluetooth connection ended. */
void maps_ble_closed(uint16_t conn);

/** @brief Notify @p conn of a frame on the control characteristic. Defined by the GATT service. */
int pbl_bt_maps_send(uint16_t conn, const uint8_t *frame, size_t len);

/** @brief Most DATA bytes a frame on @p conn. Defined by the GATT service. */
uint16_t pbl_bt_maps_max_data(uint16_t conn);

/**
 * @brief Frames from the console, @p len bytes of a byte stream, handled before it returns; then
 * @p out is called with each frame the watch sent meanwhile or since the last call.
 * @return 0, or -ETIMEDOUT.
 */
int maps_console_rx(const uint8_t *data, size_t len,
                    void (*out)(const uint8_t *frame, size_t len, void *ctx), void *ctx);

/** @} */
