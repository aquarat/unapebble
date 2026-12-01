/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// Field test: the UNA Watch's physical tests, run untethered, step by step, logged to the
// filesystem for tools/una/fieldtest.py. A debug app (CONFIG_APP_FIELD_TEST).

#include "ft.h"
#include "trace.h"

#include <errno.h>
#include <inttypes.h>
#include <stdarg.h>
#include <stdio.h>
#include <string.h>

#include <pbl/board.h>
#include <pbl/drivers/gauge.h>
#include <pbl/i18n/i18n.h>
#include <pbl/kernel/time.h>
#include <pbl/services/battery/battery_charger.h>
#include <pbl/services/battery/battery_state.h>
#include <pbl/services/bluetooth/link.h>
#include <pbl/services/hr_strap.h>
#include <pbl/services/location.h>
#include <pbl/util/size.h>

#ifdef CONFIG_DEV_USB
#include <pbl/services/dev_usb.h>
#endif

#include <applib/accel_service.h>
#include <applib/app.h>
#include <applib/app_malloc.h>
#include <applib/app_timer.h>
#include <applib/compass_service.h>
#include <applib/event_service_client.h>
#include <applib/fonts/fonts.h>
#include <applib/ui/ui.h>
#include <applib/ui/vibes.h>
#include <apps/system_app_ids.h>
#include <process_management/app_manager.h>
#include <process_management/pebble_process_md.h>
#include <process_state/app_state/app_state.h>
#include <resource/resource_ids.auto.h>
#include <system/version.h>

#define BACK_CONFIRM_MS  3000
#define FLUSH_EVERY_S    5
#define WRIST_MAX_AGE_MS 5000
#define TRACE_CHUNK      1024
#define INSET_X          28
#define ROWS             (FT_NUM_TESTS + 1)

typedef struct FtApp {
  FtState state;

  Window menu_window;
  MenuLayer menu;

  Window run_window;
  TextLayer header;
  TextLayer body;
  TextLayer live;
  TextLayer footer;
  char header_buf[40];
  char footer_buf[48];
  char number_buf[24];
  bool run_window_pushed;

  FtRun *run;
  AppTimer *timer;
  uint32_t ticks;
  uint64_t back_at_ms;
  bool confirm_delete;

  EventServiceInfo hrm_info;
  EventServiceInfo notif_info;

  // Accelerometer mean, from the samples since the last read
  int32_t acc_sum[3];
  uint32_t acc_n;
  uint32_t taps;

  uint8_t trace_buf[TRACE_CHUNK];
} FtApp;

static FtApp *s_app;

static void prv_tick(void *data);
static void prv_show(void);
static void prv_finish(bool aborted);

// --- Engine services ----------------------------------------------------------------------------

void ft_fmt(char *buf, size_t len, const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  (void)vsnprintf(buf, len, fmt, args);
  va_end(args);
}

uint32_t ft_ms(const FtRun *r) {
  return (uint32_t)(pbl_uptime_ms() - r->t0_ms);
}

uint32_t ft_step_ms(const FtRun *r) {
  return (uint32_t)(pbl_uptime_ms() - (r->capturing ? r->capture_t0_ms : r->step_t0_ms));
}

FtState *ft_state(void) {
  return &s_app->state;
}

void ft_logf(FtRun *r, const char *fmt, ...) {
  va_list args;

  if (r->log_file.full) {
    return;
  }
  va_start(args, fmt);
  ft_log_vline(&r->log, fmt, args);
  va_end(args);
}

static void prv_log_tagged(FtRun *r, char tag, const char *key, const char *fmt, va_list args) {
  char value[FT_LOG_LINE - 40];

  vsnprintf(value, sizeof(value), fmt, args);
  ft_logf(r, "%c,%" PRIu32 ",%s,%s", tag, ft_ms(r), key, value);
}

void ft_event(FtRun *r, const char *what, const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  prv_log_tagged(r, 'E', what, fmt, args);
  va_end(args);
}

void ft_result(FtRun *r, const char *key, const char *fmt, ...) {
  va_list args;

  va_start(args, fmt);
  prv_log_tagged(r, 'X', key, fmt, args);
  va_end(args);
}

void ft_set_number(FtRun *r, int32_t value, int32_t min, int32_t max, int32_t step,
                   const char *unit) {
  r->number = value;
  r->number_min = min;
  r->number_max = max;
  r->number_step = step;
  r->number_unit = unit;
}

static int prv_log_write(void *ctx, const void *data, size_t len) {
  FtRun *r = ctx;
  const int n = ft_file_append(&r->log_file, data, len);

  return n < 0 ? n : 0;
}

// --- Sensors ------------------------------------------------------------------------------------

