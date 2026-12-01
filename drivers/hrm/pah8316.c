/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "pah8316_regs.h"

#include <errno.h>
#include <inttypes.h>
#include <stdio.h>
#include <string.h>

#include <pbl/analytics/analytics.h>
#include <pbl/board.h>
#include <pbl/drivers/hrm.h>
#include <pbl/drivers/hrm/pah8316.h>
#include <pbl/kernel/delay.h>
#include <pbl/kernel/time.h>
#include <pbl/logging/logging.h>
#include <pbl/ppg/ppg.h>
#include <pbl/services/hrm/hrm_manager.h>
#include <pbl/util/math.h>
#include <pbl/util/size.h>

PBL_LOG_MODULE_DEFINE(driver_hrm_pah8316, CONFIG_DRIVER_HRM_LOG_LEVEL);

// Readings outside these are dropped rather than shown as a heart rate
#define HR_MIN_PLAUSIBLE_BPM 30U
#define HR_MAX_PLAUSIBLE_BPM 220U

// The tags of each profile's channels, in the order the driver keeps them
static const uint8_t s_tags_hr[] = {0x08U, 0x18U};
static const uint8_t s_tags_hrv[] = {0x08U};
// Colour A (LED slots 2 and 3) is taken for red and colour B (slots 4 and 5) for infrared; which
// is which is not yet confirmed on a finger
static const uint8_t s_tags_spo2[] = {0x1aU, 0x0bU, 0x1cU, 0x0dU};

static uint32_t s_power_off_ms;
static bool s_trace;
static PAH8316TraceFn s_trace_fn;
static void *s_trace_ctx;

////////////////////////////////////////////////////////////////////////////////
// Registers
////////////////////////////////////////////////////////////////////////////////

static int prv_write(HRMDevice *dev, uint8_t reg, uint8_t val) {
  const uint8_t buf[2] = {reg, val};

  return pbl_i2c_write(&dev->i2c, buf, sizeof(buf));
}

static int prv_read(HRMDevice *dev, uint8_t reg, uint8_t *buf, uint32_t len) {
  return pbl_i2c_write_read(&dev->i2c, &reg, 1U, buf, len);
}

static int prv_run(HRMDevice *dev, const struct pah8316_op *ops, size_t len) {
  uint8_t saved[PAH8316_SAVED_REGS] = {0};
  int ret = 0;

  for (size_t i = 0U; i < len && ret == 0; i++) {
    const struct pah8316_op *op = &ops[i];

    switch (op->kind) {
      case PAH8316_OP_WRITE:
        ret = prv_write(dev, op->reg, op->val);
        break;
      case PAH8316_OP_DELAY:
        pbl_sleep_ms(op->val);
        break;
      case PAH8316_OP_SAVE:
        ret =
            (op->reg < PAH8316_SAVED_REGS) ? prv_read(dev, op->reg, &saved[op->reg], 1U) : -EINVAL;
        break;
      case PAH8316_OP_MODIFY:
        ret = (op->reg < PAH8316_SAVED_REGS)
                  ? prv_write(dev, op->reg, (uint8_t)((saved[op->reg] & op->mask) | op->val))
                  : -EINVAL;
        break;
      default:
        ret = -EINVAL;
        break;
    }
  }

  return ret;
}

////////////////////////////////////////////////////////////////////////////////
// Power
////////////////////////////////////////////////////////////////////////////////

static void prv_power_off(HRMDevice *dev) {
  HRMDeviceState *state = dev->state;

  (void)pbl_intc_disable(&dev->int_irq);
  if (!state->powered) {
    return;
  }

  (void)pbl_regulator_disable(dev->led_supply);
  (void)pbl_regulator_disable(dev->supply);
  state->powered = false;
  s_power_off_ms = (uint32_t)pbl_uptime_ms();
}

