/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The field tests: their steps, the rows they log each second and their results.

#include "../sport/journal.h"
#include "../sport/store.h"
#include "../sport/strap_ui.h"
#include "ft.h"

#include <errno.h>
#include <inttypes.h>
#include <math.h>
#include <stdio.h>
#include <string.h>

#include <pbl/board.h>
#include <pbl/drivers/gauge.h>
#include <pbl/drivers/gnss.h>
#include <pbl/drivers/hrm/pah8316.h>
#include <pbl/drivers/mag.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/idle.h>
#include <pbl/kernel/time.h>
#include <pbl/services/activity/activity.h>
#include <pbl/services/bluetooth/link.h>
#include <pbl/services/ecompass.h>
#include <pbl/services/hr_strap.h>
#include <pbl/services/location.h>
#include <pbl/util/size.h>
#include <pbl/util/trig.h>

#ifdef CONFIG_GNSS_AG3335
#include <pbl/drivers/gnss/ag3335.h>
#endif
#ifdef CONFIG_DEV_USB
#include <pbl/services/dev_usb.h>
#endif

#include <applib/app_malloc.h>
#include <applib/ui/ui.h>

#define SETTLE_S        20
#define MAX_PHASES      10
#define MAX_IDLE_STATES 4
#define WORKOUTS_MAX    64

static const char *const s_strap_states[] = {"off", "searching", "connected"};

static const char *prv_strap_state(int state) {
  return state >= 0 && state < (int)PBL_ARRAY_SIZE(s_strap_states) ? s_strap_states[state] : "?";
}

static void prv_x10(char *buf, size_t len, int32_t v) {
  const int32_t a = v < 0 ? -v : v;
  ft_fmt(buf, len, "%s%" PRId32 ".%" PRId32, v < 0 ? "-" : "", a / 10, a % 10);
}

// A restart of the running receiver, PAIR005 warm or PAIR006 cold: it may refuse while it starts
// or configures, so the command is sent again for up to 5 s
static void prv_gnss_restart(FtRun *r, const char *cmd) {
#ifdef CONFIG_GNSS_AG3335
  char reply[48];
  int ret = -EBUSY;
  int tries = 0;

  while (ret != 0 && tries++ < 15) {
    if (tries > 1) {
      pbl_sleep_ms(200);
    }
    ret = pbl_gnss_ag3335_command(GNSS, cmd, reply, sizeof(reply));
  }
  ft_event(r, "restart", "%s,%d,%d", cmd, ret, tries);
#else
  ft_event(r, "restart", "%s,unsupported", cmd);
#endif
}

static bool prv_pair_button(FtRun *r, ButtonId button) {
  if (button != BUTTON_ID_UP) {
    return false;
  }
  ft_event(r, "pair", "opened");
  sport_strap_ui_push(GColorOrange);
  return true;
}

// The strap and the wrist on one line, for the steps that set them up
static void prv_live_hr(FtRun *r, char *buf, size_t len) {
  int state;
  int contact;
  uint8_t q;
  const uint16_t strap = ft_strap_bpm(r, &state, &contact);
  const uint8_t wrist = ft_wrist_bpm(r, &q);
  PAH8316Status st;

  pah8316_get_status(&st);
  ft_fmt(buf, len, "Strap %s %u%s\nWrist %u q%u, touch %u", prv_strap_state(state), strap,
         contact == HrStrapContact_No ? " no contact" : "", wrist, q, st.touch);
}

// --- 1. Wrist heart rate against the strap, at rest -------------------------------------------

enum {
  HrStep_Setup,
  HrStep_Rest,
  HrStep_Off,
  HrStep_On
};

typedef struct HrState {
  FtDiff rest;
  FtDiff on;
  uint32_t rest_s;
  uint32_t rest_wrist_s;
  uint32_t on_first_ms;
  FtSeries touch_on, touch_off, var_on, var_off;
  uint16_t touch_on_v[256], touch_off_v[32], var_on_v[256], var_off_v[32];
} HrState;

static const FtStep s_hr_steps[] = {
  {"setup",
   "Strap on, electrodes wet. Watch snug, a finger above the wrist bone. UP: pair a strap. SELECT: start.",
   0, FtStepKind_Info},
  {"rest", "Sit still, arm resting. Breathe normally.", 180, FtStepKind_Timed},
  {"off", "Take the watch off. Hold it in the air, sensor facing away from you.", 20,
   FtStepKind_Timed},
  {"on", "Put the watch back on, snug. Sit still.", 40, FtStepKind_Timed},
};

static void prv_hr_begin(FtRun *r) {
  HrState *s = r->state;

  ft_series_init(&s->touch_on, s->touch_on_v, PBL_ARRAY_SIZE(s->touch_on_v));
  ft_series_init(&s->touch_off, s->touch_off_v, PBL_ARRAY_SIZE(s->touch_off_v));
  ft_series_init(&s->var_on, s->var_on_v, PBL_ARRAY_SIZE(s->var_on_v));
  ft_series_init(&s->var_off, s->var_off_v, PBL_ARRAY_SIZE(s->var_off_v));
  ft_logf(r,
          "C,hr,ms,step,wrist_bpm,wrist_q,strap_bpm,strap_contact,touch,var_ppm,est_bpm,"
          "est_q,motion,dac");
  ft_wrist_start(r, HRMFeature_BPM);
  ft_strap_start(r);
}

static void prv_hr_step(FtRun *r) {
  if (r->step == HrStep_Rest) {
    ft_trace_begin(r);
  }
}

static bool prv_hr_tick(FtRun *r) {
  HrState *s = r->state;
  int state;
  int contact;
  uint8_t q;
  const uint16_t strap = ft_strap_bpm(r, &state, &contact);
  const uint16_t strap_ok = contact == HrStrapContact_No ? 0 : strap;
  const uint8_t wrist = ft_wrist_bpm(r, &q);
  PAH8316Status st;
  char mad[12];

  pah8316_get_status(&st);
  ft_logf(r, "S,hr,%" PRIu32 ",%u,%u,%u,%u,%d,%u,%" PRIu32 ",%u,%u,%u,%u", ft_ms(r), r->step, wrist,
          q, strap, contact, st.touch, st.variation_ppm, st.hr.bpm, st.hr.quality, st.hr.motion,
          st.dac[0]);

  // The first seconds of a step are the change: left out of the touch and variation figures
  const bool settled = ft_step_ms(r) >= 5000U;
  switch (r->step) {
    case HrStep_Rest:
      s->rest_s++;
      s->rest_wrist_s += wrist ? 1 : 0;
      (void)ft_diff_add(&s->rest, wrist, strap_ok);
      if (settled) {
        ft_series_add(&s->touch_on, st.touch);
        ft_series_add(&s->var_on, (uint16_t)PBL_MIN(st.variation_ppm, UINT16_MAX));
      }
      break;
    case HrStep_Off:
      if (settled) {
        ft_series_add(&s->touch_off, st.touch);
        ft_series_add(&s->var_off, (uint16_t)PBL_MIN(st.variation_ppm, UINT16_MAX));
      }
      break;
    case HrStep_On:
      (void)ft_diff_add(&s->on, wrist, strap_ok);
      if (wrist && s->on_first_ms == 0) {
        s->on_first_ms = ft_step_ms(r);
        ft_event(r, "wrist_back", "%" PRIu32, s->on_first_ms);
      }
      break;
    default:
      break;
  }

  if (r->step == HrStep_Setup) {
    prv_live_hr(r, r->live, sizeof(r->live));
  } else {
    prv_x10(mad, sizeof(mad), (int32_t)ft_diff_mad_x10(&s->rest));
    ft_fmt(r->live, sizeof(r->live), "Wrist %u q%u  Strap %u\nMAD %s, touch %u\nvar %" PRIu32,
           wrist, q, strap_ok, mad, st.touch, st.variation_ppm);
  }
  return false;
}

