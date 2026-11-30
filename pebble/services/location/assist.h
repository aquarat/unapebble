/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <pbl/drivers/gnss.h>

/*
 * The receiver's assistance (CONFIG_SERVICE_LOCATION_ASSIST): what it asks for at a start, given
 * from the system work queue. The time from the clock; the last position, kept in a small file;
 * the orbit predictions (EPO) of the maps store, for the six hours the receiver asks them for.
 */

/** The position file. */
#define LOCATION_ASSIST_PATH "/gnss/position"
/** A position older than this is not given. */
#define LOCATION_ASSIST_MAX_AGE_S (30 * 86400)
/** The clock is not given before this (2026-01-01): it was never set. */
#define LOCATION_ASSIST_MIN_UTC 1767225600
/** A fix is kept this often at most, and when the receiver stops. */
#define LOCATION_ASSIST_SAVE_INTERVAL_S (15 * 60)

/** An epoch, from the receiver's listener. */
void location_assist_fix(const struct pbl_gnss_fix *fix);

/** A request, from the receiver's listener. */
void location_assist_request(const struct pbl_gnss_assist_request *req);

/** The receiver stopped: the last fix kept, if it was not. */
void location_assist_stopped(void);

/** The horizontal uncertainty, in metres, given for a position this old. */
uint32_t location_assist_accuracy_m(int64_t age_s);
