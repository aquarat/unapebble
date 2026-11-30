/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#pragma once

#include <stddef.h>
#include <stdint.h>

// The PAH8316's registers, as far as they were observed on the bus of a UNA Watch (no datasheet
// is public): docs/boards/unawatch/hardware.md, section 2.7.2. Registers are banked; a write of
// the bank number to PAH8316_BANK selects one.

#define PAH8316_BANK 0x7FU

// Bank 0
#define PAH8316_B0_PRODUCT_ID   0x00U // 2 bytes, little endian: 0x8311
#define PAH8316_B0_FRAME_PERIOD 0x03U // 2 bytes, in 1/32000 s: 1600 at 20 Hz, 1280 at 25 Hz
#define PAH8316_B0_START        0x07U // 1 starts the frames
#define PAH8316_B0_INT_STATUS   0x2FU // 2 bytes, written 0 to clear
#define PAH8316_B0_INT_FLAGS    0x30U // written back to clear; 0x08 the FIFO reached its level
#define PAH8316_B0_FIFO_LEVEL   0x35U // 2 bytes: entries that raise the interrupt
#define PAH8316_B0_TOUCH        0x38U // 2 bytes, the touch detector's value
#define PAH8316_B0_FIFO_COUNT   0x44U // 2 bytes: entries in the FIFO
#define PAH8316_B0_FIFO_READ    0x7AU // 1 while the FIFO is read
#define PAH8316_B0_FIFO_DATA    0x7BU // the FIFO's port

#define PAH8316_PRODUCT_ID 0x8311U
#define PAH8316_INT_FIFO   0x08U

// A FIFO entry: the LED current (DAC) of the sample, the channel's tag, the 24-bit ADC count
#define PAH8316_FIFO_ENTRY_BYTES 5U
// Tags: bit 3 set, bit 4 the photodiode, bits 2:0 the LED slot (0 green)
#define PAH8316_TAG_SLOT(tag) ((uint8_t)((tag) & 0x07U))
#define PAH8316_TAG_PD(tag)   ((uint8_t)(((tag) >> 4) & 0x01U))

// Power: the supplies come up in 10 ms; off at least 20 ms before they come on again
#define PAH8316_SUPPLY_OFF_MS 20U

/** @brief One FIFO entry, decoded. */
struct pah8316_entry {
  uint8_t dac;
  uint8_t tag;
  uint32_t adc;
};

static inline struct pah8316_entry pah8316_entry_decode(const uint8_t *p) {
  return (struct pah8316_entry){
    .dac = p[0],
    .tag = p[1],
    .adc = (uint32_t)p[2] | ((uint32_t)p[3] << 8) | ((uint32_t)p[4] << 16),
  };
}

// The count normalised to full LED current, so that the chip's own exposure control, which
// changes the DAC from sample to sample, does not step the signal: adc * 256 / dac. A DAC of 0
// (LED off) gives the count unchanged.
static inline uint32_t pah8316_entry_normalized(const struct pah8316_entry *e) {
  if (e->dac == 0U) {
    return e->adc;
  }
  return (uint32_t)(((uint64_t)e->adc * 256U) / e->dac);
}

// Register sequences: tables of operations
enum pah8316_op_kind {
  PAH8316_OP_WRITE = 0,
  PAH8316_OP_DELAY,
  // Read a register of bank 4 and keep it
  PAH8316_OP_SAVE,
  // Write (kept value & mask) | value to it
  PAH8316_OP_MODIFY,
};

struct pah8316_op {
  uint8_t kind;
  uint8_t reg;
  uint8_t val;
  uint8_t mask;
};

#define PAH8316_WRITE(r, v)     {PAH8316_OP_WRITE, (r), (v), 0U}
#define PAH8316_BANK_SEL(b)     {PAH8316_OP_WRITE, PAH8316_BANK, (b), 0U}
#define PAH8316_DELAY(ms)       {PAH8316_OP_DELAY, 0U, (ms), 0U}
#define PAH8316_SAVE(r)         {PAH8316_OP_SAVE, (r), 0U, 0U}
#define PAH8316_MODIFY(r, v, m) {PAH8316_OP_MODIFY, (r), (v), (m)}

// The bank 4 registers the start sequences read and modify, at 0x00 to 0x28
#define PAH8316_SAVED_REGS 0x29U

/** @brief A register profile. */
struct pah8316_profile {
  const char *name;
  const struct pah8316_op *start;
  size_t start_len;
  uint32_t rate_mhz;
  uint8_t channels;
};

extern const struct pah8316_op pah8316_reset_ops[];
extern const size_t pah8316_reset_ops_len;
extern const struct pah8316_op pah8316_stop_ops[];
extern const size_t pah8316_stop_ops_len;
extern const struct pah8316_profile pah8316_profile_hr;
extern const struct pah8316_profile pah8316_profile_hrv;
extern const struct pah8316_profile pah8316_profile_spo2;