static void prv_hr_finish(FtRun *r) {
  HrState *s = r->state;
  const uint32_t cover = s->rest_s ? s->rest_wrist_s * 100U / s->rest_s : 0;
  char mad[12];
  char bias[12];

  ft_result(r, "rest_pairs", "%" PRIu32, s->rest.n);
  ft_result(r, "rest_mad_x10", "%" PRIu32, ft_diff_mad_x10(&s->rest));
  ft_result(r, "rest_bias_x10", "%" PRId32, ft_diff_bias_x10(&s->rest));
  ft_result(r, "rest_wrist_cover_pct", "%" PRIu32, cover);
  ft_result(r, "on_pairs", "%" PRIu32, s->on.n);
  ft_result(r, "on_mad_x10", "%" PRIu32, ft_diff_mad_x10(&s->on));
  ft_result(r, "wrist_back_ms", "%" PRIu32, s->on_first_ms);
  ft_result(r, "touch_on_median", "%u", ft_series_median(&s->touch_on));
  ft_result(r, "touch_on_min", "%u", ft_series_min(&s->touch_on));
  ft_result(r, "touch_off_median", "%u", ft_series_median(&s->touch_off));
  ft_result(r, "touch_off_max", "%u", ft_series_max(&s->touch_off));
  ft_result(r, "var_on_median", "%u", ft_series_median(&s->var_on));
  ft_result(r, "var_on_min", "%u", ft_series_min(&s->var_on));
  ft_result(r, "var_off_median", "%u", ft_series_median(&s->var_off));
  ft_result(r, "var_off_max", "%u", ft_series_max(&s->var_off));

  prv_x10(mad, sizeof(mad), (int32_t)ft_diff_mad_x10(&s->rest));
  prv_x10(bias, sizeof(bias), ft_diff_bias_x10(&s->rest));
  ft_fmt(r->result, sizeof(r->result),
         "Rest: MAD %s bpm, bias %s, %" PRIu32 " pairs, wrist %" PRIu32
         "%%.\nTouch on %u, off %u.\nVariation on %u, off %u ppm.",
         mad, bias, s->rest.n, cover, ft_series_median(&s->touch_on),
         ft_series_median(&s->touch_off), ft_series_median(&s->var_on),
         ft_series_median(&s->var_off));
  ft_fmt(r->summary, sizeof(r->summary), "MAD %s bpm, wrist %" PRIu32 "%%", mad, cover);
}

static const FtTest s_test_hr = {
  .slug = "hr",
  .title = "HR vs strap",
  .about = "4 min, strap, sitting",
  .steps = s_hr_steps,
  .num_steps = PBL_ARRAY_SIZE(s_hr_steps),
  .log_size = 64 * 1024,
  .trace_size = 160 * 1024,
  .begin = prv_hr_begin,
  .step = prv_hr_step,
  .tick = prv_hr_tick,
  .button = prv_pair_button,
  .finish = prv_hr_finish,
};

// --- 2. HRV at rest -----------------------------------------------------------------------------

enum {
  HrvStep_Setup,
  HrvStep_Still
};

typedef struct HrvState {
  FtHrv wrist;
  FtHrv strap;
  FtDiff hr;
} HrvState;

static const FtStep s_hrv_steps[] = {
  {"setup",
   "Lie on your back, strap on, watch snug. UP: pair a strap. SELECT, then lie still for 5 minutes.",
   0, FtStepKind_Info},
  {"still", "Lie still, breathe normally. The watch buzzes at the end.", 300, FtStepKind_Timed},
};

static void prv_hrv_begin(FtRun *r) {
  HrvState *s = r->state;

  ft_hrv_init(&s->wrist);
  ft_hrv_init(&s->strap);
  ft_logf(r, "C,hrv,ms,step,wrist_bpm,wrist_q,strap_bpm,touch,var_ppm,wrist_ppis,strap_rrs");
  ft_wrist_start(r, HRMFeature_BPM | HRMFeature_HRV);
  ft_strap_start(r);
}

static void prv_hrv_step(FtRun *r) {
  HrvState *s = r->state;

  if (r->step == HrvStep_Still) {
    ft_hrv_init(&s->wrist);
    ft_hrv_init(&s->strap);
    ft_trace_begin(r);
  }
}

static void prv_hrv_ppi(FtRun *r, uint16_t ms, uint8_t confidence) {
  HrvState *s = r->state;

  if (r->step == HrvStep_Still) {
    (void)ft_hrv_add(&s->wrist, ms);
  }
}

static void prv_hrv_rr(FtRun *r, uint16_t ms) {
  HrvState *s = r->state;

  if (r->step == HrvStep_Still) {
    (void)ft_hrv_add(&s->strap, ms);
  }
}

static bool prv_hrv_tick(FtRun *r) {
  HrvState *s = r->state;
  int state;
  int contact;
  uint8_t q;
  const uint16_t strap = ft_strap_bpm(r, &state, &contact);
  const uint8_t wrist = ft_wrist_bpm(r, &q);
  PAH8316Status st;
  FtHrvStats ws;
  FtHrvStats ss;

  pah8316_get_status(&st);
  ft_logf(r, "S,hrv,%" PRIu32 ",%u,%u,%u,%u,%u,%" PRIu32 ",%u,%u", ft_ms(r), r->step, wrist, q,
          strap, st.touch, st.variation_ppm, s->wrist.n, s->strap.n);
  if (r->step == HrvStep_Still) {
    (void)ft_diff_add(&s->hr, wrist, strap);
    ft_hrv_stats(&s->wrist, &ws);
    ft_hrv_stats(&s->strap, &ss);
    ft_fmt(r->live, sizeof(r->live), "RMSSD wrist %u, strap %u\nbeats %u / %u\nHR %u / %u",
           ws.rmssd_ms, ss.rmssd_ms, ws.intervals, ss.intervals, wrist, strap);
  } else {
    prv_live_hr(r, r->live, sizeof(r->live));
  }
  return false;
}

static void prv_hrv_log_stats(FtRun *r, const char *who, const FtHrvStats *st) {
  char key[24];

  ft_fmt(key, sizeof(key), "%s_intervals", who);
  ft_result(r, key, "%u", st->intervals);
  ft_fmt(key, sizeof(key), "%s_mean_ms", who);
  ft_result(r, key, "%u", st->mean_ms);
  ft_fmt(key, sizeof(key), "%s_sdnn_ms", who);
  ft_result(r, key, "%u", st->sdnn_ms);
  ft_fmt(key, sizeof(key), "%s_rmssd_ms", who);
  ft_result(r, key, "%u", st->rmssd_ms);
  ft_fmt(key, sizeof(key), "%s_rejected_pct", who);
  ft_result(r, key, "%u", st->rejected_pct);
}

static void prv_hrv_finish(FtRun *r) {
  HrvState *s = r->state;
  FtHrvStats ws;
  FtHrvStats ss;
  PPGHrvStats ds;
  char mad[12];

  ft_hrv_stats(&s->wrist, &ws);
  ft_hrv_stats(&s->strap, &ss);
  const bool enough = pah8316_get_hrv_stats(&ds);
  prv_hrv_log_stats(r, "wrist", &ws);
  prv_hrv_log_stats(r, "strap", &ss);
  ft_result(r, "driver_intervals", "%u", ds.intervals);
  ft_result(r, "driver_sdnn_ms", "%u", ds.sdnn_ms);
  ft_result(r, "driver_rmssd_ms", "%u", ds.rmssd_ms);
  ft_result(r, "driver_rejected_pct", "%u", ds.rejected_pct);
  ft_result(r, "driver_quality", "%u", ds.quality);
  ft_result(r, "driver_enough", "%u", enough ? 1 : 0);
  ft_result(r, "hr_mad_x10", "%" PRIu32, ft_diff_mad_x10(&s->hr));

  prv_x10(mad, sizeof(mad), (int32_t)ft_diff_mad_x10(&s->hr));
  ft_fmt(r->result, sizeof(r->result),
         "RMSSD wrist %u, strap %u ms.\nSDNN wrist %u, strap %u ms.\nBeats %u / %u, wrist "
         "rejected %u%%.\nHR MAD %s bpm.",
         ws.rmssd_ms, ss.rmssd_ms, ws.sdnn_ms, ss.sdnn_ms, ws.intervals, ss.intervals,
         ws.rejected_pct, mad);
  ft_fmt(r->summary, sizeof(r->summary), "RMSSD %u vs %u ms", ws.rmssd_ms, ss.rmssd_ms);
}