static void prv_hrm_event(PebbleEvent *e, void *context) {
  FtRun *r = s_app->run;
  const PebbleHRMEvent *h = &e->hrm;

  if (r == NULL || r->s.hrm == HRM_INVALID_SESSION_REF) {
    return;
  }
  switch (h->event_type) {
    case HRMEvent_BPM:
      if (h->bpm.bpm > 0) {
        r->s.wrist_bpm = h->bpm.bpm;
        r->s.wrist_q = h->bpm.confidence;
        r->s.wrist_at_ms = pbl_uptime_ms();
      }
      break;
    case HRMEvent_HRV:
      r->s.ppis++;
      ft_logf(r, "R,%" PRIu32 ",wrist,%u,%u", ft_ms(r), h->hrv.ppi_ms, h->hrv.confidence);
      if (r->test->ppi) {
        r->test->ppi(r, h->hrv.ppi_ms, h->hrv.confidence);
      }
      break;
    case HRMEvent_SubscriptionExpiring:
      r->s.hrm = sys_hrm_manager_app_subscribe(APP_ID_FIELD_TEST, 1, 0, r->s.hrm_features);
      break;
    default:
      break;
  }
}

void ft_wrist_start(FtRun *r, HRMFeature features) {
  if (r->s.hrm != HRM_INVALID_SESSION_REF) {
    return;
  }
  r->s.hrm_features = features;
  r->s.hrm = sys_hrm_manager_app_subscribe(APP_ID_FIELD_TEST, 1, 0, features);
  ft_event(r, "wrist", "on,%s%s", (features & HRMFeature_HRV) ? "hrv" : "hr",
           battery_is_usb_connected() ? ",plugged" : "");
}

void ft_wrist_stop(FtRun *r) {
  if (r->s.hrm == HRM_INVALID_SESSION_REF) {
    return;
  }
  sys_hrm_manager_unsubscribe(r->s.hrm);
  r->s.hrm = HRM_INVALID_SESSION_REF;
  r->s.wrist_bpm = 0;
  ft_event(r, "wrist", "off");
}

uint8_t ft_wrist_bpm(const FtRun *r, uint8_t *quality) {
  const bool fresh = r->s.hrm != HRM_INVALID_SESSION_REF && r->s.wrist_bpm &&
                     pbl_uptime_ms() - r->s.wrist_at_ms <= WRIST_MAX_AGE_MS;

  if (quality) {
    *quality = fresh ? r->s.wrist_q : 0;
  }
  return fresh ? r->s.wrist_bpm : 0;
}

void ft_strap_start(FtRun *r) {
  if (r->s.strap) {
    return;
  }
  const int ret = hr_strap_start();
  r->s.strap = true;
  r->s.rr_cursor = hr_strap_get_rr_cursor();
  ft_event(r, "strap", "on,%d", ret);
}

void ft_strap_stop(FtRun *r) {
  if (!r->s.strap) {
    return;
  }
  hr_strap_stop();
  r->s.strap = false;
  ft_event(r, "strap", "off");
}

uint16_t ft_strap_bpm(FtRun *r, int *state, int *contact) {
  HrStrapReading reading = {0};
  const bool ok = r->s.strap && hr_strap_get_reading(&reading);

  if (state) {
    *state = r->s.strap ? (int)reading.state : (int)HrStrapState_Off;
  }
  if (contact) {
    *contact = (int)reading.contact;
  }
  if (!ok || reading.age_ms > HR_STRAP_MAX_AGE_MS) {
    return 0;
  }
  return reading.bpm;
}

int ft_gnss_start(FtRun *r) {
  if (r->s.gnss) {
    return 0;
  }
  const int ret = location_service_start();
  r->s.gnss = ret == 0;
  r->s.gnss_cursor = location_service_get_cursor();
  ft_event(r, "gnss", "on,%d", ret);
  return ret;
}

void ft_gnss_stop(FtRun *r) {
  if (!r->s.gnss) {
    return;
  }
  location_service_stop();
  r->s.gnss = false;
  ft_event(r, "gnss", "off");
}

static void prv_compass_handler(CompassHeadingData heading) {
}

void ft_compass_start(FtRun *r) {
  if (!r->s.compass) {
    compass_service_subscribe(prv_compass_handler);
    r->s.compass = true;
  }
}

void ft_compass_stop(FtRun *r) {
  if (r->s.compass) {
    compass_service_unsubscribe();
    r->s.compass = false;
  }
}

static void prv_accel_handler(AccelData *data, uint32_t num_samples) {
  for (uint32_t i = 0; i < num_samples; i++) {
    s_app->acc_sum[0] += data[i].x;
    s_app->acc_sum[1] += data[i].y;
    s_app->acc_sum[2] += data[i].z;
    s_app->acc_n++;
  }
}