// Both supplies on, after at least PAH8316_SUPPLY_OFF_MS off; the regulators wait for them to
// come up
static int prv_power_on(HRMDevice *dev) {
  HRMDeviceState *state = dev->state;
  int ret;

  if (state->powered) {
    return 0;
  }

  const uint32_t off_ms = (uint32_t)pbl_uptime_ms() - s_power_off_ms;
  if (off_ms < PAH8316_SUPPLY_OFF_MS) {
    pbl_sleep_ms(PAH8316_SUPPLY_OFF_MS - off_ms);
  }

  ret = pbl_regulator_enable(dev->supply);
  if (ret != 0) {
    return ret;
  }
  ret = pbl_regulator_enable(dev->led_supply);
  if (ret != 0) {
    (void)pbl_regulator_disable(dev->supply);
    return ret;
  }
  state->powered = true;

  return 0;
}

static int prv_reset(HRMDevice *dev, uint16_t *id) {
  uint8_t buf[2];
  int ret;

  ret = prv_run(dev, pah8316_reset_ops, pah8316_reset_ops_len);
  if (ret == 0) {
    ret = prv_read(dev, PAH8316_B0_PRODUCT_ID, buf, sizeof(buf));
  }
  if (ret == 0) {
    *id = (uint16_t)(buf[0] | (buf[1] << 8));
  }

  return ret;
}

////////////////////////////////////////////////////////////////////////////////
// Samples
////////////////////////////////////////////////////////////////////////////////

static const struct pah8316_profile *prv_profile(PAH8316Profile profile) {
  switch (profile) {
    case PAH8316Profile_HR:
      return &pah8316_profile_hr;
    case PAH8316Profile_HRV:
      return &pah8316_profile_hrv;
    case PAH8316Profile_SpO2:
      return &pah8316_profile_spo2;
    default:
      return nullptr;
  }
}

static const uint8_t *prv_tags(PAH8316Profile profile, size_t *num) {
  switch (profile) {
    case PAH8316Profile_HR:
      *num = PBL_ARRAY_SIZE(s_tags_hr);
      return s_tags_hr;
    case PAH8316Profile_HRV:
      *num = PBL_ARRAY_SIZE(s_tags_hrv);
      return s_tags_hrv;
    case PAH8316Profile_SpO2:
      *num = PBL_ARRAY_SIZE(s_tags_spo2);
      return s_tags_spo2;
    default:
      *num = 0U;
      return nullptr;
  }
}

static size_t prv_take_accel(HRMDeviceState *state) {
  HRMAccelData *acc = hrm_manager_get_accel_data();
  const size_t n = PBL_MIN((size_t)acc->num_samples, PBL_ARRAY_SIZE(state->accel));

  for (size_t i = 0U; i < n; i++) {
    state->accel[i] = (PPGAccelSample){acc->data[i].x, acc->data[i].y, acc->data[i].z};
  }
  hrm_manager_release_accel_data();

  return n;
}

static void prv_trace(HRMDeviceState *state, size_t channels, size_t n) {
  for (size_t ch = 0U; ch < channels; ch++) {
    for (size_t i = 0U; i < n; i += 8U) {
      char line[96];
      size_t len = 0U;
      for (size_t k = i; k < PBL_MIN(n, i + 8U) && len < sizeof(line) - 12U; k++) {
        len += (size_t)snprintf(&line[len], sizeof(line) - len, " %" PRId32, state->samples[ch][k]);
      }
      PBL_LOG_INFO("ppg %" PRIu32 " c%u d%u%s", state->batches, (unsigned int)ch,
                   state->last_dac[ch], line);
    }
  }
}

// Each batch's variation about its trend: the pulse's share of the light, with the sensor's noise;
// and the median of the last batches'
static void prv_note_variation(HRMDeviceState *state, size_t n) {
  uint32_t v[PBL_ARRAY_SIZE(state->variation_ppm)];

  state->variation_ppm[state->variation_pos] = ppg_variation_ppm(state->samples[0], n);
  state->variation_pos =
      (uint8_t)((state->variation_pos + 1U) % PBL_ARRAY_SIZE(state->variation_ppm));

  memcpy(v, state->variation_ppm, sizeof(v));
  for (size_t i = 1U; i < PBL_ARRAY_SIZE(v); i++) {
    for (size_t j = i; j > 0U && v[j - 1U] > v[j]; j--) {
      const uint32_t t = v[j];
      v[j] = v[j - 1U];
      v[j - 1U] = t;
    }
  }
  state->variation_median_ppm = v[PBL_ARRAY_SIZE(v) / 2U];
}

