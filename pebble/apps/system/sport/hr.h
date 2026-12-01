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

//! The wrist's sensor before and during the activity, from the workout service.
typedef enum SportWristStatus {
  //! Not read: heart rate off in the settings, or no sensor.
  SportWristStatus_Off,
  //! Read, no pulse (or off the wrist).
  SportWristStatus_NoPulse,
  SportWristStatus_Pulse,
} SportWristStatus;

//! What the ready screen's heart rate line shows: the source the activity would show, as
//! sport_hr_select() picks it, or else what a strap is doing.
typedef enum SportReadyHr {
  //! The strap's rate.
  SportReadyHr_Strap,
  //! The wrist's rate.
  SportReadyHr_Wrist,
  //! A strap connected, not in contact, and no pulse at the wrist.
  SportReadyHr_StrapNoContact,
  //! The wrist read, no pulse, no strap connected.
  SportReadyHr_WristNoPulse,
  //! No wrist: a strap looked for.
  SportReadyHr_StrapSearching,
  //! No wrist, no strap: how to pair one.
  SportReadyHr_StrapPair,
} SportReadyHr;

//! A second line for the strap, under one showing the wrist.
typedef enum SportReadyStrapNote {
  SportReadyStrapNote_None,
  SportReadyStrapNote_NoContact,
  SportReadyStrapNote_Searching,
  SportReadyStrapNote_Pair,
} SportReadyStrapNote;

//! The ready screen's heart rate line. strap_counts: the strap's rate is the one sport_hr_select()
//! shows; strap_searching: a strap is looked for.
SportReadyHr sport_hr_ready(bool strap_connected, bool strap_counts, bool strap_searching,
                            SportWristStatus wrist);

//! The strap's line under the wrist's, for sport_hr_ready()'s result.
SportReadyStrapNote sport_hr_ready_strap_note(SportReadyHr shown, bool strap_connected,
                                              bool strap_searching);

//! A strap's reading older than this is none.
#define SPORT_HR_STRAP_MAX_AGE_MS 3000U

//! Fill the sample's heart rates: each source's, and the one shown, with its source and
//! SportSampleFlag_Hr. The strap's counts while connected, fresh and not reporting a lost contact;
//! the wrist's otherwise.
void sport_hr_select(const SportHrInput *in, SportSample *sample);
