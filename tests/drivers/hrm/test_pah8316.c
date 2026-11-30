/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "pah8316_regs.h"

#include <string.h>

#include <clar.h>

void test_pah8316__initialize(void) {
}

// FIFO entries as read on a watch: the heart rate profile's two channels, then the SpO2 one's
void test_pah8316__entry(void) {
  static const uint8_t green[] = {0x5d, 0x08, 0x28, 0x54, 0x06};
  static const uint8_t pd1[] = {0x5d, 0x18, 0xb5, 0x00, 0x08};
  struct pah8316_entry e = pah8316_entry_decode(green);

  cl_assert_equal_i(e.dac, 93);
  cl_assert_equal_i(e.tag, 0x08);
  cl_assert_equal_i(e.adc, 414760);
  cl_assert_equal_i(PAH8316_TAG_SLOT(e.tag), 0);
  cl_assert_equal_i(PAH8316_TAG_PD(e.tag), 0);
  // As PixArt's driver delivered it for this entry
  cl_assert_equal_i(pah8316_entry_normalized(&e), 1141704);

  e = pah8316_entry_decode(pd1);
  cl_assert_equal_i(e.adc, 524469);
  cl_assert_equal_i(PAH8316_TAG_PD(e.tag), 1);
  cl_assert_equal_i(pah8316_entry_normalized(&e), 1443699);

  e = (struct pah8316_entry){.dac = 255, .tag = 0x1a, .adc = 383772};
  cl_assert_equal_i(PAH8316_TAG_SLOT(e.tag), 2);
  cl_assert_equal_i(pah8316_entry_normalized(&e), 385276);
  e.dac = 0;
  cl_assert_equal_i(pah8316_entry_normalized(&e), 383772);
}

// The 24-bit count at full scale and the lowest DAC still fit an int32_t sample
void test_pah8316__normalized_range(void) {
  const struct pah8316_entry e = {.dac = 1, .tag = 0x08, .adc = 0xffffff};

  cl_assert_equal_i(pah8316_entry_normalized(&e), 0xffffffU * 256U);
}

// Run a sequence on a model of the chip's banked registers
static uint8_t s_regs[8][256];

static void prv_run(const struct pah8316_op *ops, size_t len) {
  uint8_t bank = 0;
  uint8_t saved[PAH8316_SAVED_REGS] = {0};

  for (size_t i = 0; i < len; i++) {
    const struct pah8316_op *op = &ops[i];
    switch (op->kind) {
      case PAH8316_OP_WRITE:
        if (op->reg == PAH8316_BANK) {
          cl_assert(op->val < 8);
          bank = op->val;
        } else {
          s_regs[bank][op->reg] = op->val;
        }
        break;
      case PAH8316_OP_DELAY:
        cl_assert(op->val <= 20);
        break;
      case PAH8316_OP_SAVE:
        cl_assert_equal_i(bank, 4);
        cl_assert(op->reg < PAH8316_SAVED_REGS);
        saved[op->reg] = s_regs[bank][op->reg];
        break;
      case PAH8316_OP_MODIFY:
        cl_assert_equal_i(bank, 4);
        cl_assert(op->reg < PAH8316_SAVED_REGS);
        s_regs[bank][op->reg] = (uint8_t)((saved[op->reg] & op->mask) | op->val);
        break;
      default:
        cl_fail("unknown operation");
    }
  }
}

static void prv_check_profile(const struct pah8316_profile *p, uint16_t period, uint16_t level) {
  memset(s_regs, 0, sizeof(s_regs));
  // The per-chip values of the watch recorded
  static const uint8_t chip_regs[] = {0x00, 0x03, 0x06, 0x09, 0x0c, 0x0f, 0x12,
                                      0x16, 0x19, 0x1c, 0x1f, 0x22, 0x25, 0x28};
  for (size_t i = 0; i < sizeof(chip_regs); i++) {
    s_regs[4][chip_regs[i]] = 0x96;
  }

  prv_run(p->start, p->start_len);

  // The last write starts the frames, in bank 0
  const struct pah8316_op *last = &p->start[p->start_len - 1];
  cl_assert_equal_i(last->kind, PAH8316_OP_WRITE);
  cl_assert_equal_i(last->reg, PAH8316_B0_START);
  cl_assert_equal_i(s_regs[0][PAH8316_B0_START], 1);
  cl_assert_equal_i(
      s_regs[0][PAH8316_B0_FRAME_PERIOD] | (s_regs[0][PAH8316_B0_FRAME_PERIOD + 1] << 8), period);
  cl_assert_equal_i(s_regs[0][PAH8316_B0_FIFO_LEVEL] | (s_regs[0][PAH8316_B0_FIFO_LEVEL + 1] << 8),
                    level);
  // 32 kHz frame clock
  cl_assert_equal_i(32000000U / period, p->rate_mhz);

  // On the chip recorded, the modified registers end as observed
  cl_assert_equal_i(s_regs[4][0x00], 0xb6);
  cl_assert_equal_i(s_regs[4][0x03], 0x96);
  cl_assert_equal_i(s_regs[4][0x12], 0x86);
  cl_assert_equal_i(s_regs[4][0x28], 0x86);
}

void test_pah8316__profiles(void) {
  // A batch a second: entries = channels x rate
  prv_check_profile(&pah8316_profile_hr, 1600, 40);
  cl_assert_equal_i(pah8316_profile_hr.channels, 2);
  prv_check_profile(&pah8316_profile_hrv, 1280, 25);
  cl_assert_equal_i(pah8316_profile_hrv.channels, 1);
  prv_check_profile(&pah8316_profile_spo2, 1280, 100);
  cl_assert_equal_i(pah8316_profile_spo2.channels, 4);
  cl_assert(100 * PAH8316_FIFO_ENTRY_BYTES <= 500);
}

void test_pah8316__reset_and_stop(void) {
  // The reset holds the chip in reset (bank 3, 0x01 = 1), then releases it and waits
  memset(s_regs, 0, sizeof(s_regs));
  prv_run(pah8316_reset_ops, pah8316_reset_ops_len);
  cl_assert_equal_i(s_regs[3][0x01], 0);
  cl_assert_equal_i(pah8316_reset_ops[pah8316_reset_ops_len - 1].reg, PAH8316_BANK);
  cl_assert_equal_i(pah8316_reset_ops[pah8316_reset_ops_len - 1].val, 0);

  // The stop leaves it held in reset
  prv_run(pah8316_stop_ops, pah8316_stop_ops_len);
  cl_assert_equal_i(s_regs[3][0x01], 1);
}
