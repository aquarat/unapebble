/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "hr.h"

static uint8_t prv_bpm(uint16_t bpm) {
  return bpm > UINT8_MAX ? UINT8_MAX : (uint8_t)bpm;
}

void sport_hr_select(const SportHrInput *in, SportSample *sample) {
  const bool strap = in->strap_connected && in->strap_bpm > 0 &&
                     in->strap_age_ms <= SPORT_HR_STRAP_MAX_AGE_MS &&
                     in->strap_contact != SportStrapContact_No;

  sample->wrist_hr = prv_bpm(in->wrist_bpm);
  sample->strap_hr = strap ? prv_bpm(in->strap_bpm) : 0;

  if (sample->strap_hr) {
    sample->hr_source = SportHrSource_Strap;
    sample->hr_bpm = sample->strap_hr;
  } else if (sample->wrist_hr) {
    sample->hr_source = SportHrSource_Wrist;
    sample->hr_bpm = sample->wrist_hr;
  } else {
    sample->hr_source = SportHrSource_None;
    sample->hr_bpm = 0;
    sample->flags &= (uint16_t)~SportSampleFlag_Hr;
    return;
  }
  sample->flags |= SportSampleFlag_Hr;
}