void ft_accel_start(FtRun *r) {
  if (!r->s.accel) {
    accel_data_service_subscribe(5, prv_accel_handler);
    (void)accel_service_set_sampling_rate(ACCEL_SAMPLING_25HZ);
    r->s.accel = true;
    s_app->acc_n = 0;
    memset(s_app->acc_sum, 0, sizeof(s_app->acc_sum));
  }
}

void ft_accel_stop(FtRun *r) {
  if (r->s.accel) {
    accel_data_service_unsubscribe();
    r->s.accel = false;
  }
}

bool ft_accel_mean(int32_t *x, int32_t *y, int32_t *z) {
  const uint32_t n = s_app->acc_n;

  if (n == 0) {
    return false;
  }
  *x = s_app->acc_sum[0] / (int32_t)n;
  *y = s_app->acc_sum[1] / (int32_t)n;
  *z = s_app->acc_sum[2] / (int32_t)n;
  s_app->acc_n = 0;
  memset(s_app->acc_sum, 0, sizeof(s_app->acc_sum));
  return true;
}

static void prv_tap_handler(AccelAxisType axis, int32_t direction) {
  FtRun *r = s_app->run;

  s_app->taps++;
  if (r) {
    ft_event(r, "shake", "%c,%" PRId32, "xyz"[axis % 3], direction);
  }
}

void ft_tap_start(FtRun *r) {
  if (!r->s.tap) {
    s_app->taps = 0;
    accel_tap_service_subscribe(prv_tap_handler);
    r->s.tap = true;
  }
}

void ft_tap_stop(FtRun *r) {
  if (r->s.tap) {
    accel_tap_service_unsubscribe();
    r->s.tap = false;
  }
}

uint32_t ft_taps(void) {
  return s_app->taps;
}

void ft_trace_begin(FtRun *r) {
  static const uint8_t magic[FT_TRACE_MAGIC_LEN] = FT_TRACE_MAGIC;
  char name[FT_NAME_LEN];

  if (r->tracing || r->test->trace_size == 0) {
    return;
  }
  snprintf(name, sizeof(name), "ft%03u-%s.ppg", r->run_no, r->test->slug);
  const int ret = ft_file_create(&r->trace_file, name, r->test->trace_size);
  if (ret != 0) {
    ft_event(r, "trace", "not created,%d", ret);
    return;
  }
  (void)ft_file_append(&r->trace_file, magic, sizeof(magic));
  ft_trace_start(r->t0_ms);
  r->tracing = true;
  ft_event(r, "trace", "on,%s", name);
}

static void prv_trace_drain(FtRun *r, bool last) {
  if (!r->tracing) {
    return;
  }
  for (;;) {
    const size_t n = ft_trace_read(s_app->trace_buf, sizeof(s_app->trace_buf));
    if (n == 0) {
      break;
    }
    const int w = ft_file_append(&r->trace_file, s_app->trace_buf, n);
    if (w > 0) {
      r->trace_bytes += (uint32_t)w;
    }
    if (r->trace_file.full) {
      ft_trace_stop();
      r->tracing = false;
      ft_event(r, "trace", "full,%" PRIu32, r->trace_bytes);
      return;
    }
  }
  if (last) {
    ft_trace_stop();
    r->tracing = false;
    ft_result(r, "trace_bytes", "%" PRIu32, r->trace_bytes);
    ft_result(r, "trace_batches", "%" PRIu32, ft_trace_batches());
    ft_result(r, "trace_dropped", "%" PRIu32, ft_trace_dropped());
  }
}

void ft_launch_sport(FtRun *r, uint8_t sport) {
  FtState *st = &s_app->state;
  const AppInstallId id = sport ? APP_ID_SPORT_WALK : APP_ID_SPORT_RUN;

  st->pending = (FtPending){
    .run = r->run_no,
    .sport = sport,
    .active = true,
    .utc = (uint32_t)pbl_realtime(),
  };
  // Workouts are named by their start time: the run's is the newest one after this
  st->pending.newest_before = st->pending.utc;
  ft_event(r, "launch", "%s", sport ? "walk" : "run");
  ft_log_flush(&r->log);
  r->handed_off = true;
  ft_state_save(st);
  app_manager_put_launch_app_event(&(AppLaunchEventConfig){.id = id});
}

// --- The run ------------------------------------------------------------------------------------

static void prv_release(FtRun *r) {
  ft_wrist_stop(r);
  ft_strap_stop(r);
  ft_gnss_stop(r);
  ft_compass_stop(r);
  ft_accel_stop(r);
  ft_tap_stop(r);
  if (r->s.gauge_held) {
    (void)pbl_gauge_hold_full_rate(GAUGE, false);
    r->s.gauge_held = false;
  }
}