// Below the threshold there is no pulse to measure
static bool prv_has_pulse(const HRMDeviceState *state) {
  return state->variation_median_ppm >= CONFIG_HRM_PAH8316_MIN_PULSE_PPM;
}

static void prv_report_hr(HRMDeviceState *state) {
  PPGHeartRateResult r;

  if (!ppg_hr_get(&state->hr, &r)) {
    return;
  }
  if (!prv_has_pulse(state)) {
    // Nothing on the sensor, or no perfusion: whatever the spectrum's peak, it is noise
    r.bpm = 0U;
    r.quality = 0U;
  }
  state->last_hr = r;

  HRMData data = {.features = HRMFeature_BPM};
  if (r.bpm >= HR_MIN_PLAUSIBLE_BPM && r.bpm <= HR_MAX_PLAUSIBLE_BPM) {
    data.hrm_bpm = (uint8_t)r.bpm;
    data.hrm_confidence = PBL_MIN(r.quality, 100U);
  }
  PBL_LOG_DBG("BPM %u quality %u%s", r.bpm, r.quality, r.motion ? " moving" : "");
  hrm_manager_new_data_cb(&data);
}

static void prv_report_hrv(HRMDeviceState *state) {
  uint16_t ibi[8];
  const size_t n = ppg_hrv_take_intervals(&state->hrv, ibi, PBL_ARRAY_SIZE(ibi));
  const uint8_t confidence = state->last_hr.quality;

  for (size_t i = 0U; i < n; i++) {
    HRMData data = {
      .features = HRMFeature_HRV,
      .hrv_ppi_ms = ibi[i],
      .hrv_confidence = confidence,
    };
    hrm_manager_new_data_cb(&data);
  }
}

// The chip's exposure control settles in the first second (the DAC from 255 to its level), when
// the normalised count still steps; and a large change of the DAC later may not normalise
// cleanly either: both restart the estimators' level tracking
static bool prv_dac_jumped(HRMDeviceState *state, const uint8_t *first_dac) {
  bool jumped = false;

  for (size_t ch = 0U; ch < state->channels; ch++) {
    const uint32_t a = state->prev_dac[ch];
    const uint32_t b = first_dac[ch];
    if (a != 0U && (b * 4U > a * 5U || a * 4U > b * 5U)) {
      jumped = true;
    }
    state->prev_dac[ch] = state->last_dac[ch];
  }

  return jumped;
}