static const FtTest s_test_hrv = {
  .slug = "hrv",
  .title = "HRV at rest",
  .about = "6 min, strap, lying down",
  .steps = s_hrv_steps,
  .num_steps = PBL_ARRAY_SIZE(s_hrv_steps),
  .log_size = 96 * 1024,
  .trace_size = 160 * 1024,
  .begin = prv_hrv_begin,
  .step = prv_hrv_step,
  .tick = prv_hrv_tick,
  .button = prv_pair_button,
  .ppi = prv_hrv_ppi,
  .rr = prv_hrv_rr,
  .finish = prv_hrv_finish,
};

// --- 3. The strap's link ------------------------------------------------------------------------

enum {
  LinkStep_Setup,
  LinkStep_ContactOff,
  LinkStep_ContactOn,
  LinkStep_PodOff,
  LinkStep_PodOn,
  LinkStep_Phone,
};

typedef struct LinkState {
  int last_state;
  int last_contact;
  uint32_t contact_no_s;
  uint32_t contact_yes_s;
  uint32_t contact_steps_s[2];
  uint32_t drop_ms;
  uint32_t reconnect_ms;
  uint32_t phone_s;
  uint32_t phone_connected_s;
  uint32_t phone_readings0;
  uint32_t phone_notifications0;
  uint32_t phone_readings;
  uint32_t phone_notifications;
  uint32_t drops;
} LinkState;

static const FtStep s_link_steps[] = {
  {"setup", "Wear the strap. UP: pair it. SELECT when its heart rate shows.", 0, FtStepKind_Info},
  {"contact_off", "Pull the strap's electrodes away from your skin and hold them off.", 30,
   FtStepKind_Timed},
  {"contact_on", "Put the strap back against your skin.", 30, FtStepKind_Timed},
  {"pod_off", "Unclip the pod from the strap and leave it off.", 120, FtStepKind_Timed},
  {"pod_on", "Clip the pod back on and wear the strap. Waiting for it to come back.", 180,
   FtStepKind_Until},
  {"phone",
   "Keep the phone near. If Gadgetbridge is connected, send yourself a notification or two.", 120,
   FtStepKind_Timed},
};

static void prv_link_begin(FtRun *r) {
  LinkState *s = r->state;

  s->last_state = -1;
  s->last_contact = -1;
  ft_logf(r, "C,link,ms,step,strap_state,strap_bpm,contact,readings,phone,notifications");
  ft_strap_start(r);
}

static void prv_link_step(FtRun *r) {
  LinkState *s = r->state;

  if (r->step == LinkStep_Phone) {
    s->phone_readings0 = r->s.strap_readings;
    s->phone_notifications0 = r->s.notifications;
  }
}

static bool prv_link_tick(FtRun *r) {
  LinkState *s = r->state;
  int state;
  int contact;
  const uint16_t bpm = ft_strap_bpm(r, &state, &contact);
  const bool phone = bt_link_is_connected();
  bool until = false;

  ft_logf(r, "S,link,%" PRIu32 ",%u,%d,%u,%d,%" PRIu32 ",%u,%" PRIu32, ft_ms(r), r->step, state,
          bpm, contact, r->s.strap_readings, phone ? 1 : 0, r->s.notifications);
  if (state != s->last_state) {
    ft_event(r, "strap_state", "%s", prv_strap_state(state));
    if (s->last_state == HrStrapState_Connected) {
      s->drops++;
      if (r->step == LinkStep_PodOff && s->drop_ms == 0) {
        s->drop_ms = ft_step_ms(r);
      }
    }
    s->last_state = state;
  }
  if (contact != s->last_contact) {
    ft_event(r, "contact", "%d", contact);
    s->last_contact = contact;
  }

  switch (r->step) {
    case LinkStep_ContactOff:
      s->contact_no_s += contact == HrStrapContact_No ? 1 : 0;
      s->contact_steps_s[0]++;
      break;
    case LinkStep_ContactOn:
      s->contact_yes_s += (bpm && contact != HrStrapContact_No) ? 1 : 0;
      s->contact_steps_s[1]++;
      break;
    case LinkStep_PodOn:
      if (state == HrStrapState_Connected && bpm) {
        s->reconnect_ms = ft_step_ms(r);
        ft_event(r, "reconnected", "%" PRIu32, s->reconnect_ms);
        until = true;
      }
      break;
    case LinkStep_Phone:
      s->phone_s++;
      s->phone_connected_s += phone ? 1 : 0;
      s->phone_readings = r->s.strap_readings - s->phone_readings0;
      s->phone_notifications = r->s.notifications - s->phone_notifications0;
      break;
    default:
      break;
  }

  ft_fmt(r->live, sizeof(r->live), "Strap %s %u\ncontact %s, readings %" PRIu32 "\nphone %s",
         prv_strap_state(state), bpm,
         contact == HrStrapContact_No    ? "no"
         : contact == HrStrapContact_Yes ? "yes"
                                         : "n/a",
         r->s.strap_readings, phone ? "connected" : "not connected");
  return until;
}

static void prv_link_finish(FtRun *r) {
  LinkState *s = r->state;

  ft_result(r, "contact_off_no_s", "%" PRIu32, s->contact_no_s);
  ft_result(r, "contact_off_s", "%" PRIu32, s->contact_steps_s[0]);
  ft_result(r, "contact_on_yes_s", "%" PRIu32, s->contact_yes_s);
  ft_result(r, "contact_on_s", "%" PRIu32, s->contact_steps_s[1]);
  ft_result(r, "drop_ms", "%" PRIu32, s->drop_ms);
  ft_result(r, "reconnect_ms", "%" PRIu32, s->reconnect_ms);
  ft_result(r, "drops", "%" PRIu32, s->drops);
  ft_result(r, "phone_s", "%" PRIu32, s->phone_s);
  ft_result(r, "phone_connected_s", "%" PRIu32, s->phone_connected_s);
  ft_result(r, "phone_strap_readings", "%" PRIu32, s->phone_readings);
  ft_result(r, "phone_notifications", "%" PRIu32, s->phone_notifications);

  ft_fmt(r->result, sizeof(r->result),
         "Contact off seen %" PRIu32 "/%" PRIu32 " s.\nDropped after %" PRIu32
         " s, back after %" PRIu32 " s.\nPhone %" PRIu32 "/%" PRIu32 " s, %" PRIu32
         " readings, %" PRIu32 " notifications.",
         s->contact_no_s, s->contact_steps_s[0], s->drop_ms / 1000U, s->reconnect_ms / 1000U,
         s->phone_connected_s, s->phone_s, s->phone_readings, s->phone_notifications);
  ft_fmt(r->summary, sizeof(r->summary), "back in %" PRIu32 " s, %" PRIu32 " drops",
         s->reconnect_ms / 1000U, s->drops);
}

static const FtTest s_test_link = {
  .slug = "link",
  .title = "Strap link",
  .about = "8 min, strap, phone",
  .steps = s_link_steps,
  .num_steps = PBL_ARRAY_SIZE(s_link_steps),
  .log_size = 64 * 1024,
  .begin = prv_link_begin,
  .step = prv_link_step,
  .tick = prv_link_tick,
  .button = prv_pair_button,
  .finish = prv_link_finish,
};

// --- 4. Power -----------------------------------------------------------------------------------

enum {
  PowerStep_Setup,
  PowerStep_Idle,
  PowerStep_StrapWait,
  PowerStep_Strap,
  PowerStep_Wrist,
  PowerStep_Both,
  PowerStep_GnssGo,
  PowerStep_GnssSearch,
  PowerStep_GnssWait,
  PowerStep_GnssFix,
};

typedef struct PowerPhase {
  int64_t cur_sum;
  int64_t avg_sum;
  uint32_t n;
  bool started;
  struct pbl_gauge_reading first;
  struct pbl_gauge_reading last;
  uint64_t first_ms;
  uint64_t last_ms;
  uint64_t idle_us[MAX_IDLE_STATES];
  uint64_t idle_last_us[MAX_IDLE_STATES];
} PowerPhase;