static void prv_base_row(FtRun *r) {
  struct pbl_gauge_reading g = {0};
  const int ret = pbl_gauge_read(GAUGE, &g);
  uint8_t wq;
  const uint8_t wrist = ft_wrist_bpm(r, &wq);
  int state;
  int contact;
  const uint16_t strap = ft_strap_bpm(r, &state, &contact);

  ft_logf(r,
          "S,base,%" PRIu32 ",%u,%" PRId32 ",%" PRId32 ",%" PRId32 ",%u,%u,%u,%u,%u,%" PRIu32
          ",%d,%d,%u,%" PRIu32,
          ft_ms(r), r->step, ret == 0 ? g.current_ua : 0, ret == 0 ? g.avg_current_ua : 0,
          ret == 0 ? g.voltage_mv : 0, ret == 0 ? g.soc_cpct : 0,
          battery_is_usb_connected() ? 1 : 0, wrist, wq, strap, r->s.strap_readings, state, contact,
          bt_link_is_connected() ? 1 : 0, r->s.notifications);
}

static void prv_strap_poll(FtRun *r) {
  HrStrapReading reading;
  uint16_t rr[8];

  if (!r->s.strap) {
    return;
  }
  if (hr_strap_get_reading(&reading)) {
    const uint64_t at = pbl_uptime_ms() - reading.age_ms;
    if (at > r->s.strap_reading_ms + 200U) {
      r->s.strap_reading_ms = at;
      r->s.strap_readings++;
    }
  }
  for (;;) {
    const size_t n = hr_strap_read_rr(&r->s.rr_cursor, rr, PBL_ARRAY_SIZE(rr));
    for (size_t i = 0; i < n; i++) {
      const uint16_t ms = ft_rr1024_to_ms(rr[i]);
      ft_logf(r, "R,%" PRIu32 ",strap,%u,%u", ft_ms(r), ms, rr[i]);
      if (r->test->rr) {
        r->test->rr(r, ms);
      }
    }
    if (n < PBL_ARRAY_SIZE(rr)) {
      break;
    }
  }
}

static void prv_step_start(FtRun *r) {
  const FtStep *st = &r->test->steps[r->step];

  r->step_t0_ms = pbl_uptime_ms();
  r->capturing = false;
  r->live[0] = '\0';
  ft_logf(r, "P,%" PRIu32 ",%u,%s", ft_ms(r), r->step, st->name);
  if (r->test->step) {
    r->test->step(r);
  }
  ft_log_flush(&r->log);
  vibes_short_pulse();
}

static void prv_next_step(FtRun *r) {
  if (r->finished) {
    return;
  }
  if (r->step + 1 >= r->test->num_steps) {
    prv_finish(false);
    return;
  }
  r->step++;
  prv_step_start(r);
  prv_show();
}

static void prv_schedule(FtRun *r) {
  const uint64_t now = pbl_uptime_ms();
  const uint32_t since = (uint32_t)(now - r->t0_ms);
  const uint32_t wait = 1000U - since % 1000U;

  s_app->timer = app_timer_register(wait < 50U ? wait + 1000U : wait, prv_tick, NULL);
}

static void prv_tick(void *data) {
  FtRun *r = s_app->run;

  s_app->timer = NULL;
  if (r == NULL || r->finished) {
    return;
  }
  s_app->ticks++;
  prv_strap_poll(r);
  prv_base_row(r);

  const FtStep *st = &r->test->steps[r->step];
  const bool until = r->test->tick ? r->test->tick(r) : false;
  const uint32_t elapsed = ft_step_ms(r);
  bool next = false;

  switch (st->kind) {
    case FtStepKind_Timed:
      next = elapsed >= st->seconds * 1000U;
      break;
    case FtStepKind_Until:
      if (until) {
        next = true;
      } else if (st->seconds && elapsed >= st->seconds * 1000U) {
        ft_event(r, "timeout", "%s", st->name);
        next = true;
      }
      break;
    case FtStepKind_Capture:
      if (r->capturing && elapsed >= st->seconds * 1000U) {
        r->capturing = false;
        if (r->test->captured) {
          r->test->captured(r);
        }
        next = true;
      }
      break;
    default:
      break;
  }

  prv_trace_drain(r, false);
  if (s_app->ticks % FLUSH_EVERY_S == 0) {
    ft_log_flush(&r->log);
  }
  if (next) {
    prv_next_step(r);
  } else if (r->quiet_s == 0 || s_app->ticks % r->quiet_s == 0) {
    prv_show();
  }
  if (!r->finished) {
    prv_schedule(r);
  }
}