static void prv_process(HRMDevice *dev, size_t n, const uint8_t *first_dac) {
  HRMDeviceState *state = dev->state;
  const size_t num_accel = (state->profile == PAH8316Profile_SpO2) ? 0U : prv_take_accel(state);

  if (s_trace) {
    prv_trace(state, state->channels, n);
  }
  const PAH8316TraceFn trace_fn = s_trace_fn;
  if (trace_fn != nullptr) {
    PAH8316TraceBatch b = {
      .batch = state->batches,
      .profile = state->profile,
      .channels = state->channels,
      .n = (uint16_t)n,
      .touch = state->touch_value,
      .num_accel = (uint16_t)num_accel,
      .accel = state->accel,
    };
    for (size_t ch = 0U; ch < state->channels && ch < 4U; ch++) {
      b.samples[ch] = state->samples[ch];
      b.dac[ch] = state->last_dac[ch];
    }
    trace_fn(&b, s_trace_ctx);
  }

  if (state->batches_since_start++ == 0U) {
    for (size_t ch = 0U; ch < state->channels; ch++) {
      state->prev_dac[ch] = state->last_dac[ch];
    }
    return;
  }
  if (prv_dac_jumped(state, first_dac)) {
    ppg_hr_discontinuity(&state->hr);
    ppg_hrv_discontinuity(&state->hrv);
    ppg_spo2_discontinuity(&state->spo2);
  }

  switch (state->profile) {
    case PAH8316Profile_HR:
      // The two photodiodes see the same green light: their sum is the signal
      for (size_t i = 0U; i < n; i++) {
        state->samples[0][i] += state->samples[1][i];
      }
      prv_note_variation(state, n);
      ppg_hr_push_accel(&state->hr, state->accel, num_accel, HRM_MANAGER_ACCEL_RATE_MILLIHZ);
      ppg_hr_push(&state->hr, state->samples[0], n);
      prv_report_hr(state);
      break;
    case PAH8316Profile_HRV:
      prv_note_variation(state, n);
      ppg_hr_push_accel(&state->hr, state->accel, num_accel, HRM_MANAGER_ACCEL_RATE_MILLIHZ);
      ppg_hr_push(&state->hr, state->samples[0], n);
      if (prv_has_pulse(state)) {
        ppg_hrv_push_accel(&state->hrv, state->accel, num_accel);
        ppg_hrv_push(&state->hrv, state->samples[0], n);
      } else {
        // Beats found in noise would be kept for the statistics: nothing until there is a pulse
        ppg_hrv_discontinuity(&state->hrv);
      }
      prv_report_hr(state);
      prv_report_hrv(state);
      break;
    case PAH8316Profile_SpO2: {
      // Red: slots 2 and 3; infrared: slots 4 and 5
      for (size_t i = 0U; i < n; i++) {
        state->samples[0][i] += state->samples[1][i];
        state->samples[2][i] += state->samples[3][i];
      }
      ppg_spo2_push(&state->spo2, state->samples[0], state->samples[2], n);
      PPGSpO2Result r;
      if (ppg_spo2_get(&state->spo2, &r)) {
        state->last_spo2 = r;
      }
      break;
    }
    default:
      break;
  }
}

// Read the FIFO's entries and sort them into the channels by tag
static int prv_read_fifo(HRMDevice *dev, uint16_t count) {
  HRMDeviceState *state = dev->state;
  size_t num_tags;
  const uint8_t *tags = prv_tags(state->profile, &num_tags);
  size_t filled[4] = {0};
  uint8_t first_dac[4] = {0};
  int ret;

  if (tags == nullptr) {
    return -EINVAL;
  }

  count = PBL_MIN(count, (uint16_t)PAH8316_FIFO_MAX_ENTRIES);
  ret = prv_write(dev, PAH8316_B0_FIFO_READ, 1U);
  if (ret == 0) {
    ret = prv_read(dev, PAH8316_B0_FIFO_DATA, state->fifo, count * PAH8316_FIFO_ENTRY_BYTES);
  }
  const int ret2 = prv_write(dev, PAH8316_B0_FIFO_READ, 0U);
  if (ret == 0) {
    ret = ret2;
  }
  if (ret != 0) {
    return ret;
  }

  for (size_t i = 0U; i < count; i++) {
    const struct pah8316_entry e = pah8316_entry_decode(&state->fifo[i * PAH8316_FIFO_ENTRY_BYTES]);
    for (size_t ch = 0U; ch < num_tags; ch++) {
      if (e.tag == tags[ch] && filled[ch] < PAH8316_FIFO_MAX_ENTRIES) {
        const uint32_t v = pah8316_entry_normalized(&e);
        if (filled[ch] == 0U) {
          first_dac[ch] = e.dac;
        }
        state->samples[ch][filled[ch]++] = (int32_t)PBL_MIN(v, (uint32_t)INT32_MAX);
        state->last_dac[ch] = e.dac;
        state->last_raw[ch] = e.adc;
        break;
      }
    }
  }

  size_t n = filled[0];
  for (size_t ch = 1U; ch < num_tags; ch++) {
    n = PBL_MIN(n, filled[ch]);
  }
  if (n > 0U) {
    const uint32_t t0 = pbl_cycle_get_32();
    state->batches++;
    prv_process(dev, n, first_dac);
    state->process_cycles += pbl_cycle_get_32() - t0;
  }

  return 0;
}

