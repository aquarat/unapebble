/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stdbool.h>
#include <stdint.h>

#include <pbl/drivers/gpio.h>
#include <pbl/drivers/hrm.h>
#include <pbl/drivers/i2c.h>
#include <pbl/drivers/intc.h>
#include <pbl/drivers/regulator.h>
#include <pbl/kernel/work.h>
#include <pbl/ppg/ppg.h>

/**
 * @defgroup drivers_hrm_pah8316 PixArt PAH8316
 * @ingroup drivers_hrm
 * @brief @ref drivers_hrm implementation for the PixArt PAH8316 optical sensor.
 *
 * The sensor and its LEDs have their own supplies, which the driver switches on only while the
 * HRM manager has it enabled. The chip adjusts its LED current itself and reports it with each
 * sample; the driver reads its FIFO on the data-ready interrupt and runs the open algorithms of
 * @ref lib_ppg on the samples: heart rate at 20 Hz on the green LEDs, beat-to-beat intervals at
 * 25 Hz on one green LED when HRV is asked for, and, only as an experiment from the shell, SpO2
 * at 25 Hz on the red and infrared LEDs.
 *
 * @code{.c}
 * static HRMDeviceState s_hrm_state;
 * static HRMDevice s_hrm = {
 *   .state = &s_hrm_state,
 *   .i2c = PBL_I2C_DEV(&dt_i2c2, 0x40),
 *   .int_irq = PBL_IRQ_SPEC(&dt_gpiof_intc, 12, PBL_IRQ_TYPE_EDGE_RISING),
 *   .int_input = PBL_GPIO(&dt_gpiof, 12, PBL_GPIO_PULL_DOWN),
 *   .supply = &dt_ppg_ldo,
 *   .led_supply = &dt_vled_ldo,
 * };
 * HRMDevice *const HRM = &s_hrm;
 * @endcode
 * @{
 */

/** @brief Register profiles of the sensor. */
typedef enum {
  /** Off. */
  PAH8316Profile_None = 0,
  /** Heart rate: 20 Hz, both green LEDs. */
  PAH8316Profile_HR,
  /** Beat-to-beat intervals: 25 Hz, one green LED. */
  PAH8316Profile_HRV,
  /** SpO2 (experimental): 25 Hz, red and infrared. */
  PAH8316Profile_SpO2,
} PAH8316Profile;

/** @brief Most FIFO entries read at once: four channels for 1 s at 25 Hz. */
#define PAH8316_FIFO_MAX_ENTRIES 100U

/** @cond INTERNAL_HIDDEN */
typedef struct HRMDeviceState {
  bool initialized;
  bool enabled;
  bool powered;
  uint16_t product_id;
  PAH8316Profile profile;
  HRMFeature features;
  HRMActivityScene scene;
  struct pbl_work work;
  volatile bool irq_pending;
  uint32_t irqs;
  uint32_t batches;
  uint32_t fifo_errors;
  uint64_t work_cycles;
  uint64_t process_cycles;
  uint32_t enabled_since_ms;
  uint16_t touch_value;
  uint8_t last_dac[4];
  uint8_t prev_dac[4];
  uint32_t batches_since_start;
  uint32_t variation_ppm[8];
  uint8_t variation_pos;
  uint32_t variation_median_ppm;
  uint32_t last_raw[4];
  uint8_t channels;
  uint8_t fifo[PAH8316_FIFO_MAX_ENTRIES * 5U];
  int32_t samples[4][PAH8316_FIFO_MAX_ENTRIES];
  PPGAccelSample accel[64];
  PPGHeartRate hr;
  PPGHrv hrv;
  PPGSpO2 spo2;
  PPGHeartRateResult last_hr;
  PPGSpO2Result last_spo2;
  uint32_t reported_ms;
} HRMDeviceState;
/** @endcond */

/** @brief PAH8316 device. */
typedef const struct HRMDevice {
  /** Driver runtime state. */
  HRMDeviceState *state;
  /** I2C device. */
  struct pbl_i2c_dev i2c;
  /** Data-ready interrupt (INT1). */
  struct pbl_irq_spec int_irq;
  /** Data-ready input. */
  struct pbl_gpio int_input;
  /** Sensor supply. */
  const struct pbl_regulator *supply;
  /** LED supply. */
  const struct pbl_regulator *led_supply;
} HRMDevice;

/** @brief What the driver sees now, for tests and tools. */
typedef struct PAH8316Status {
  bool initialized;
  bool powered;
  PAH8316Profile profile;
  /** The chip's touch value, read with each batch. */
  uint16_t touch;
  /** Median variation of the last batches about their trend, ppm of the level. */
  uint32_t variation_ppm;
  /** The last heart rate estimate: 0 bpm while there is no pulse (the pulse gate). */
  PPGHeartRateResult hr;
  /** LED DAC of the first two channels. */
  uint8_t dac[2];
  uint32_t batches;
  uint32_t errors;
} PAH8316Status;

/** @brief Get the driver's state. */
void pah8316_get_status(PAH8316Status *out);

/**
 * @brief HRV statistics of the intervals the driver's estimator keeps.
 * @return whether there are enough intervals for them.
 */
bool pah8316_get_hrv_stats(PPGHrvStats *out);

/** @brief A batch of samples as read, for a trace. */
typedef struct PAH8316TraceBatch {
  uint32_t batch;
  PAH8316Profile profile;
  uint8_t channels;
  /** Samples a channel. */
  uint16_t n;
  /** Normalised samples, by channel, before the channels are summed. */
  const int32_t *samples[4];
  uint8_t dac[4];
  uint16_t touch;
  /** Accelerometer samples given to the algorithms with the batch. */
  uint16_t num_accel;
  const PPGAccelSample *accel;
} PAH8316TraceBatch;

/** @brief Receives each batch, on the system work queue: it must be quick. */
typedef void (*PAH8316TraceFn)(const PAH8316TraceBatch *batch, void *context);

/** @brief Set, or with NULL clear, the receiver of every batch. */
void pah8316_set_trace_sink(PAH8316TraceFn fn, void *context);

/** @} */