typedef struct PowerState {
  PowerPhase phase;
  bool measuring;
  char summary[120];
  int32_t idle_ua;
} PowerState;

static const FtStep s_power_steps[] = {
  {"setup",
   "Unplugged, the watch still on a table, the strap off. UP: pair a strap. SELECT: start.", 0,
   FtStepKind_Info},
  {"idle", "Idle: leave the watch alone. The screen updates every 15 s.", 180, FtStepKind_Timed},
  {"strap_wait", "Put the strap on: waiting for it to connect.", 120, FtStepKind_Until},
  {"strap", "Strap connected: leave the watch on the table.", 180, FtStepKind_Timed},
  {"wrist", "Wrist heart rate: wear the watch snug. The strap may stay on.", 180, FtStepKind_Timed},
  {"both", "Both: wear the watch and the strap.", 180, FtStepKind_Timed},
  {"gnss_go", "GNSS next: go outdoors under open sky, then SELECT. BACK twice stops here.", 0,
   FtStepKind_Info},
  {"gnss_search", "GNSS searching, from a cold start. Stand still.", 120, FtStepKind_Timed},
  {"gnss_wait", "Waiting for a fix. Stand still.", 600, FtStepKind_Until},
  {"gnss_fix", "GNSS with a fix: stand still.", 180, FtStepKind_Timed},
};

static bool prv_power_measures(uint8_t step) {
  return step == PowerStep_Idle || step == PowerStep_Strap || step == PowerStep_Wrist ||
         step == PowerStep_Both || step == PowerStep_GnssSearch || step == PowerStep_GnssFix;
}

static void prv_power_close(FtRun *r, uint8_t step) {
  PowerState *s = r->state;
  PowerPhase *p = &s->phase;
  const char *name = s_power_steps[step].name;
  char key[32];

  if (!s->measuring) {
    return;
  }
  s->measuring = false;
  if (p->n == 0) {
    ft_event(r, "phase_empty", "%s", name);
    return;
  }
  const int32_t cur = (int32_t)(p->cur_sum / p->n);
  const int32_t avg = (int32_t)(p->avg_sum / p->n);
  ft_fmt(key, sizeof(key), "%s_cur_ua", name);
  ft_result(r, key, "%" PRId32, cur);
  ft_fmt(key, sizeof(key), "%s_avg_ua", name);
  ft_result(r, key, "%" PRId32, avg);
  ft_fmt(key, sizeof(key), "%s_n", name);
  ft_result(r, key, "%" PRIu32, p->n);

  // The coulomb counter, as power measure takes it, if the gauge did not reset meanwhile
  const uint32_t dt_ms = (uint32_t)(p->last_ms - p->first_ms);
  if (p->first.resets == p->last.resets && dt_ms > 10000U && p->first.counter_uah) {
    const int64_t counts = (int16_t)(uint16_t)(p->first.counter - p->last.counter);
    const int64_t ua = counts * p->first.counter_uah * 3600LL * 1000LL / dt_ms;
    ft_fmt(key, sizeof(key), "%s_coulomb_ua", name);
    ft_result(r, key, "%" PRId32, (int32_t)ua);
  }
  for (size_t i = 0; i < pbl_soc_num_idle_states && i < MAX_IDLE_STATES; i++) {
    const uint64_t us = p->idle_last_us[i] - p->idle_us[i];
    ft_fmt(key, sizeof(key), "%s_idle%u_pct", name, (unsigned)i);
    ft_result(r, key, "%" PRIu32, dt_ms ? (uint32_t)(us / 10U / dt_ms) : 0);
  }
  if (step == PowerStep_Idle) {
    s->idle_ua = cur;
  }
  const size_t len = strlen(s->summary);
  char ma[12];
  prv_x10(ma, sizeof(ma), cur / 100);
  ft_fmt(&s->summary[len], sizeof(s->summary) - len, "%s%s %s", len ? ", " : "", name, ma);
}

static void prv_power_begin(FtRun *r) {
  ft_logf(r, "C,power,ms,step,cur_ua,avg_ua,counter,resets,fix");
  for (size_t i = 0; i < pbl_soc_num_idle_states && i < MAX_IDLE_STATES; i++) {
    ft_logf(r, "I,0,idle%u,%s", (unsigned)i, pbl_soc_idle_states[i].name);
  }
}

static void prv_power_step(FtRun *r) {
  PowerState *s = r->state;

  prv_power_close(r, (uint8_t)(r->step - 1));
  r->quiet_s = prv_power_measures(r->step) ? 15 : 0;
  switch (r->step) {
    case PowerStep_Idle:
      ft_strap_stop(r);
      ft_wrist_stop(r);
      break;
    case PowerStep_StrapWait:
      ft_strap_start(r);
      break;
    case PowerStep_Wrist:
      ft_strap_stop(r);
      ft_wrist_start(r, HRMFeature_BPM);
      break;
    case PowerStep_Both:
      ft_strap_start(r);
      ft_wrist_start(r, HRMFeature_BPM);
      break;
    case PowerStep_GnssGo:
      ft_strap_stop(r);
      ft_wrist_stop(r);
      break;
    case PowerStep_GnssSearch:
      if (ft_gnss_start(r) == 0) {
        prv_gnss_restart(r, "PAIR006");
      }
      break;
    default:
      break;
  }
  if (prv_power_measures(r->step)) {
    s->measuring = true;
    s->phase = (PowerPhase){0};
  }
}

static bool prv_power_tick(FtRun *r) {
  PowerState *s = r->state;
  PowerPhase *p = &s->phase;
  struct pbl_gauge_reading g = {0};
  const bool ok = pbl_gauge_read(GAUGE, &g) == 0;
  const LocationStatus loc = r->s.gnss ? location_service_get_status() : LocationStatus_Off;
  const bool fix = loc == LocationStatus_Fix;
  int state;
  bool until = false;

  ft_logf(r, "S,power,%" PRIu32 ",%u,%" PRId32 ",%" PRId32 ",%u,%u,%u", ft_ms(r), r->step,
          g.current_ua, g.avg_current_ua, g.counter, g.resets, fix ? 1 : 0);

  (void)ft_strap_bpm(r, &state, NULL);
  if (r->step == PowerStep_StrapWait) {
    until = state == HrStrapState_Connected;
  } else if (r->step == PowerStep_GnssWait) {
    until = fix;
  }

  // From SETTLE_S into the phase; the search counts only without a fix
  const bool counts = s->measuring && ok && ft_step_ms(r) >= SETTLE_S * 1000U &&
                      !(r->step == PowerStep_GnssSearch && fix);
  if (counts) {
    if (!p->started) {
      p->started = true;
      p->first = g;
      p->first_ms = pbl_uptime_ms();
      for (size_t i = 0; i < pbl_soc_num_idle_states && i < MAX_IDLE_STATES; i++) {
        p->idle_us[i] = pbl_idle_residency_us((pbl_idle_state_id_t)i);
      }
    }
    p->cur_sum += g.current_ua;
    p->avg_sum += g.avg_current_ua;
    p->n++;
    p->last = g;
    p->last_ms = pbl_uptime_ms();
    for (size_t i = 0; i < pbl_soc_num_idle_states && i < MAX_IDLE_STATES; i++) {
      p->idle_last_us[i] = pbl_idle_residency_us((pbl_idle_state_id_t)i);
    }
  }

  const int32_t mean = p->n ? (int32_t)(p->cur_sum / p->n) : 0;
  ft_fmt(r->live, sizeof(r->live),
         "now %" PRId32 ".%02" PRId32 " mA\nmean %" PRId32 ".%02" PRId32 " mA (%" PRIu32
         " s)\nstrap %s%s",
         g.current_ua / 1000, (g.current_ua < 0 ? -g.current_ua : g.current_ua) % 1000 / 10,
         mean / 1000, (mean < 0 ? -mean : mean) % 1000 / 10, p->n, prv_strap_state(state),
         r->s.gnss ? (fix ? ", fix" : ", no fix") : "");
  return until;
}

