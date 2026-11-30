/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/fs/fs.h>

/**
 * @defgroup maps Maps and routes
 * @ingroup services
 * @brief The map and the planned route the Sport apps draw, stored in the filesystem and loaded
 * from a browser over Bluetooth or USB.
 *
 * The file formats and the transfer protocol are specified in
 * docs/boards/unawatch/maps-format.md; tools/una/maploader writes them. Everything is
 * little-endian.
 * @{
 */

////////////////////////////////////////////////////////////////////////////////////////////////////
// Map file (UMAP)

#define MAPS_UMAP_MAGIC        "UMAP"
#define MAPS_UMAP_VERSION      1
#define MAPS_UMAP_HEADER_SIZE  64
#define MAPS_UMAP_LEVEL_SIZE   16
#define MAPS_UMAP_MAX_LEVELS   4
//! Bytes [MAPS_CRC_START, file_size) are covered by the header's CRC.
#define MAPS_CRC_START         16
#define MAPS_NAME_LEN          24

//! Map flags.
#define MAPS_UMAP_F_NAMES 0x01

//! Feature geometry, bits 5-6 of a feature's head byte.
typedef enum MapsGeom {
  MapsGeom_Point = 0,
  MapsGeom_Line = 1,
  MapsGeom_Polygon = 2,
} MapsGeom;

//! Feature classes, bits 0-4 of a feature's head byte. Within a section the features come in the
//! order they are drawn, which is by class, ascending. Never renumber.
typedef enum MapsClass {
  // Polygons
  MapsClass_Water = 1,
  MapsClass_Wood = 2,
  MapsClass_Green = 3,
  MapsClass_Ice = 4,
  MapsClass_Building = 5,
  // Lines
  MapsClass_Waterway = 8,
  MapsClass_Rail = 9,
  MapsClass_Path = 10,
  MapsClass_Track = 11,
  MapsClass_Service = 12,
  MapsClass_Minor = 13,
  MapsClass_Tertiary = 14,
  MapsClass_Secondary = 15,
  MapsClass_Primary = 16,
  MapsClass_Trunk = 17,
  MapsClass_Motorway = 18,
  MapsClass_Ferry = 19,
  // Points
  MapsClass_City = 24,
  MapsClass_Village = 25,
  MapsClass_Suburb = 26,
  MapsClass_Peak = 27,
} MapsClass;

#define MAPS_HEAD_CLASS(h) ((h) & 0x1f)
#define MAPS_HEAD_GEOM(h)  (((h) >> 5) & 0x3)
#define MAPS_HEAD_NAME     0x80
//! Longest name, in bytes.
#define MAPS_MAX_NAME 63

typedef struct __attribute__((packed)) MapsUmapHeader {
  char magic[4];
  uint16_t version;
  uint16_t header_size;
  uint32_t file_size;
  //! CRC-32/ISO-HDLC (zlib's) of bytes [MAPS_CRC_START, file_size).
  uint32_t crc32;
  uint8_t num_levels;
  uint8_t flags;
  uint16_t reserved;
  int32_t min_lat_e7;
  int32_t min_lon_e7;
  int32_t max_lat_e7;
  int32_t max_lon_e7;
  uint32_t created_utc;
  char name[MAPS_NAME_LEN];
} MapsUmapHeader;

//! One zoom level: a grid of Web Mercator tiles, most detailed level first.
typedef struct __attribute__((packed)) MapsUmapLevel {
  uint8_t zoom;
  //! Coordinates per tile side: 1 << extent_bits.
  uint8_t extent_bits;
  uint16_t reserved;
  uint16_t x0;
  uint16_t y0;
  uint16_t cols;
  uint16_t rows;
  //! cols * rows + 1 u32 offsets from the start of the file; tile i is [off[i], off[i + 1]).
  uint32_t index_offset;
} MapsUmapLevel;

_Static_assert(sizeof(MapsUmapHeader) == MAPS_UMAP_HEADER_SIZE, "UMAP header");
_Static_assert(sizeof(MapsUmapLevel) == MAPS_UMAP_LEVEL_SIZE, "UMAP level");

////////////////////////////////////////////////////////////////////////////////////////////////////
// Route file (URTE)

#define MAPS_URTE_MAGIC       "URTE"
#define MAPS_URTE_VERSION     1
#define MAPS_URTE_HEADER_SIZE 48
//! Most points a route has.
#define MAPS_URTE_MAX_POINTS 2048

typedef struct __attribute__((packed)) MapsUrteHeader {
  char magic[4];
  uint16_t version;
  uint16_t header_size;
  uint32_t file_size;
  //! CRC-32/ISO-HDLC of bytes [MAPS_CRC_START, file_size).
  uint32_t crc32;
  uint32_t num_points;
  //! Length along the points, in decimetres.
  uint32_t length_dm;
  char name[MAPS_NAME_LEN];
} MapsUrteHeader;

//! Followed by num_points of these.
typedef struct __attribute__((packed)) MapsUrtePoint {
  int32_t lat_e7;
  int32_t lon_e7;
} MapsUrtePoint;

_Static_assert(sizeof(MapsUrteHeader) == MAPS_URTE_HEADER_SIZE, "URTE header");

////////////////////////////////////////////////////////////////////////////////////////////////////
// Transfer protocol (UMTX), the same over Bluetooth, USB and the shell

#define MAPS_PROTO_VERSION 1

//! Frame: u16 length of what follows, u8 type, payload.
#define MAPS_FRAME_HDR 3

typedef enum MapsFrame {
  // Host to watch
  MapsFrame_Hello = 0x01,
  MapsFrame_Begin = 0x02,
  MapsFrame_Data = 0x03,
  MapsFrame_End = 0x04,
  MapsFrame_Cancel = 0x05,
  MapsFrame_Delete = 0x06,
  // Watch to host
  MapsFrame_Info = 0x81,
  MapsFrame_Ready = 0x82,
  MapsFrame_Ack = 0x83,
  MapsFrame_Done = 0x84,
  MapsFrame_Error = 0x85,
} MapsFrame;

typedef enum MapsKind {
  MapsKind_Map = 1,
  MapsKind_Route = 2,
} MapsKind;

typedef enum MapsStatus {
  MapsStatus_Ok = 0,
  MapsStatus_Busy = 1,
  MapsStatus_NoSpace = 2,
  MapsStatus_Invalid = 3,
  MapsStatus_Crc = 4,
  MapsStatus_NotAllowed = 5,
  MapsStatus_Io = 6,
  MapsStatus_NoTransfer = 7,
  MapsStatus_Offset = 8,
  MapsStatus_TooBig = 9,
  MapsStatus_Format = 10,
} MapsStatus;

//! INFO flags.
#define MAPS_INFO_F_ALLOWED 0x01

////////////////////////////////////////////////////////////////////////////////////////////////////
// Store

//! Open the current file of a kind for reading, with the page cache. Close it with
//! maps_store_close(); a file replaced meanwhile stays readable until then.
//! @return 0, -ENOENT without one, or a negative errno.
int maps_store_open(MapsKind kind, struct pbl_fs_file *file);

void maps_store_close(MapsKind kind, struct pbl_fs_file *file);

//! Bumped each time a map or a route is stored or deleted, for readers to open the new one.
uint32_t maps_store_generation(void);

/** @} */