static void prv_finish(bool aborted) {
  FtRun *r = s_app->run;
  FtState *st = &s_app->state;

  if (r == NULL || r->finished) {
    return;
  }
  r->finished = true;
  r->aborted = aborted;
  app_timer_cancel(s_app->timer);
  s_app->timer = NULL;
  if (aborted) {
    ft_event(r, "stopped", "%s", r->test->steps[r->step].name);
  }
  prv_trace_drain(r, true);
  if (r->test->finish) {
    r->test->finish(r);
  }
  prv_release(r);
  ft_result(r, "completed", "%u", aborted ? 0 : 1);
  ft_result(r, "duration_s", "%" PRIu32, ft_ms(r) / 1000U);
  ft_result(r, "log_full", "%u", r->log_file.full ? 1 : 0);
  ft_logf(r, "I,%" PRIu32 ",end,%" PRIu32, ft_ms(r), (uint32_t)pbl_realtime());
  ft_log_flush(&r->log);
  ft_store_set_running(false);

  if (r->summary[0]) {
    ft_fmt(st->summary[r->index], FT_SUMMARY_LEN, "%s%s", aborted ? "stopped: " : "", r->summary);
  } else {
    snprintf(st->summary[r->index], FT_SUMMARY_LEN, "%s", aborted ? "stopped" : "done");
  }
  if (r->index == FT_TEST_RUN) {
    st->pending = (FtPending){0};
  }
  ft_state_save(st);
  if (r->result[0] == '\0') {
    snprintf(r->result, sizeof(r->result), "%s", aborted ? "Stopped." : "Done.");
  }
  vibes_double_pulse();
  prv_show();
}

static void prv_free_run(void) {
  FtRun *r = s_app->run;

  if (r == NULL) {
    return;
  }
  if (r->handed_off && !r->finished) {
    // Closed by the Sport app it launched: the run finishes when the field test comes back
    r->finished = true;
    app_timer_cancel(s_app->timer);
    s_app->timer = NULL;
    prv_trace_drain(r, true);
    prv_release(r);
    ft_log_flush(&r->log);
    ft_store_set_running(false);
  } else if (!r->finished) {
    prv_finish(true);
  }
  app_free(r->state);
  app_free(r);
  s_app->run = NULL;
}

static bool prv_run_start(uint8_t index, bool resume) {
  FtState *st = &s_app->state;
  const FtTest *t = g_ft_tests[index];
  FtRun *r = app_zalloc_check(sizeof(*r));
  int ret;

  r->test = t;
  r->index = index;
  r->s.hrm = HRM_INVALID_SESSION_REF;
  r->state = app_zalloc_check(ft_tests_state_size());
  r->t0_ms = pbl_uptime_ms();
  r->run_no = resume ? st->pending.run : st->next_run;
  snprintf(r->name, sizeof(r->name), "ft%03u-%s.csv", r->run_no, t->slug);

  if (resume) {
    ret = ft_file_reopen(&r->log_file, r->name);
  } else {
    ret = ft_file_create(&r->log_file, r->name, t->log_size);
    if (ret == 0) {
      st->next_run = (uint16_t)(st->next_run >= 999 ? 1 : st->next_run + 1);
      ft_state_save(st);
    }
  }
  ft_log_init(&r->log, prv_log_write, r);
  s_app->run = r;
  if (ret != 0) {
    r->finished = true;
    snprintf(r->result, sizeof(r->result), "No log: %s (%d). Free logs with fieldtest rm.",
             ret == -ENOSPC ? "storage full" : "error", ret);
    ft_store_set_running(false);
    return false;
  }
  ft_store_set_running(true);

  const BatteryChargeState c = battery_get_charge_state();
  if (resume) {
    ft_logf(r, "I,0,resumed,%" PRIu32, (uint32_t)pbl_realtime());
  } else {
    ft_logf(r, "# unapebble field test, log version %u", FT_LOG_VERSION);
    ft_logf(r, "I,0,test,%s", t->slug);
    ft_logf(r, "I,0,run,%u", r->run_no);
    ft_logf(r, "I,0,firmware,%s", TINTIN_METADATA.version_tag);
    ft_logf(r, "I,0,utc,%" PRIu32, (uint32_t)pbl_realtime());
    ft_logf(r, "I,0,battery_pct,%u", c.charge_percent);
#ifdef CONFIG_DEV_USB
    ft_logf(r, "I,0,dev_usb_forced,%u", dev_usb_is_forced() ? 1 : 0);
    // Forced on and not following VBUS, the USB stays powered on battery: power figures include it
    ft_logf(r, "I,0,dev_usb_follows_vbus,%u", dev_usb_follows_vbus() ? 1 : 0);
#endif
    ft_logf(r,
            "C,base,ms,step,cur_ua,avg_ua,mv,soc_cpct,plugged,wrist_bpm,wrist_q,strap_bpm,"
            "strap_readings,strap_state,strap_contact,phone,notifications");
  }
  ft_logf(r, "I,0,plugged,%u", battery_is_usb_connected() ? 1 : 0);
  r->s.gauge_held = pbl_gauge_hold_full_rate(GAUGE, true) == 0;

  if (t->begin) {
    t->begin(r);
  }
  r->step = resume ? (uint8_t)t->steps[0].arg : 0;
  prv_step_start(r);
  prv_schedule(r);
  return true;
}

