/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include "engine.h"

#include <stdbool.h>
#include <stdint.h>

//! Two heart rate sources at once, the wrist's sensor and a strap (decision 261130-110613-01):
//! both are recorded, one is shown. Pure code, for host tests.

typedef enum SportStrapContact {
  //! The strap does not say.
  SportStrapContact_Unknown,
  SportStrapContact_No,
  SportStrapContact_Yes,
} SportStrapContact;

typedef struct SportHrInput {
  //! The wrist's heart rate from the workout service, 0 for none.
  uint16_t wrist_bpm;
  //! A strap connected, and its last reading.
  bool strap_connected;
  uint16_t strap_bpm;
  SportStrapContact strap_contact;
  //! Milliseconds since the strap's reading.
  uint32_t strap_age_ms;
} SportHrInput;

//! A strap's reading older than this is none.
#define SPORT_HR_STRAP_MAX_AGE_MS 3000U

//! Fill the sample's heart rates: each source's, and the one shown, with its source and
//! SportSampleFlag_Hr. The strap's counts while connected, fresh and not reporting a lost contact;
//! the wrist's otherwise.
void sport_hr_select(const SportHrInput *in, SportSample *sample);