static void prv_work(struct pbl_work *work) {
  HRMDevice *dev = HRM;
  HRMDeviceState *state = dev->state;
  uint8_t status[2], flags, buf[2];
  const uint32_t t0 = pbl_cycle_get_32();
  int ret;

  if (!state->powered || state->profile == PAH8316Profile_None) {
    return;
  }

  ret = prv_write(dev, PAH8316_BANK, 0U);
  if (ret == 0) {
    ret = prv_read(dev, PAH8316_B0_INT_STATUS, status, sizeof(status));
  }
  if (ret == 0) {
    ret = prv_read(dev, PAH8316_B0_INT_FLAGS, &flags, 1U);
  }
  if (ret == 0) {
    ret = prv_read(dev, PAH8316_B0_TOUCH, buf, sizeof(buf));
    state->touch_value = (uint16_t)(buf[0] | (buf[1] << 8));
  }
  if (ret == 0 && (flags & PAH8316_INT_FIFO) != 0U) {
    ret = prv_read(dev, PAH8316_B0_FIFO_COUNT, buf, sizeof(buf));
    if (ret == 0) {
      const uint16_t count = (uint16_t)(buf[0] | (buf[1] << 8));
      ret = (count != 0U) ? prv_read_fifo(dev, count) : 0;
    }
  }
  // Clear the interrupt
  if (ret == 0) {
    ret = prv_write(dev, PAH8316_B0_INT_STATUS, 0U);
  }
  if (ret == 0) {
    ret = prv_write(dev, PAH8316_B0_INT_FLAGS, flags);
  }
  if (ret != 0) {
    state->fifo_errors++;
    PBL_LOG_WRN("Reading the sensor failed (%d)", ret);
  }
  state->work_cycles += pbl_cycle_get_32() - t0;
}

static void prv_irq_handler(void *arg) {
  HRMDeviceState *state = HRM->state;

  state->irqs++;
  pbl_work_submit(&pbl_sys_workq, &state->work);
}

static void prv_stop(HRMDevice *dev) {
  HRMDeviceState *state = dev->state;

  (void)pbl_intc_disable(&dev->int_irq);
  if (state->powered) {
    (void)prv_run(dev, pah8316_stop_ops, pah8316_stop_ops_len);
  }
  prv_power_off(dev);
  state->profile = PAH8316Profile_None;
}

static int prv_start(HRMDevice *dev, PAH8316Profile profile) {
  HRMDeviceState *state = dev->state;
  const struct pah8316_profile *p = prv_profile(profile);
  int ret;

  if (p == nullptr) {
    return -EINVAL;
  }

  prv_stop(dev);

  ret = prv_power_on(dev);
  if (ret == 0) {
    ret = prv_run(dev, p->start, p->start_len);
  }
  if (ret != 0) {
    PBL_LOG_ERR("Starting the %s profile failed (%d)", p->name, ret);
    prv_power_off(dev);
    return ret;
  }

  state->profile = profile;
  state->channels = p->channels;
  state->batches_since_start = 0U;
  memset(state->prev_dac, 0, sizeof(state->prev_dac));
  memset(state->variation_ppm, 0, sizeof(state->variation_ppm));
  state->variation_pos = 0U;
  state->variation_median_ppm = 0U;
  state->enabled_since_ms = (uint32_t)pbl_uptime_ms();
  ppg_hr_init(&state->hr, p->rate_mhz);
  ppg_hrv_init(&state->hrv, p->rate_mhz);
  ppg_spo2_init(&state->spo2, p->rate_mhz);
  state->last_hr = (PPGHeartRateResult){0};
  state->last_spo2 = (PPGSpO2Result){0};

  ret = pbl_intc_enable(&dev->int_irq);
  if (ret != 0) {
    PBL_LOG_ERR("Could not enable the interrupt (%d)", ret);
    prv_stop(dev);
    return ret;
  }
  // An edge before the interrupt was enabled would otherwise be lost
  if (pbl_gpio_get(&dev->int_input) == 1) {
    pbl_work_submit(&pbl_sys_workq, &state->work);
  }

  PBL_LOG_DBG("Started the %s profile", p->name);
  return 0;
}

