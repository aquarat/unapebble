/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

// The field test app: tests made of steps, run one at a time by the engine (app.c), which shows
// each step's instructions, moves on by time, by the buttons or by the test, runs the sensors a
// test asks for, and logs a common row each second; tests.c defines the tests.

#include "log.h"
#include "stats.h"
#include "store.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#include <pbl/services/hrm/hrm_manager.h>

#include <applib/ui/click.h>

typedef enum FtStepKind {
  //! Select goes on.
  FtStepKind_Info,
  //! Goes on after its seconds.
  FtStepKind_Timed,
  //! Goes on when the test's tick says so, at Select, or after its seconds.
  FtStepKind_Until,
  //! Up and Down set a number, Select takes it.
  FtStepKind_Number,
  //! Select starts a capture of its seconds, which then goes on.
  FtStepKind_Capture,
} FtStepKind;

typedef struct FtStep {
  //! Short name, in the log.
  const char *name;
  //! What to do.
  const char *text;
  uint16_t seconds;
  uint8_t kind;
  //! The test's own.
  int16_t arg;
} FtStep;

typedef struct FtRun FtRun;

typedef struct FtTest {
  const char *slug;
  const char *title;
  //! The menu's subtitle: how long, what it needs.
  const char *about;
  const FtStep *steps;
  uint8_t num_steps;
  uint32_t log_size;
  //! The PPG trace's file, 0 for none.
  uint32_t trace_size;
  void (*begin)(FtRun *r);
  //! A step starts: r->step.
  void (*step)(FtRun *r);
  //! Each second. @return true to end an Until step.
  bool (*tick)(FtRun *r);
  //! Up or Down on a step that is not a number. @return whether it was taken.
  bool (*button)(FtRun *r, ButtonId button);
  //! A number taken.
  void (*number)(FtRun *r, int32_t value);
  //! A capture's seconds are over.
  void (*captured)(FtRun *r);
  //! A wrist beat-to-beat interval, ms.
  void (*ppi)(FtRun *r, uint16_t ms, uint8_t confidence);
  //! A strap RR interval, ms.
  void (*rr)(FtRun *r, uint16_t ms);
  //! The test ends, finished or stopped: write the results, r->result and r->summary.
  void (*finish)(FtRun *r);
} FtTest;

typedef struct FtSensors {
  // Wrist
  HRMSessionRef hrm;
  HRMFeature hrm_features;
  uint8_t wrist_bpm;
  uint8_t wrist_q;
  uint64_t wrist_at_ms;
  uint32_t ppis;
  // Strap
  bool strap;
  uint32_t rr_cursor;
  uint64_t strap_reading_ms;
  uint32_t strap_readings;
  // Others
  bool gnss;
  uint32_t gnss_cursor;
  bool compass;
  bool accel;
  bool tap;
  bool gauge_held;
  uint32_t notifications;
} FtSensors;

#define FT_LIVE_LEN   120
#define FT_RESULT_LEN 200

struct FtRun {
  const FtTest *test;
  uint8_t index;
  uint16_t run_no;
  char name[FT_NAME_LEN];
  uint64_t t0_ms;
  uint64_t step_t0_ms;
  uint8_t step;
  bool capturing;
  uint64_t capture_t0_ms;
  bool finished;
  bool aborted;
  //! The Sport app took over: the run goes on when the field test comes back.
  bool handed_off;
  //! Refresh the screen only this often, in seconds, for the power test: 0 is every second.
  uint8_t quiet_s;
  int32_t number;
  int32_t number_min;
  int32_t number_max;
  int32_t number_step;
  const char *number_unit;

  FtLog log;
  FtFile log_file;
  FtFile trace_file;
  bool tracing;
  uint32_t trace_bytes;

  FtSensors s;

  char live[FT_LIVE_LEN];
  char result[FT_RESULT_LEN];
  char summary[FT_SUMMARY_LEN];

  //! The test's own state, ft_tests_state_size() bytes.
  void *state;
};

// The tests, in the menu's order
extern const FtTest *const g_ft_tests[FT_NUM_TESTS];
size_t ft_tests_state_size(void);
//! The test that hands a run to the Sport app, and comes back to it.
#define FT_TEST_RUN 5

// Engine services for the tests
//! snprintf() for text that may be cut short.
void ft_fmt(char *buf, size_t len, const char *fmt, ...) __attribute__((format(printf, 3, 4)));
uint32_t ft_ms(const FtRun *r);
uint32_t ft_step_ms(const FtRun *r);
void ft_logf(FtRun *r, const char *fmt, ...) __attribute__((format(printf, 2, 3)));
void ft_event(FtRun *r, const char *what, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
void ft_result(FtRun *r, const char *key, const char *fmt, ...)
    __attribute__((format(printf, 3, 4)));
void ft_set_number(FtRun *r, int32_t value, int32_t min, int32_t max, int32_t step,
                   const char *unit);

// Sensors, released when the test ends
void ft_wrist_start(FtRun *r, HRMFeature features);
void ft_wrist_stop(FtRun *r);
//! The wrist's last heart rate, 0 when none came in the last 5 s.
uint8_t ft_wrist_bpm(const FtRun *r, uint8_t *quality);
void ft_strap_start(FtRun *r);
void ft_strap_stop(FtRun *r);
//! The strap's heart rate now, 0 when none; its state and contact as hr_strap's.
uint16_t ft_strap_bpm(FtRun *r, int *state, int *contact);
int ft_gnss_start(FtRun *r);
void ft_gnss_stop(FtRun *r);
void ft_compass_start(FtRun *r);
void ft_compass_stop(FtRun *r);
void ft_accel_start(FtRun *r);
void ft_accel_stop(FtRun *r);
//! Mean of the accelerometer samples since the last call, mg; false without any.
bool ft_accel_mean(int32_t *x, int32_t *y, int32_t *z);
void ft_tap_start(FtRun *r);
void ft_tap_stop(FtRun *r);
uint32_t ft_taps(void);
//! The PPG trace: started by the tests that have a file for it.
void ft_trace_begin(FtRun *r);
//! Launch the Sport app: Run (0) or Walk (1). The field test app is closed by it.
void ft_launch_sport(FtRun *r, uint8_t sport);
//! The state kept across runs.
FtState *ft_state(void);