// --- Buttons ------------------------------------------------------------------------------------

static void prv_select(ClickRecognizerRef recognizer, void *context) {
  FtRun *r = s_app->run;

  if (r == NULL || r->finished) {
    return;
  }
  const FtStep *st = &r->test->steps[r->step];
  switch (st->kind) {
    case FtStepKind_Info:
      prv_next_step(r);
      break;
    case FtStepKind_Until:
      ft_event(r, "select", "%s", st->name);
      prv_next_step(r);
      break;
    case FtStepKind_Number:
      ft_logf(r, "E,%" PRIu32 ",number,%s,%" PRId32, ft_ms(r), st->name, r->number);
      if (r->test->number) {
        r->test->number(r, r->number);
      }
      prv_next_step(r);
      break;
    case FtStepKind_Capture:
      if (!r->capturing) {
        r->capturing = true;
        r->capture_t0_ms = pbl_uptime_ms();
        ft_event(r, "capture", "%s", st->name);
        vibes_short_pulse();
        prv_show();
      }
      break;
    default:
      break;
  }
}

static void prv_select_long(ClickRecognizerRef recognizer, void *context) {
  FtRun *r = s_app->run;

  if (r && !r->finished && r->test->steps[r->step].kind == FtStepKind_Timed) {
    ft_event(r, "skip", "%s", r->test->steps[r->step].name);
    prv_next_step(r);
  }
}

static void prv_up_down(ClickRecognizerRef recognizer, void *context) {
  FtRun *r = s_app->run;
  const ButtonId button = click_recognizer_get_button_id(recognizer);

  if (r == NULL || r->finished) {
    return;
  }
  if (r->test->steps[r->step].kind == FtStepKind_Number) {
    const int32_t step = r->number_step ? r->number_step : 1;
    const bool fast = click_number_of_clicks_counted(recognizer) > 10;
    const int32_t d = (button == BUTTON_ID_UP ? 1 : -1) * step * (fast ? 10 : 1);
    int32_t v = r->number + d;
    v = v < r->number_min ? r->number_min : v > r->number_max ? r->number_max : v;
    r->number = v;
    prv_show();
    return;
  }
  if (r->test->button && r->test->button(r, button)) {
    prv_show();
  }
}

static void prv_back(ClickRecognizerRef recognizer, void *context) {
  FtRun *r = s_app->run;
  const uint64_t now = pbl_uptime_ms();

  if (r == NULL || r->finished) {
    prv_free_run();
    app_window_stack_remove(&s_app->run_window, true);
    return;
  }
  if (now - s_app->back_at_ms < BACK_CONFIRM_MS) {
    prv_finish(true);
    return;
  }
  s_app->back_at_ms = now;
  prv_show();
}

static void prv_run_click_config(void *context) {
  window_single_click_subscribe(BUTTON_ID_SELECT, prv_select);
  window_long_click_subscribe(BUTTON_ID_SELECT, 700, prv_select_long, NULL);
  window_single_repeating_click_subscribe(BUTTON_ID_UP, 150, prv_up_down);
  window_single_repeating_click_subscribe(BUTTON_ID_DOWN, 150, prv_up_down);
  window_single_click_subscribe(BUTTON_ID_BACK, prv_back);
}

// --- Screens ------------------------------------------------------------------------------------