////////////////////////////////////////////////////////////////////////////////
// HRM interface
////////////////////////////////////////////////////////////////////////////////

void hrm_init(HRMDevice *dev) {
  HRMDeviceState *state = dev->state;
  int ret;

  pbl_work_init(&state->work, prv_work);
  state->scene = HRMActivityScene_Default;

  ret = pbl_device_init(&dev->supply->dev);
  if (ret == 0) {
    ret = pbl_device_init(&dev->led_supply->dev);
  }
  if (ret == 0) {
    ret = pbl_device_init(&dev->int_irq.intc->dev);
  }
  if (ret == 0) {
    ret = pbl_gpio_configure(&dev->int_input, PBL_GPIO_INPUT);
  }
  if (ret == 0) {
    ret = pbl_intc_request(&dev->int_irq, prv_irq_handler, nullptr);
  }
  if (ret == 0) {
    (void)pbl_intc_disable(&dev->int_irq);
    ret = prv_power_on(dev);
  }
  if (ret == 0) {
    ret = prv_reset(dev, &state->product_id);
  }
  if (ret == 0 && state->product_id != PAH8316_PRODUCT_ID) {
    ret = -ENODEV;
  }
  // Off until the HRM manager asks for it
  if (state->powered) {
    (void)prv_run(dev, pah8316_stop_ops, pah8316_stop_ops_len);
  }
  prv_power_off(dev);

  if (ret != 0) {
    PBL_LOG_ERR("PAH8316 not found (%d, product 0x%04x)", ret, state->product_id);
    PBL_ANALYTICS_ADD(drv_init_fail_flags, PBL_ANALYTICS_DRV_INIT_FAIL_HRM);
    return;
  }

  PBL_LOG_INFO("PAH8316 at 0x%02x, product 0x%04x", dev->i2c.addr, state->product_id);
  state->initialized = true;
}

bool hrm_enable(HRMDevice *dev, HRMFeature features, bool low_latency) {
  HRMDeviceState *state = dev->state;

  (void)low_latency; // Every profile delivers a batch a second
  if (!state->initialized) {
    return false;
  }

  // SpO2 is never offered to the manager (no CONFIG_HRM_SPO2): BPM and HRV are on the green path
  const PAH8316Profile profile =
      (features & HRMFeature_HRV) ? PAH8316Profile_HRV : PAH8316Profile_HR;

  if (prv_start(dev, profile) != 0) {
    return false;
  }

  state->features = features;
  state->enabled = true;
  return true;
}

void hrm_disable(HRMDevice *dev) {
  HRMDeviceState *state = dev->state;

  if (state->initialized) {
    prv_stop(dev);
  }
  state->enabled = false;
  state->features = 0;
}

bool hrm_is_enabled(HRMDevice *dev) {
  return dev->state->enabled;
}

void hrm_set_activity_scene(HRMDevice *dev, HRMActivityScene scene) {
  // The algorithm finds the motion from the accelerometer; the scene is kept for the shell
  dev->state->scene = scene;
}

////////////////////////////////////////////////////////////////////////////////
// Status and trace, for tests and tools
////////////////////////////////////////////////////////////////////////////////

void pah8316_get_status(PAH8316Status *out) {
  const HRMDeviceState *state = HRM->state;

  *out = (PAH8316Status){
    .initialized = state->initialized,
    .powered = state->powered,
    .profile = state->profile,
    .touch = state->touch_value,
    .variation_ppm = state->variation_median_ppm,
    .hr = state->last_hr,
    .dac = {state->last_dac[0], state->last_dac[1]},
    .batches = state->batches,
    .errors = state->fifo_errors,
  };
}

bool pah8316_get_hrv_stats(PPGHrvStats *out) {
  return ppg_hrv_stats(&HRM->state->hrv, out);
}