static void prv_power_finish(FtRun *r) {
  PowerState *s = r->state;

  prv_power_close(r, r->step);
  ft_fmt(r->result, sizeof(r->result), "Mean current, mA:\n%s%s",
         s->summary[0] ? s->summary : "none",
#ifdef CONFIG_DEV_USB
         dev_usb_follows_vbus() ? "" : "\nUSB stayed on: not representative."
#else
         ""
#endif
  );
  ft_fmt(r->summary, sizeof(r->summary), "idle %" PRId32 " uA", s->idle_ua);
}

static const FtTest s_test_power = {
  .slug = "power",
  .title = "Power",
  .about = "13 min + GNSS 10 min, strap",
  .steps = s_power_steps,
  .num_steps = PBL_ARRAY_SIZE(s_power_steps),
  .log_size = 256 * 1024,
  .begin = prv_power_begin,
  .step = prv_power_step,
  .tick = prv_power_tick,
  .button = prv_pair_button,
  .finish = prv_power_finish,
};

// --- 5. GNSS ------------------------------------------------------------------------------------

enum {
  GnssStep_Setup,
  GnssStep_First,
  GnssStep_Hold,
  GnssStep_Cold,
  GnssStep_Warm,
  GnssStep_Walk,
};

typedef struct GnssState {
  uint64_t search_t0_ms;
  bool lost;
  int32_t ttff_ms[3];
  bool place_logged;
  // Positions in the hold, about the first
  int32_t lat0;
  int32_t lon0;
  float sum_x, sum_y, sum_xx, sum_yy;
  uint32_t n;
  FtSeries sats, hdop;
  uint16_t sats_v[200], hdop_v[200];
  struct pbl_gnss_fix last;
  bool have_last;
} GnssState;

static const FtStep s_gnss_steps[] = {
  {"setup", "Go outdoors, under open sky, away from buildings. SELECT: start the GNSS.", 0,
   FtStepKind_Info},
  {"first", "Searching. Stand still.", 900, FtStepKind_Until},
  {"hold", "Fix: stand still for 3 minutes.", 180, FtStepKind_Timed},
  {"cold", "Cold start: searching again. Stand still.", 600, FtStepKind_Until},
  {"warm", "Warm start: searching again. Stand still.", 300, FtStepKind_Until},
  {"walk", "Walk around for 2 minutes.", 120, FtStepKind_Timed},
};

static void prv_gnss_begin(FtRun *r) {
  GnssState *s = r->state;

  ft_series_init(&s->sats, s->sats_v, PBL_ARRAY_SIZE(s->sats_v));
  ft_series_init(&s->hdop, s->hdop_v, PBL_ARRAY_SIZE(s->hdop_v));
  ft_logf(r,
          "C,gnss,ms,step,quality,sats_used,sats_in_view,hdop_x10,h_acc_dm,lat_e7,lon_e7,"
          "alt_cm,speed_mm_s,utc_s");
  s->ttff_ms[0] = s->ttff_ms[1] = s->ttff_ms[2] = -1;
}

static void prv_gnss_step(FtRun *r) {
  GnssState *s = r->state;

  s->search_t0_ms = pbl_uptime_ms();
  s->lost = false;
  switch (r->step) {
    case GnssStep_First:
      (void)ft_gnss_start(r);
      s->lost = true;
      break;
    case GnssStep_Cold:
      prv_gnss_restart(r, "PAIR006");
      break;
    case GnssStep_Warm:
      prv_gnss_restart(r, "PAIR005");
      break;
    default:
      break;
  }
}

static const float M_PER_E7 = 0.0111319f;

static bool prv_gnss_tick(FtRun *r) {
  GnssState *s = r->state;
  struct pbl_gnss_fix fixes[4];
  const size_t n = r->s.gnss ? location_service_read(&r->s.gnss_cursor, fixes, 4) : 0;
  bool until = false;
  bool fix_now = false;

  for (size_t i = 0; i < n; i++) {
    const struct pbl_gnss_fix *f = &fixes[i];
    ft_logf(r,
            "S,gnss,%" PRIu32 ",%u,%u,%u,%u,%u,%u,%" PRId32 ",%" PRId32 ",%" PRId32 ",%" PRIu32
            ",%" PRIu32,
            ft_ms(r), r->step, f->quality, f->sats_used, f->sats_in_view, f->hdop_x10, f->h_acc_dm,
            f->lat_e7, f->lon_e7, f->alt_cm, f->speed_mm_s, (uint32_t)(f->utc_ms / 1000U));
    s->last = *f;
    s->have_last = true;
    fix_now = f->quality != PBL_GNSS_FIX_NONE;
    if (!fix_now) {
      s->lost = true;
    }
  }
  if (n == 0 && r->s.gnss && location_service_get_status() != LocationStatus_Fix) {
    s->lost = true;
  }

  const uint32_t searching_ms = (uint32_t)(pbl_uptime_ms() - s->search_t0_ms);
  const int which = r->step == GnssStep_First  ? 0
                    : r->step == GnssStep_Cold ? 1
                    : r->step == GnssStep_Warm ? 2
                                               : -1;
  if (which >= 0 && fix_now && s->lost) {
    s->ttff_ms[which] = (int32_t)searching_ms;
    ft_event(r, "ttff", "%s,%" PRIu32, s_gnss_steps[r->step].name, searching_ms);
    until = true;
  } else if (which > 0 && !s->lost && searching_ms > 20000U) {
    // The receiver kept its fix through the restart
    ft_event(r, "restart_not_seen", "%s", s_gnss_steps[r->step].name);
    until = true;
  }

  if (fix_now && !s->place_logged) {
    s->place_logged = true;
    ft_result(r, "place", "%" PRId32 ",%" PRId32, s->last.lat_e7, s->last.lon_e7);
    ft_result(r, "fix_utc", "%" PRIu32, (uint32_t)(s->last.utc_ms / 1000U));
  }
  if (r->step == GnssStep_Hold && fix_now) {
    if (s->n == 0) {
      s->lat0 = s->last.lat_e7;
      s->lon0 = s->last.lon_e7;
    }
    const float y = (float)(s->last.lat_e7 - s->lat0) * M_PER_E7;
    const float x = (float)(s->last.lon_e7 - s->lon0) * M_PER_E7 *
                    cosf((float)s->lat0 * 1e-7f * 3.14159265f / 180.0f);
    s->sum_x += x;
    s->sum_y += y;
    s->sum_xx += x * x;
    s->sum_yy += y * y;
    s->n++;
    ft_series_add(&s->sats, s->last.sats_used);
    ft_series_add(&s->hdop, s->last.hdop_x10);
  }

  if (r->step == GnssStep_Setup) {
    ft_fmt(r->live, sizeof(r->live), "GNSS off");
  } else if (s->have_last) {
    ft_fmt(r->live, sizeof(r->live), "%s, %u of %u sats\nHDOP %u.%u, %" PRIu32 " s",
           s->last.quality != PBL_GNSS_FIX_NONE ? "Fix" : "No fix", s->last.sats_used,
           s->last.sats_in_view, s->last.hdop_x10 / 10U, s->last.hdop_x10 % 10U,
           searching_ms / 1000U);
  } else {
    ft_fmt(r->live, sizeof(r->live), "Starting, %" PRIu32 " s", searching_ms / 1000U);
  }
  return until;
}