static void prv_show(void) {
  FtRun *r = s_app->run;

  if (r == NULL || !s_app->run_window_pushed) {
    return;
  }
  const FtStep *st = &r->test->steps[r->step];

  if (r->finished) {
    // The result, between the header and the footer, clear of the round edge
    const GRect b = layer_get_bounds_by_value(window_get_root_layer(&s_app->run_window));
    const GRect frame =
        GRect(INSET_X + 4, b.size.h * 18 / 100, b.size.w - 2 * INSET_X - 8, b.size.h * 64 / 100);
    layer_set_frame(text_layer_get_layer(&s_app->body), &frame);
    text_layer_set_font(&s_app->body, fonts_get_system_font(FONT_KEY_GOTHIC_18));
    snprintf(s_app->header_buf, sizeof(s_app->header_buf), "%s: %s", r->test->title,
             r->aborted ? "stopped" : "result");
    text_layer_set_text(&s_app->body, r->result);
    text_layer_set_text(&s_app->live, "");
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "%s", r->name);
    text_layer_set_text(&s_app->header, s_app->header_buf);
    text_layer_set_text(&s_app->footer, s_app->footer_buf);
    return;
  }

  snprintf(s_app->header_buf, sizeof(s_app->header_buf), "%s %u/%u", r->test->title, r->step + 1,
           r->test->num_steps);
  text_layer_set_text(&s_app->header, s_app->header_buf);
  text_layer_set_font(
      &s_app->body,
      fonts_get_system_font(strlen(st->text) > 96 ? FONT_KEY_GOTHIC_14 : FONT_KEY_GOTHIC_18));
  text_layer_set_text(&s_app->body, st->text);

  if (st->kind == FtStepKind_Number) {
    snprintf(s_app->number_buf, sizeof(s_app->number_buf), "%" PRId32 " %s", r->number,
             r->number_unit ? r->number_unit : "");
    text_layer_set_text(&s_app->live, s_app->number_buf);
  } else {
    text_layer_set_text(&s_app->live, r->live);
  }

  const uint32_t elapsed = ft_step_ms(r) / 1000U;
  if (pbl_uptime_ms() - s_app->back_at_ms < BACK_CONFIRM_MS) {
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "BACK again: stop the test");
  } else if (st->kind == FtStepKind_Timed || (st->kind == FtStepKind_Capture && r->capturing)) {
    const uint32_t left = st->seconds > elapsed ? st->seconds - elapsed : 0;
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "%" PRIu32 ":%02" PRIu32 " left",
             left / 60U, left % 60U);
  } else if (st->kind == FtStepKind_Until) {
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf),
             "%" PRIu32 ":%02" PRIu32 "  SELECT: go on", elapsed / 60U, elapsed % 60U);
  } else if (st->kind == FtStepKind_Number) {
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "UP/DOWN, SELECT: OK");
  } else if (st->kind == FtStepKind_Capture) {
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "SELECT: start");
  } else {
    snprintf(s_app->footer_buf, sizeof(s_app->footer_buf), "SELECT: go on");
  }
  text_layer_set_text(&s_app->footer, s_app->footer_buf);
}

static void prv_text_init(TextLayer *t, GRect frame, const char *font, GTextAlignment align) {
  text_layer_init(t, &frame);
  text_layer_set_font(t, fonts_get_system_font(font));
  text_layer_set_text_alignment(t, align);
  text_layer_set_overflow_mode(t, GTextOverflowModeWordWrap);
  text_layer_set_background_color(t, GColorClear);
}

static void prv_run_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect b = layer_get_bounds_by_value(root);
  const int16_t w = b.size.w - 2 * INSET_X;
  const int16_t h = b.size.h;

  prv_text_init(&s_app->header, GRect(INSET_X + 10, h * 8 / 100, w - 20, 24),
                FONT_KEY_GOTHIC_18_BOLD, GTextAlignmentCenter);
  // The round display is narrow near the top: the instructions start below its shoulder
  prv_text_init(&s_app->body, GRect(INSET_X + 8, h * 19 / 100, w - 16, h * 41 / 100),
                FONT_KEY_GOTHIC_18, GTextAlignmentCenter);
  prv_text_init(&s_app->live, GRect(INSET_X, h * 60 / 100, w, h * 24 / 100),
                FONT_KEY_GOTHIC_18_BOLD, GTextAlignmentCenter);
  prv_text_init(&s_app->footer, GRect(INSET_X + 16, h * 84 / 100, w - 32, 22), FONT_KEY_GOTHIC_14,
                GTextAlignmentCenter);
  layer_add_child(root, text_layer_get_layer(&s_app->header));
  layer_add_child(root, text_layer_get_layer(&s_app->body));
  layer_add_child(root, text_layer_get_layer(&s_app->live));
  layer_add_child(root, text_layer_get_layer(&s_app->footer));
  window_set_click_config_provider(window, prv_run_click_config);
  s_app->run_window_pushed = true;
  prv_show();
}

static void prv_run_unload(Window *window) {
  s_app->run_window_pushed = false;
  prv_free_run();
  text_layer_deinit(&s_app->header);
  text_layer_deinit(&s_app->body);
  text_layer_deinit(&s_app->live);
  text_layer_deinit(&s_app->footer);
  menu_layer_reload_data(&s_app->menu);
}

static void prv_push_run(uint8_t index, bool resume) {
  s_app->back_at_ms = 0;
  window_init(&s_app->run_window, WINDOW_NAME("Field test run"));
  window_set_window_handlers(&s_app->run_window, &(WindowHandlers){
                                                   .load = prv_run_load,
                                                   .unload = prv_run_unload,
                                                 });
  prv_run_start(index, resume);
  app_window_stack_push(&s_app->run_window, true);
}

// --- Menu ---------------------------------------------------------------------------------------

static uint16_t prv_num_rows(MenuLayer *menu, uint16_t section, void *context) {
  return ROWS;
}