void pah8316_set_trace_sink(PAH8316TraceFn fn, void *context) {
  if (fn != nullptr) {
    s_trace_ctx = context;
  }
  s_trace_fn = fn;
}

////////////////////////////////////////////////////////////////////////////////
// Shell
////////////////////////////////////////////////////////////////////////////////

#ifdef CONFIG_HRM_PAH8316_SHELL
#include <stdlib.h>

#include <pbl/services/hrm/hrm_manager_private.h>
#include <pbl/shell/shell.h>

static const char *const s_profile_names[] = {"off", "hr", "hrv", "spo2"};

static int prv_cmd_status(const struct pbl_shell *sh, size_t argc, char **argv) {
  HRMDeviceState *state = HRM->state;

  pbl_shell_print(sh, "product 0x%04x, %s, %s, profile %s, scene %u", state->product_id,
                  state->initialized ? "found" : "not found", state->powered ? "powered" : "off",
                  s_profile_names[state->profile], state->scene);
  pbl_shell_print(sh, "interrupts %" PRIu32 ", batches %" PRIu32 ", errors %" PRIu32 ", touch %u",
                  state->irqs, state->batches, state->fifo_errors, state->touch_value);
  if (state->batches > 0U) {
    const uint64_t per_us = pbl_cycles_per_sec() / 1000000U;
    pbl_shell_print(sh, "per batch: %" PRIu32 " us of work, %" PRIu32 " us of it the algorithms",
                    (uint32_t)(state->work_cycles / per_us / state->batches),
                    (uint32_t)(state->process_cycles / per_us / state->batches));
  }
  for (size_t ch = 0U; ch < state->channels; ch++) {
    pbl_shell_print(sh, "channel %u: LED DAC %u, ADC %" PRIu32, (unsigned int)ch,
                    state->last_dac[ch], state->last_raw[ch]);
  }
  pbl_shell_print(sh, "heart rate %u bpm, quality %u%s; variation %" PRIu32 " ppm (pulse from %u)",
                  state->last_hr.bpm, state->last_hr.quality,
                  state->last_hr.motion ? ", moving" : "", state->variation_median_ppm,
                  CONFIG_HRM_PAH8316_MIN_PULSE_PPM);
  return 0;
}

static HRMSessionRef s_run_session = HRM_INVALID_SESSION_REF;

static void prv_run_cb(PebbleHRMEvent *event, void *context) {
}

// A live subscriber, as a workout's: the sensor stays on and reports every second
static int prv_cmd_run(const struct pbl_shell *sh, size_t argc, char **argv) {
  if (argc < 2 || strcmp(argv[1], "stop") == 0) {
    sys_hrm_manager_unsubscribe(s_run_session);
    s_run_session = HRM_INVALID_SESSION_REF;
    return 0;
  }

  HRMFeature features;
  if (strcmp(argv[1], "hr") == 0) {
    features = HRMFeature_BPM;
  } else if (strcmp(argv[1], "hrv") == 0) {
    features = HRMFeature_BPM | HRMFeature_HRV;
  } else {
    pbl_shell_error(sh, "hr, hrv or stop");
    return -EINVAL;
  }
  const long minutes = (argc > 2) ? strtol(argv[2], nullptr, 10) : 5;
  if (minutes <= 0 || minutes > 60) {
    pbl_shell_error(sh, "minutes: 1 to 60");
    return -EINVAL;
  }

  sys_hrm_manager_unsubscribe(s_run_session);
  s_run_session = hrm_manager_subscribe_with_callback(
      INSTALL_ID_INVALID, 1U, (uint16_t)(minutes * 60), features, false, prv_run_cb, nullptr);
  pbl_shell_print(sh, "Sampling %s for %ld min", argv[1], minutes);
  return 0;
}

static int prv_cmd_hrv(const struct pbl_shell *sh, size_t argc, char **argv) {
  HRMDeviceState *state = HRM->state;
  PPGHrvStats stats;
  const bool enough = ppg_hrv_stats(&state->hrv, &stats);
  pbl_shell_print(sh,
                  "intervals %u, mean %u ms, SDNN %u ms, RMSSD %u ms, rejected %u%%, quality %u%s",
                  stats.intervals, stats.mean_ms, stats.sdnn_ms, stats.rmssd_ms, stats.rejected_pct,
                  stats.quality, enough ? "" : " (too few intervals)");
  return 0;
}

