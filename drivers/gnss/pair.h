/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/drivers/gnss.h>

/*
 * The aiding commands of the Airoha receivers' PAIR protocol, as UNA's kernel sends them
 * (AirohaBase.cpp, AirohaEpoParser.cpp): the receiver asks with $PAIR010 and is answered with the
 * time (PAIR590), a reference position (PAIR600) or its orbit predictions (PAIR471, one EPO
 * record each). Commands are formatted without '$' and checksum.
 */

/** Longest aiding command: PAIR471 with 18 words. */
#define PAIR_AID_MAX_LEN 192U

/** Bytes of an EPO record. */
#define PAIR_EPO_RECORD_LEN PBL_GNSS_ORBIT_RECORD_LEN

/**
 * Read a $PAIR010 request, split into fields (fields[0] is "PAIR010").
 * @return true for a request the class carries: time, position, or orbits with a time.
 */
bool pair_parse_request(char *const *fields, int n, struct pbl_gnss_assist_request *req);

/** PAIR590: UTC time, whole seconds. @return the length, or 0 if it does not fit. */
size_t pair_format_time(char *buf, size_t len, int64_t utc_s);

/**
 * PAIR600: reference position, with its horizontal and vertical accuracy in metres.
 * @return the length, or 0 if it does not fit.
 */
size_t pair_format_position(char *buf, size_t len, int32_t lat_e7, int32_t lon_e7, int32_t alt_cm,
                            uint32_t acc_m, uint32_t acc_vert_m);

/**
 * PAIR471: one EPO record of @p system for satellite @p prn (pair_epo_sv_prn(), or 0xFE and 0xFF
 * for the Galileo and BeiDou headers), 72 bytes, as 18 little-endian words.
 * @return the length, or 0 if it does not fit or @p prn is 0.
 */
size_t pair_format_epo(char *buf, size_t len, uint8_t system, uint8_t prn, const uint8_t *record);

/** The constellation of an EPO record's satellite ID (byte 3), or -1 for none. */
int pair_epo_sv_system(uint8_t sv);

/** The PRN PAIR471 takes for an EPO record's satellite ID, within its constellation, or 0. */
uint8_t pair_epo_sv_prn(uint8_t sv);

/** The GPS hour (since 1980-01-06) an EPO record is for, its first three bytes. */
uint32_t pair_epo_record_hour(const uint8_t *record);