static void prv_draw_row(GContext *ctx, const Layer *cell, MenuIndex *index, void *context) {
  char title[32];
  char sub[48];

  if (index->row < FT_NUM_TESTS) {
    const FtTest *t = g_ft_tests[index->row];
    const char *summary = s_app->state.summary[index->row];
    snprintf(title, sizeof(title), "%u %s", index->row + 1, t->title);
    if (index->row == FT_TEST_RUN && s_app->state.pending.active) {
      snprintf(sub, sizeof(sub), "Back from it: finish");
    } else {
      snprintf(sub, sizeof(sub), "%s", summary[0] ? summary : t->about);
    }
  } else {
    FtListEntry e;
    const size_t n = ft_store_list(&e, 0);
    if (s_app->confirm_delete) {
      snprintf(title, sizeof(title), "Delete all logs?");
      snprintf(sub, sizeof(sub), "SELECT again: delete");
    } else {
      snprintf(title, sizeof(title), "Logs");
      snprintf(sub, sizeof(sub), "%u files, %" PRIu32 " KiB free", (unsigned)n,
               ft_store_free() / 1024U);
    }
  }
  menu_cell_basic_draw(ctx, cell, title, sub, NULL);
}

static void prv_menu_select(MenuLayer *menu, MenuIndex *index, void *context) {
  if (index->row < FT_NUM_TESTS) {
    s_app->confirm_delete = false;
    prv_push_run((uint8_t)index->row, index->row == FT_TEST_RUN && s_app->state.pending.active);
    return;
  }
  if (!s_app->confirm_delete) {
    s_app->confirm_delete = true;
  } else {
    s_app->confirm_delete = false;
    (void)ft_store_delete(NULL);
    s_app->state.pending = (FtPending){0};
    memset(s_app->state.summary, 0, sizeof(s_app->state.summary));
    ft_state_save(&s_app->state);
    vibes_short_pulse();
  }
  menu_layer_reload_data(menu);
}

static void prv_menu_load(Window *window) {
  Layer *root = window_get_root_layer(window);
  const GRect bounds = layer_get_bounds_by_value(root);

  menu_layer_init(&s_app->menu, &bounds);
  menu_layer_set_callbacks(&s_app->menu, NULL,
                           &(MenuLayerCallbacks){
                             .get_num_rows = prv_num_rows,
                             .draw_row = prv_draw_row,
                             .select_click = prv_menu_select,
                           });
  menu_layer_set_highlight_colors(&s_app->menu, GColorOrange, GColorBlack);
  menu_layer_set_click_config_onto_window(&s_app->menu, window);
  layer_add_child(root, menu_layer_get_layer(&s_app->menu));
}

static void prv_menu_unload(Window *window) {
  menu_layer_deinit(&s_app->menu);
}

// --- App ----------------------------------------------------------------------------------------

static void prv_notification_event(PebbleEvent *e, void *context) {
  FtRun *r = s_app->run;

  if (r && !r->finished && e->sys_notification.type == NotificationAdded) {
    r->s.notifications++;
    ft_event(r, "notification", "%" PRIu32, r->s.notifications);
  }
}

static void prv_main(void) {
  s_app = app_zalloc_check(sizeof(*s_app));
  ft_state_load(&s_app->state);

#ifdef CONFIG_DEV_USB
  // The logs come off over the developer access: on for the next plug-in
  if (!dev_usb_get_enabled()) {
    dev_usb_set_enabled(true);
  }
#endif

  s_app->hrm_info = (EventServiceInfo){.type = PEBBLE_HRM_EVENT, .handler = prv_hrm_event};
  event_service_client_subscribe(&s_app->hrm_info);
  s_app->notif_info =
      (EventServiceInfo){.type = PEBBLE_SYS_NOTIFICATION_EVENT, .handler = prv_notification_event};
  event_service_client_subscribe(&s_app->notif_info);

  window_init(&s_app->menu_window, WINDOW_NAME("Field test"));
  window_set_window_handlers(&s_app->menu_window, &(WindowHandlers){
                                                    .load = prv_menu_load,
                                                    .unload = prv_menu_unload,
                                                  });
  app_window_stack_push(&s_app->menu_window, false);
  if (s_app->state.pending.active) {
    prv_push_run(FT_TEST_RUN, true);
  }

  app_event_loop();

  prv_free_run();
  event_service_client_unsubscribe(&s_app->hrm_info);
  event_service_client_unsubscribe(&s_app->notif_info);
  ft_store_set_running(false);
  app_free(s_app);
  s_app = NULL;
}

const PebbleProcessMd *field_test_app_get_info(void) {
  static const PebbleProcessMdSystem s_info = {
    .common =
        {
          .main_func = prv_main,
          .uuid =
              {0x3b, 0x8e, 0x52, 0x1f, 0x6c, 0x0d, 0x4a, 0x97, 0x9e, 0x24, 0x5d, 0x71, 0xa0, 0x3c,
               0xe8, 0x16},
        },
    .name = "Field test",
    .icon_resource_id = RESOURCE_ID_DURATION_TINY,
  };

  return (const PebbleProcessMd *)&s_info;
}