static void prv_gnss_finish(FtRun *r) {
  GnssState *s = r->state;
  int32_t spread_x10 = -1;

  if (s->n > 1) {
    const float mx = s->sum_x / (float)s->n;
    const float my = s->sum_y / (float)s->n;
    const float var = s->sum_xx / (float)s->n - mx * mx + s->sum_yy / (float)s->n - my * my;
    spread_x10 = (int32_t)(sqrtf(var > 0 ? var : 0) * 10.0f + 0.5f);
  }
  ft_result(r, "ttff_first_ms", "%" PRId32, s->ttff_ms[0]);
  ft_result(r, "ttff_cold_ms", "%" PRId32, s->ttff_ms[1]);
  ft_result(r, "ttff_warm_ms", "%" PRId32, s->ttff_ms[2]);
  ft_result(r, "hold_fixes", "%" PRIu32, s->n);
  ft_result(r, "hold_sats_median", "%u", ft_series_median(&s->sats));
  ft_result(r, "hold_hdop_median_x10", "%u", ft_series_median(&s->hdop));
  ft_result(r, "hold_spread_m_x10", "%" PRId32, spread_x10);

  char t[3][8];
  char spread[12];
  for (int i = 0; i < 3; i++) {
    if (s->ttff_ms[i] < 0) {
      ft_fmt(t[i], sizeof(t[i]), "-");
    } else {
      ft_fmt(t[i], sizeof(t[i]), "%" PRId32, s->ttff_ms[i] / 1000);
    }
  }
  if (spread_x10 < 0) {
    ft_fmt(spread, sizeof(spread), "-");
  } else {
    prv_x10(spread, sizeof(spread), spread_x10);
  }
  ft_fmt(r->result, sizeof(r->result),
         "TTFF, s: first %s, cold %s, warm %s.\nHold: %u sats, HDOP %u.%u, spread %s m.", t[0],
         t[1], t[2], ft_series_median(&s->sats), ft_series_median(&s->hdop) / 10U,
         ft_series_median(&s->hdop) % 10U, spread);
  ft_fmt(r->summary, sizeof(r->summary), "TTFF %s/%s/%s s", t[0], t[1], t[2]);
}

static const FtTest s_test_gnss = {
  .slug = "gnss",
  .title = "GNSS",
  .about = "10-30 min, outdoors",
  .steps = s_gnss_steps,
  .num_steps = PBL_ARRAY_SIZE(s_gnss_steps),
  .log_size = 256 * 1024,
  .begin = prv_gnss_begin,
  .step = prv_gnss_step,
  .tick = prv_gnss_tick,
  .finish = prv_gnss_finish,
};

// --- 6. A run or a walk in the Sport app ---------------------------------------------------------

enum {
  RunStep_Setup,
  RunStep_Launch,
  RunStep_Distance
};

typedef struct RunState {
  uint8_t sport;
  bool found;
  uint32_t workout;
  uint32_t distance_cm;
  uint32_t timer_s;
  uint32_t samples;
  uint32_t wrist;
  uint32_t strap;
  FtDiff diff;
} RunState;

static const FtStep s_run_steps[] = {
  // arg: the step the run comes back to, from the Sport app
  {"setup",
   "Strap on, watch snug. Next, the Sport app opens: record the route, Save, then open Field test again. UP/DOWN: Run or Walk. SELECT: open it.",
   0, FtStepKind_Info, RunStep_Distance},
  {"launch", "Opening the Sport app...", 0, FtStepKind_Info},
  {"known_m", "The route's length, if known; 0 if not. UP/DOWN: 10 m, held: 100 m.", 0,
   FtStepKind_Number},
};

static bool prv_run_button(FtRun *r, ButtonId button) {
  RunState *s = r->state;

  if (r->step != RunStep_Setup) {
    return false;
  }
  s->sport = s->sport ? 0 : 1;
  ft_fmt(r->live, sizeof(r->live), "%s", s->sport ? "Walk" : "Run");
  return true;
}

// The run's workout: the newest that started after the field test handed over
static void prv_run_analyse(FtRun *r) {
  RunState *s = r->state;
  const FtPending *p = &ft_state()->pending;
  SportStoreEntry *entries = app_malloc(WORKOUTS_MAX * sizeof(*entries));
  SportJournalReader *rd = app_malloc(sizeof(*rd));
  SportJournalRecord rec;

  if (entries == NULL || rd == NULL) {
    app_free(entries);
    app_free(rd);
    ft_event(r, "analysis", "no memory");
    return;
  }
  const size_t n = PBL_MIN(sport_store_list(entries, WORKOUTS_MAX), (size_t)WORKOUTS_MAX);
  for (size_t i = 0; i < n; i++) {
    if (entries[i].start_utc + 5U >= p->newest_before && entries[i].start_utc >= s->workout) {
      s->workout = entries[i].start_utc;
      s->found = true;
      s->distance_cm = entries[i].closed ? entries[i].summary.distance_cm : 0;
      s->timer_s = entries[i].closed ? entries[i].summary.timer_s : 0;
    }
  }
  if (s->found && sport_journal_reader_open(rd, s->workout) == 0) {
    while (sport_journal_reader_next(rd, &rec) == 1) {
      if (rec.type != SportJournalType_Sample) {
        continue;
      }
      s->samples++;
      s->wrist += rec.wrist_hr ? 1 : 0;
      s->strap += rec.strap_hr ? 1 : 0;
      (void)ft_diff_add(&s->diff, rec.wrist_hr, rec.strap_hr);
      if (rec.sample.distance_cm > s->distance_cm) {
        s->distance_cm = rec.sample.distance_cm;
      }
    }
    sport_journal_reader_close(rd);
  }
  app_free(entries);
  app_free(rd);

  ft_result(r, "workout", "%08" PRIx32, s->found ? s->workout : 0);
  ft_result(r, "sport", "%s", p->sport ? "walk" : "run");
  ft_result(r, "samples", "%" PRIu32, s->samples);
  ft_result(r, "wrist_samples", "%" PRIu32, s->wrist);
  ft_result(r, "strap_samples", "%" PRIu32, s->strap);
  ft_result(r, "mad_x10", "%" PRIu32, ft_diff_mad_x10(&s->diff));
  ft_result(r, "bias_x10", "%" PRId32, ft_diff_bias_x10(&s->diff));
  ft_result(r, "distance_m", "%" PRIu32, s->distance_cm / 100U);
  ft_result(r, "timer_s", "%" PRIu32, s->timer_s);
}

static void prv_run_step(FtRun *r) {
  RunState *s = r->state;

  switch (r->step) {
    case RunStep_Setup:
      ft_fmt(r->live, sizeof(r->live), "Run");
      break;
    case RunStep_Launch:
      ft_launch_sport(r, s->sport);
      break;
    case RunStep_Distance:
      prv_run_analyse(r);
      ft_set_number(r, 0, 0, 100000, 10, "m");
      break;
    default:
      break;
  }
}

static bool prv_run_tick(FtRun *r) {
  RunState *s = r->state;

  if (r->step == RunStep_Setup) {
    ft_fmt(r->live, sizeof(r->live), "%s", s->sport ? "Walk" : "Run");
  }
  return false;
}

static void prv_run_number(FtRun *r, int32_t value) {
  RunState *s = r->state;
  const uint32_t pct_wrist = s->samples ? s->wrist * 100U / s->samples : 0;
  const uint32_t pct_strap = s->samples ? s->strap * 100U / s->samples : 0;
  const int32_t err = value > 0 ? ft_error_pct_x10((int32_t)(s->distance_cm / 100U), value) : 0;
  char e[12];
  char mad[12];

  ft_result(r, "known_m", "%" PRId32, value);
  ft_result(r, "distance_err_pct_x10", "%" PRId32, err);
  ft_result(r, "wrist_pct", "%" PRIu32, pct_wrist);
  ft_result(r, "strap_pct", "%" PRIu32, pct_strap);
  ft_result(r, "wrist_hr_unplugged", "%u", s->wrist > 0 ? 1 : 0);

  prv_x10(e, sizeof(e), err);
  prv_x10(mad, sizeof(mad), (int32_t)ft_diff_mad_x10(&s->diff));
  if (!s->found) {
    ft_fmt(r->result, sizeof(r->result), "No workout found after the hand-over.");
    ft_fmt(r->summary, sizeof(r->summary), "no workout");
    return;
  }
  ft_fmt(r->result, sizeof(r->result),
         "%" PRIu32 " m%s%s%s.\nWrist HR %" PRIu32 "%%, strap %" PRIu32 "%% of %" PRIu32
         " s.\nMAD %s bpm.",
         s->distance_cm / 100U, value > 0 ? ", error " : "", value > 0 ? e : "",
         value > 0 ? "%" : "", pct_wrist, pct_strap, s->samples, mad);
  ft_fmt(r->summary, sizeof(r->summary), "wrist %" PRIu32 "%%, dist %s%%", pct_wrist,
         value > 0 ? e : "?");
}

