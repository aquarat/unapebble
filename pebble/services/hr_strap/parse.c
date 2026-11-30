/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The Heart Rate Measurement (0x2A37) and advertising data, read as the Heart Rate Service and
// the Core Specification Supplement describe them. Pure code, for host tests.

#include <string.h>

#include <pbl/services/hr_strap.h>

#define FLAG_HR_16BIT     0x01U
#define FLAG_CONTACT      0x02U
#define FLAG_CONTACT_SUPP 0x04U
#define FLAG_ENERGY       0x08U
#define FLAG_RR           0x10U
#define HRS_UUID          0x180DU
#define AD_UUID16_SOME    0x02U
#define AD_UUID16_ALL     0x03U
#define AD_NAME_SHORT     0x08U
#define AD_NAME_COMPLETE  0x09U

static uint16_t prv_le16(const uint8_t *p) {
  return (uint16_t)(p[0] | (p[1] << 8));
}

bool hr_strap_parse_measurement(const uint8_t *data, size_t len, HrStrapMeasurement *out) {
  size_t pos = 1;
  uint8_t flags;

  if (len < 2) {
    return false;
  }
  flags = data[0];
  *out = (HrStrapMeasurement){};

  if (flags & FLAG_HR_16BIT) {
    if (len < 3) {
      return false;
    }
    out->bpm = prv_le16(&data[1]);
    pos = 3;
  } else {
    out->bpm = data[1];
    pos = 2;
  }

  if (!(flags & FLAG_CONTACT_SUPP)) {
    out->contact = HrStrapContact_Unsupported;
  } else {
    out->contact = (flags & FLAG_CONTACT) ? HrStrapContact_Yes : HrStrapContact_No;
  }

  if (flags & FLAG_ENERGY) {
    if (len < pos + 2) {
      return false;
    }
    out->has_energy = true;
    out->energy_kj = prv_le16(&data[pos]);
    pos += 2;
  }

  if (flags & FLAG_RR) {
    while (pos + 2 <= len && out->num_rr < sizeof(out->rr) / sizeof(out->rr[0])) {
      const uint16_t rr = prv_le16(&data[pos]);
      pos += 2;
      // 0 is no interval
      if (rr != 0) {
        out->rr[out->num_rr++] = rr;
      }
    }
  }

  return true;
}

bool hr_strap_parse_adv(const uint8_t *data, size_t len, char name[HR_STRAP_NAME_LEN]) {
  bool hrs = false;
  size_t pos = 0;

  while (pos + 1 < len) {
    const size_t field_len = data[pos];
    const uint8_t type = data[pos + 1];
    const uint8_t *v = &data[pos + 2];

    if (field_len == 0 || pos + 1 + field_len > len) {
      break;
    }
    const size_t vlen = field_len - 1;

    switch (type) {
      case AD_UUID16_SOME:
      case AD_UUID16_ALL:
        for (size_t i = 0; i + 1 < vlen; i += 2) {
          if (prv_le16(&v[i]) == HRS_UUID) {
            hrs = true;
          }
        }
        break;
      case AD_NAME_SHORT:
      case AD_NAME_COMPLETE: {
        const size_t n = vlen < HR_STRAP_NAME_LEN - 1 ? vlen : HR_STRAP_NAME_LEN - 1;
        // A complete name wins over a shortened one met earlier
        if (type == AD_NAME_COMPLETE || name[0] == '\0') {
          memcpy(name, v, n);
          name[n] = '\0';
        }
        break;
      }
      default:
        break;
    }
    pos += 1 + field_len;
  }

  return hrs;
}