static const struct pbl_shell *s_spo2_sh;

static void prv_spo2_done(struct pbl_work *work) {
  HRMDevice *dev = HRM;
  HRMDeviceState *state = dev->state;
  const struct pbl_shell *sh = s_spo2_sh;

  s_spo2_sh = nullptr;
  if (state->profile == PAH8316Profile_SpO2) {
    prv_stop(dev);
  }
  if (sh == nullptr) {
    return;
  }

  const PPGSpO2Result *r = &state->last_spo2;
  pbl_shell_print(sh, "EXPERIMENTAL, UNCALIBRATED: not a medical measurement");
  if (r->quality < 50U || r->percent_uncalibrated == 0U) {
    pbl_shell_print(sh, "No usable reading: quality %u (R %u.%03u)", r->quality, r->r_milli / 1000U,
                    r->r_milli % 1000U);
  } else {
    pbl_shell_print(sh, "R %u.%03u, SpO2 about %u%% (uncalibrated), quality %u", r->r_milli / 1000U,
                    r->r_milli % 1000U, r->percent_uncalibrated, r->quality);
  }
  for (size_t ch = 0U; ch < 4U; ch++) {
    pbl_shell_print(sh, "channel %u (tag 0x%02x): LED DAC %u, ADC %" PRIu32, (unsigned int)ch,
                    s_tags_spo2[ch], state->last_dac[ch], state->last_raw[ch]);
  }
  pbl_shell_cmd_done(sh, 0);
}

static PBL_DELAYED_WORK_DEFINE(s_spo2_work, prv_spo2_done);

static int prv_cmd_spo2(const struct pbl_shell *sh, size_t argc, char **argv) {
  HRMDevice *dev = HRM;
  HRMDeviceState *state = dev->state;
  const long seconds = (argc > 1) ? strtol(argv[1], nullptr, 10) : 30;

  if (!state->initialized) {
    pbl_shell_error(sh, "No sensor");
    return -ENODEV;
  }
  if (state->enabled || s_spo2_sh != nullptr) {
    pbl_shell_error(sh, "The sensor is in use");
    return -EBUSY;
  }
  if (seconds < 10 || seconds > 120) {
    pbl_shell_error(sh, "seconds: 10 to 120");
    return -EINVAL;
  }

  int ret = prv_start(dev, PAH8316Profile_SpO2);
  if (ret != 0) {
    return ret;
  }
  s_spo2_sh = sh;
  (void)pbl_delayed_work_schedule(&pbl_sys_workq, &s_spo2_work, PBL_SEC(seconds));
  return -EINPROGRESS;
}

static int prv_cmd_trace(const struct pbl_shell *sh, size_t argc, char **argv) {
  if (argc > 1) {
    s_trace = (strcmp(argv[1], "on") == 0);
  }
  pbl_shell_print(sh, "trace %s", s_trace ? "on" : "off");
  return 0;
}

static const struct pbl_shell_cmd sub_ppg[] = {
  PBL_SHELL_CMD(status, nullptr, "Sensor state and the last reading", prv_cmd_status),
  PBL_SHELL_CMD(run, nullptr, "hr|hrv [min], or stop: sample continuously", prv_cmd_run),
  PBL_SHELL_CMD(hrv, nullptr, "HRV statistics of the intervals kept", prv_cmd_hrv),
  PBL_SHELL_CMD(spo2, nullptr, "[s] Experimental, uncalibrated SpO2 while the sensor is idle",
                prv_cmd_spo2),
  PBL_SHELL_CMD(trace, nullptr, "on/off: log every sample", prv_cmd_trace),
  PBL_SHELL_SUBCMD_SET_END,
};

PBL_SHELL_CMD_REGISTER(ppg, sub_ppg, "PAH8316 optical sensor", nullptr);
#endif
