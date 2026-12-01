/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <kernel/pebble_tasks.h>

/**
 * @defgroup services_hr_strap Heart rate straps
 * @ingroup services
 * @brief Bluetooth heart rate straps, the standard Heart Rate Service (0x180D), with the watch
 * as the central while it stays the phone's peripheral.
 *
 * Straps are paired once, from a scan, and remembered. While a task has started the service, it
 * looks for the remembered straps, connects to the first it hears, subscribes to the Heart Rate
 * Measurement (0x2A37) and keeps the last reading and the RR intervals; a strap that drops,
 * or stops advertising when taken off, is looked for again until the service is stopped.
 * The strap's heart rate is not given to Health, whose heart rate stays the wrist's.
 * Kernel-side only: system apps call it directly, there is no SDK API.
 *
 * @code{.c}
 * HrStrapReading r;
 * uint32_t cursor = hr_strap_get_rr_cursor();
 * uint16_t rr[8];
 *
 * hr_strap_start();
 * ...
 * if (hr_strap_get_reading(&r) && r.contact != HrStrapContact_No) { ... r.bpm ... }
 * size_t n = hr_strap_read_rr(&cursor, rr, 8);
 * ...
 * hr_strap_stop();
 * @endcode
 * @{
 */

/** @brief Straps remembered. */
#define HR_STRAP_MAX_REMEMBERED 4
/** @brief Devices a scan lists. */
#define HR_STRAP_MAX_FOUND 12
/** @brief Longest name kept, with its terminator. */
#define HR_STRAP_NAME_LEN 20
/** @brief RR intervals kept for clients to read. */
#define HR_STRAP_RR_HISTORY 32
/** @brief A reading older than this, in milliseconds, is stale. */
#define HR_STRAP_MAX_AGE_MS 3000U

/** @brief Sensor contact, from the measurement's flags. */
typedef enum HrStrapContact {
  /** The strap does not report it. */
  HrStrapContact_Unsupported,
  /** Reported: not in contact with the skin. */
  HrStrapContact_No,
  /** Reported: in contact. */
  HrStrapContact_Yes,
} HrStrapContact;

/** @brief Where the service stands. */
typedef enum HrStrapState {
  /** No task started it, or no strap is remembered. */
  HrStrapState_Off,
  /** Looking for a remembered strap, or connecting to one. */
  HrStrapState_Searching,
  /** Connected and subscribed. */
  HrStrapState_Connected,
} HrStrapState;

/** @brief A Bluetooth address, as NimBLE's ble_addr_t. */
typedef struct HrStrapAddr {
  uint8_t type;
  uint8_t val[6];
} HrStrapAddr;

/** @brief A strap remembered, or heard in a scan. */
typedef struct HrStrapDevice {
  HrStrapAddr addr;
  char name[HR_STRAP_NAME_LEN];
  /** Scan: the last signal strength, dBm. */
  int8_t rssi;
  /** Scan: it advertises the Heart Rate Service. */
  bool hrs;
  /** Scan: it is remembered. */
  bool remembered;
} HrStrapDevice;

/** @brief The strap's last reading. */
typedef struct HrStrapReading {
  HrStrapState state;
  /** Beats per minute, 0 for none yet. */
  uint16_t bpm;
  HrStrapContact contact;
  /** Milliseconds since the reading, as of the call. */
  uint32_t age_ms;
  /** Name of the strap connected. */
  char name[HR_STRAP_NAME_LEN];
} HrStrapReading;

/** @brief A Heart Rate Measurement, parsed. */
typedef struct HrStrapMeasurement {
  uint16_t bpm;
  HrStrapContact contact;
  /** Energy expended, kJ, if present. */
  bool has_energy;
  uint16_t energy_kj;
  /** RR intervals, 1/1024 s, those that fit. */
  uint8_t num_rr;
  uint16_t rr[9];
} HrStrapMeasurement;

/**
 * @brief Parse a Heart Rate Measurement's value.
 * @return false if it is too short for its flags.
 */
bool hr_strap_parse_measurement(const uint8_t *data, size_t len, HrStrapMeasurement *out);

/**
 * @brief Look at advertising data: whether it lists the Heart Rate Service, and its name.
 *
 * @param[out] name Set to the complete or shortened local name if there is one, else left.
 * @return true if it lists 0x180D among its 16-bit service UUIDs.
 */
bool hr_strap_parse_adv(const uint8_t *data, size_t len, char name[HR_STRAP_NAME_LEN]);

/** @brief Initialize the service: read the remembered straps. */
void hr_strap_init(void);

/**
 * @brief Start looking for, and connecting to, the remembered straps for the current task.
 * @return 0, or -ENOENT if none is remembered (the service still counts the task).
 */
int hr_strap_start(void);

/** @brief Stop the current task's use; the strap is let go once no task uses it. */
void hr_strap_stop(void);

/**
 * @brief Hold the service on, or let it go, as a task would, but for none: for tests from the
 * shell.
 */
void hr_strap_hold(bool on);

/** @brief Stop a task's use when it exits. */
void hr_strap_process_cleanup(PebbleTask task);

/**
 * @brief Get the last reading.
 * @return true if a strap is connected and has given a heart rate.
 */
bool hr_strap_get_reading(HrStrapReading *out);

/** @brief Where the RR intervals stand now: those after it are read with hr_strap_read_rr(). */
uint32_t hr_strap_get_rr_cursor(void);

/**
 * @brief Read the RR intervals after @p cursor, which moves past them.
 *
 * Intervals older than the history are lost.
 *
 * @param[out] rr Intervals, 1/1024 s.
 * @return how many were read.
 */
size_t hr_strap_read_rr(uint32_t *cursor, uint16_t *rr, size_t max);

/**
 * @brief Scan for straps, to pair one; stops the connection to a remembered strap meanwhile.
 *
 * @param active Ask advertisers for their scan response, where some straps give their name;
 * passive, the watch only listens.
 * @return 0, or a negative errno.
 */
int hr_strap_scan_start(bool active);

/** @brief Stop the scan. */
void hr_strap_scan_stop(void);

/**
 * @brief Get the devices heard, those advertising the Heart Rate Service first, then by signal.
 * @return how many there are.
 */
size_t hr_strap_scan_results(HrStrapDevice *out, size_t max);

/**
 * @brief Remember a strap.
 * @return 0, -ENOSPC when HR_STRAP_MAX_REMEMBERED are, or -EIO.
 */
int hr_strap_remember(const HrStrapDevice *device);

/** @brief Forget a strap. */
int hr_strap_forget(const HrStrapAddr *addr);

/** @brief Get the remembered straps: how many there are. */
size_t hr_strap_get_remembered(HrStrapDevice *out, size_t max);

/**
 * @brief Report a reading as if a strap gave it, for tests without one.
 *
 * The state is Connected until the reading is stale, which it is not for @p hold_ms.
 */
void hr_strap_inject(uint16_t bpm, HrStrapContact contact, const uint16_t *rr, size_t num_rr,
                     uint32_t hold_ms);

/** @} */