static const FtTest s_test_run = {
  .slug = "run",
  .title = "Run or walk",
  .about = "any length, strap, outdoors",
  .steps = s_run_steps,
  .num_steps = PBL_ARRAY_SIZE(s_run_steps),
  .log_size = 32 * 1024,
  .step = prv_run_step,
  .tick = prv_run_tick,
  .button = prv_run_button,
  .number = prv_run_number,
};

// --- 7. Steps and cadence -----------------------------------------------------------------------

enum {
  StepsStep_Setup,
  StepsStep_Walk,
  StepsStep_Settle,
  StepsStep_Counted
};

typedef struct StepsState {
  bool ok;
  int32_t start;
  int32_t end;
  uint64_t walk_t0_ms;
  uint32_t walk_ms;
} StepsState;

static const FtStep s_steps_steps[] = {
  {"setup", "Stand still, arms by your sides. SELECT, then walk, counting 100 steps.", 0,
   FtStepKind_Info},
  {"walk", "Walk and count. SELECT at 100 steps.", 600, FtStepKind_Until},
  {"settle", "Stand still.", 15, FtStepKind_Timed},
  {"counted", "Steps you counted?", 0, FtStepKind_Number},
};

static bool prv_steps_now(int32_t *steps) {
  return activity_get_metric(ActivityMetricStepCount, 1, steps);
}

static void prv_steps_begin(FtRun *r) {
  ft_logf(r, "C,steps,ms,step,steps");
}

static void prv_steps_step(FtRun *r) {
  StepsState *s = r->state;
  int32_t v = 0;

  switch (r->step) {
    case StepsStep_Walk:
      s->ok = prv_steps_now(&v);
      s->start = v;
      s->walk_t0_ms = pbl_uptime_ms();
      if (!s->ok) {
        ft_event(r, "activity", "unavailable");
      }
      break;
    case StepsStep_Settle:
      s->walk_ms = (uint32_t)(pbl_uptime_ms() - s->walk_t0_ms);
      break;
    case StepsStep_Counted:
      (void)prv_steps_now(&v);
      s->end = v;
      ft_set_number(r, 100, 0, 1000, 1, "steps");
      break;
    default:
      break;
  }
}

static bool prv_steps_tick(FtRun *r) {
  StepsState *s = r->state;
  int32_t v = 0;
  const bool ok = prv_steps_now(&v);

  ft_logf(r, "S,steps,%" PRIu32 ",%u,%" PRId32, ft_ms(r), r->step, ok ? v : -1);
  if (r->step == StepsStep_Setup) {
    ft_fmt(r->live, sizeof(r->live), ok ? "Steps today %" PRId32 : "Activity off", v);
  } else {
    ft_fmt(r->live, sizeof(r->live), ok ? "Watch: %" PRId32 " steps" : "Activity off",
           v - s->start);
  }
  return false;
}

static void prv_steps_number(FtRun *r, int32_t counted) {
  StepsState *s = r->state;
  const int32_t watch = s->end - s->start;
  const int32_t err = ft_error_pct_x10(watch, counted);
  const uint32_t walk_s = s->walk_ms / 1000U;
  const uint32_t cadence = walk_s ? (uint32_t)(watch > 0 ? watch : 0) * 60U / walk_s : 0;
  const uint32_t cadence_counted = walk_s ? (uint32_t)counted * 60U / walk_s : 0;
  char e[12];

  ft_result(r, "watch_steps", "%" PRId32, watch);
  ft_result(r, "counted", "%" PRId32, counted);
  ft_result(r, "err_pct_x10", "%" PRId32, err);
  ft_result(r, "walk_ms", "%" PRIu32, s->walk_ms);
  ft_result(r, "cadence_spm", "%" PRIu32, cadence);
  ft_result(r, "cadence_counted_spm", "%" PRIu32, cadence_counted);
  ft_result(r, "activity_ok", "%u", s->ok ? 1 : 0);

  prv_x10(e, sizeof(e), err);
  ft_fmt(r->result, sizeof(r->result),
         "Watch %" PRId32 ", you %" PRId32 ": %s%%.\nCadence %" PRIu32 " (counted %" PRIu32
         ") steps/min.%s",
         watch, counted, e, cadence, cadence_counted, s->ok ? "" : "\nActivity was off.");
  ft_fmt(r->summary, sizeof(r->summary), "%" PRId32 "/%" PRId32 " steps, %s%%", watch, counted, e);
}

static const FtTest s_test_steps = {
  .slug = "steps",
  .title = "Steps",
  .about = "2 min, walking",
  .steps = s_steps_steps,
  .num_steps = PBL_ARRAY_SIZE(s_steps_steps),
  .log_size = 32 * 1024,
  .begin = prv_steps_begin,
  .step = prv_steps_step,
  .tick = prv_steps_tick,
  .number = prv_steps_number,
};

// --- 8. The IMU: shake, axes, compass -----------------------------------------------------------

enum {
  ImuStep_ShakeInfo,
  ImuStep_Shake,
  ImuStep_FaceUp,
  ImuStep_West = 12,
};

typedef struct ImuState {
  uint32_t taps0;
  uint32_t shakes;
  uint8_t axes_ok;
  uint8_t axes;
  int32_t acc[3];
  uint32_t acc_n;
  float hs;
  float hc;
  uint32_t heading_n;
  int32_t mag[3];
  uint32_t mag_n;
  int16_t heading_err[4];
  uint8_t headings;
  int8_t cal_status;
} ImuState;

// arg: the axis gravity should read along (the gravity vector: face up is -z), or the bearing
static const FtStep s_imu_steps[] = {
  {"shake_info", "Shake: after SELECT, flick your wrist sharply 3 times within 15 s.", 0,
   FtStepKind_Info},
  {"shake", "Flick your wrist sharply, 3 times.", 15, FtStepKind_Timed},
  {"face_up", "Lay the watch flat, face up. SELECT, then keep it still.", 3, FtStepKind_Capture,
   FtAxis_ZNeg},
  {"face_down", "Face down, flat. SELECT, then keep it still.", 3, FtStepKind_Capture, FtAxis_ZPos},
  {"12_up", "Stand it on its edge, 12 o'clock up. SELECT, then keep it still.", 3,
   FtStepKind_Capture, FtAxis_YNeg},
  {"6_up", "6 o'clock up. SELECT, then keep it still.", 3, FtStepKind_Capture, FtAxis_YPos},
  {"3_up", "3 o'clock up. SELECT, then keep it still.", 3, FtStepKind_Capture, FtAxis_XNeg},
  {"9_up", "9 o'clock up. SELECT, then keep it still.", 3, FtStepKind_Capture, FtAxis_XPos},
  {"calibrate",
   "Compass: turn the watch slowly in every direction, a figure of eight, away from metal.", 30,
   FtStepKind_Timed},
  {"north", "Hold it flat, 12 o'clock to north (phone compass). SELECT, then keep it still.", 5,
   FtStepKind_Capture, 0},
  {"east", "12 o'clock to east. SELECT, then keep it still.", 5, FtStepKind_Capture, 90},
  {"south", "12 o'clock to south. SELECT, then keep it still.", 5, FtStepKind_Capture, 180},
  {"west", "12 o'clock to west. SELECT, then keep it still.", 5, FtStepKind_Capture, 270},
};

static bool prv_imu_compass_step(uint8_t step) {
  return step >= ImuStep_West - 3;
}

static bool prv_imu_axis_step(uint8_t step) {
  return step >= ImuStep_FaceUp && step < ImuStep_West - 4;
}

static void prv_imu_begin(FtRun *r) {
  ft_logf(r, "C,orient,ms,name,x,y,z,expected,got,ok");
  ft_logf(r, "C,mag,ms,step,bearing,status,raw_x,raw_y,raw_z,corr_x,corr_y,corr_z");
  ft_logf(r, "C,heading,ms,name,expected,bearing,error,status,mag_x,mag_y,mag_z");
}

static void prv_imu_step(FtRun *r) {
  ImuState *s = r->state;

  switch (r->step) {
    case ImuStep_ShakeInfo:
      ft_tap_start(r);
      break;
    case ImuStep_Shake:
      s->taps0 = ft_taps();
      break;
    case ImuStep_FaceUp:
      s->shakes = ft_taps() - s->taps0;
      ft_result(r, "shakes", "%" PRIu32, s->shakes);
      ft_tap_stop(r);
      ft_accel_start(r);
      break;
    case ImuStep_West - 4:
      ft_accel_stop(r);
      ft_compass_start(r);
      break;
    default:
      break;
  }
  s->acc_n = 0;
  s->heading_n = 0;
  s->hs = s->hc = 0;
  s->mag_n = 0;
  memset(s->acc, 0, sizeof(s->acc));
  memset(s->mag, 0, sizeof(s->mag));
}

static int32_t prv_bearing(const CompassHeadingData *h) {
  const int32_t cw = (TRIG_MAX_ANGLE - (int32_t)h->magnetic_heading) % TRIG_MAX_ANGLE;
  return (cw < 0 ? cw + TRIG_MAX_ANGLE : cw) * 360 / TRIG_MAX_ANGLE;
}

static bool prv_imu_tick(FtRun *r) {
  ImuState *s = r->state;
  int32_t x;
  int32_t y;
  int32_t z;

  if (r->step == ImuStep_Shake || r->step == ImuStep_ShakeInfo) {
    ft_fmt(r->live, sizeof(r->live), "Shakes: %" PRIu32,
           r->step == ImuStep_Shake ? ft_taps() - s->taps0 : 0);
  } else if (prv_imu_axis_step(r->step)) {
    if (ft_accel_mean(&x, &y, &z)) {
      if (r->capturing) {
        s->acc[0] += x;
        s->acc[1] += y;
        s->acc[2] += z;
        s->acc_n++;
      }
      ft_fmt(r->live, sizeof(r->live), "x %" PRId32 " y %" PRId32 " z %" PRId32 "\nreads %s", x, y,
             z, ft_axis_name(ft_axis_dominant(x, y, z)));
    }
  } else if (prv_imu_compass_step(r->step) || r->step == ImuStep_West - 4) {
    CompassHeadingData h = {0};
    MagData m = {0};
    int16_t corr[3];
    sys_ecompass_get_last_heading(&h);
    const int mret = pbl_mag_peek(MAG, &m);
    ecompass_get_correction(corr);
    const int32_t bearing = prv_bearing(&h);
    s->cal_status = (int8_t)h.compass_status;
    ft_logf(r, "S,mag,%" PRIu32 ",%u,%" PRId32 ",%d,%d,%d,%d,%d,%d,%d", ft_ms(r), r->step, bearing,
            h.compass_status, mret == 0 ? m.x : 0, mret == 0 ? m.y : 0, mret == 0 ? m.z : 0,
            corr[0], corr[1], corr[2]);
    // Whatever the calibration says: the status goes in the log beside it
    if (r->capturing) {
      const float a = (float)bearing * 3.14159265f / 180.0f;
      s->hs += sinf(a);
      s->hc += cosf(a);
      s->heading_n++;
      if (mret == 0) {
        s->mag[0] += m.x;
        s->mag[1] += m.y;
        s->mag[2] += m.z;
        s->mag_n++;
      }
    }
    // From CompassStatusUnavailable, -1
    static const char *const status[] = {
      "unavailable", "not calibrated", "calibrating", "calibrated"
    };
    const int si = (int)h.compass_status + 1;
    ft_fmt(r->live, sizeof(r->live), "Bearing %" PRId32 "\n%s", bearing,
           si >= 0 && si < 4 ? status[si] : "?");
  }
  return false;
}

static void prv_imu_captured(FtRun *r) {
  ImuState *s = r->state;
  const FtStep *st = &s_imu_steps[r->step];

  if (prv_imu_axis_step(r->step)) {
    const int32_t n = s->acc_n ? (int32_t)s->acc_n : 1;
    const int32_t x = s->acc[0] / n;
    const int32_t y = s->acc[1] / n;
    const int32_t z = s->acc[2] / n;
    const FtAxis got = ft_axis_dominant(x, y, z);
    const bool ok = s->acc_n && ft_axis_matches((FtAxis)st->arg, x, y, z);
    s->axes++;
    s->axes_ok += ok ? 1 : 0;
    ft_logf(r, "S,orient,%" PRIu32 ",%s,%" PRId32 ",%" PRId32 ",%" PRId32 ",%s,%s,%u", ft_ms(r),
            st->name, x, y, z, ft_axis_name((FtAxis)st->arg), ft_axis_name(got), ok ? 1 : 0);
    ft_fmt(r->live, sizeof(r->live), "%s: reads %s", ok ? "OK" : "WRONG", ft_axis_name(got));
    return;
  }
  if (prv_imu_compass_step(r->step)) {
    int32_t mean = -1;
    int16_t err = 0;
    if (s->heading_n) {
      mean = (int32_t)(atan2f(s->hs, s->hc) * 180.0f / 3.14159265f + 360.5f) % 360;
      err = ft_angle_diff(mean, st->arg);
      if (s->headings < PBL_ARRAY_SIZE(s->heading_err)) {
        s->heading_err[s->headings++] = err;
      }
    }
    const int32_t n = s->mag_n ? (int32_t)s->mag_n : 1;
    ft_logf(r, "S,heading,%" PRIu32 ",%s,%d,%" PRId32 ",%d,%d,%" PRId32 ",%" PRId32 ",%" PRId32,
            ft_ms(r), st->name, st->arg, mean, err, s->cal_status, s->mag[0] / n, s->mag[1] / n,
            s->mag[2] / n);
  }
}

static void prv_imu_finish(FtRun *r) {
  ImuState *s = r->state;
  int32_t worst = 0;

  for (uint8_t i = 0; i < s->headings; i++) {
    const int32_t a = s->heading_err[i] < 0 ? -s->heading_err[i] : s->heading_err[i];
    worst = a > worst ? a : worst;
  }
  ft_result(r, "axes_ok", "%u", s->axes_ok);
  ft_result(r, "axes", "%u", s->axes);
  ft_result(r, "headings", "%u", s->headings);
  ft_result(r, "heading_worst_deg", "%" PRId32, worst);
  ft_fmt(r->result, sizeof(r->result),
         "Shakes %" PRIu32 " of 3.\nAxes %u of %u right.\nHeadings %u, worst %" PRId32
         " degrees off.",
         s->shakes, s->axes_ok, s->axes, s->headings, worst);
  ft_fmt(r->summary, sizeof(r->summary), "axes %u/%u, heading %" PRId32 " deg", s->axes_ok, s->axes,
         worst);
}

static const FtTest s_test_imu = {
  .slug = "imu",
  .title = "IMU",
  .about = "5 min, phone compass",
  .steps = s_imu_steps,
  .num_steps = PBL_ARRAY_SIZE(s_imu_steps),
  .log_size = 32 * 1024,
  .begin = prv_imu_begin,
  .step = prv_imu_step,
  .tick = prv_imu_tick,
  .captured = prv_imu_captured,
  .finish = prv_imu_finish,
};

// --- The list -----------------------------------------------------------------------------------

const FtTest *const g_ft_tests[FT_NUM_TESTS] = {
  &s_test_hr,   &s_test_hrv, &s_test_link,  &s_test_power,
  &s_test_gnss, &s_test_run, &s_test_steps, &s_test_imu,
};

size_t ft_tests_state_size(void) {
  const size_t sizes[] = {sizeof(HrState),    sizeof(HrvState),  sizeof(LinkState),
                          sizeof(PowerState), sizeof(GnssState), sizeof(RunState),
                          sizeof(StepsState), sizeof(ImuState)};
  size_t max = 0;

  for (size_t i = 0; i < PBL_ARRAY_SIZE(sizes); i++) {
    max = sizes[i] > max ? sizes[i] : max;
  }
  return max;
}
