/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include "pair.h"

#include <inttypes.h>
#include <stdio.h>
#include <string.h>

// $PAIR010's request types
#define REQ_EPO      0
#define REQ_TIME     1
#define REQ_LOCATION 2

static bool prv_int(const char *s, int64_t *out) {
  int64_t v = 0;
  bool neg = false;

  if (*s == '-') {
    neg = true;
    s++;
  }
  if (*s == '\0') {
    return false;
  }
  for (; *s != '\0'; s++) {
    if (*s < '0' || *s > '9' || v > INT32_MAX) {
      return false;
    }
    v = v * 10 + (*s - '0');
  }
  *out = neg ? -v : v;

  return true;
}

bool pair_parse_request(char *const *fields, int n, struct pbl_gnss_assist_request *req) {
  int64_t type;
  int64_t sys;
  int64_t week;
  int64_t tow;

  if (n < 3 || strcmp(fields[0], "PAIR010") != 0 || !prv_int(fields[1], &type) ||
      !prv_int(fields[2], &sys)) {
    return false;
  }

  *req = (struct pbl_gnss_assist_request){0};
  switch (type) {
    case REQ_TIME:
      req->type = PBL_GNSS_ASSIST_TIME;
      return true;
    case REQ_LOCATION:
      req->type = PBL_GNSS_ASSIST_POSITION;
      return true;
    case REQ_EPO:
      // The week and the time of week, in seconds, it wants them for
      if (n < 5 || !prv_int(fields[3], &week) || !prv_int(fields[4], &tow) || sys < 0 ||
          sys >= PBL_GNSS_SYSTEM_COUNT || week <= 0 || tow < 0 || tow >= 7 * 24 * 3600) {
        return false;
      }
      req->type = PBL_GNSS_ASSIST_ORBITS;
      req->system = (uint8_t)sys;
      req->gps_hour = (uint32_t)(week * 168 + tow / 3600);
      return true;
    default:
      return false;
  }
}

// Days since 1970-01-01 to a civil date (H. Hinnant's algorithm)
static void prv_civil(int64_t days, int64_t *y, unsigned int *m, unsigned int *d) {
  const int64_t z = days + 719468;
  const int64_t era = (z >= 0 ? z : z - 146096) / 146097;
  const unsigned int doe = (unsigned int)(z - era * 146097);
  const unsigned int yoe = (doe - doe / 1460U + doe / 36524U - doe / 146096U) / 365U;
  const unsigned int doy = doe - (365U * yoe + yoe / 4U - yoe / 100U);
  const unsigned int mp = (5U * doy + 2U) / 153U;

  *d = doy - (153U * mp + 2U) / 5U + 1U;
  *m = mp < 10U ? mp + 3U : mp - 9U;
  *y = (int64_t)yoe + era * 400 + (*m <= 2U ? 1 : 0);
}

static size_t prv_done(int n, size_t len) {
  return n > 0 && (size_t)n < len ? (size_t)n : 0U;
}

size_t pair_format_time(char *buf, size_t len, int64_t utc_s) {
  int64_t days = utc_s / 86400;
  int64_t secs = utc_s % 86400;
  int64_t y;
  unsigned int m;
  unsigned int d;

  if (secs < 0) {
    secs += 86400;
    days--;
  }
  prv_civil(days, &y, &m, &d);
  if (y < 1980 || y > 9999) {
    return 0U;
  }

  return prv_done(snprintf(buf, len, "PAIR590,%04u,%02u,%02u,%02u,%02u,%02u", (unsigned int)y, m, d,
                           (unsigned int)(secs / 3600), (unsigned int)(secs / 60 % 60),
                           (unsigned int)(secs % 60)),
                  len);
}

// Signed fixed point: @p v in units of 10^-@p in_dec, rounded half away from zero to 6 decimals
// (@p in_dec 7) or 1 (@p in_dec 2)
static void prv_fixed(char buf[24], int32_t v, unsigned int in_dec) {
  const bool six = in_dec == 7U;
  const uint32_t scale = six ? 1000000U : 10U;
  const uint32_t a = v < 0 ? (uint32_t)0 - (uint32_t)v : (uint32_t)v;
  const uint32_t q = a / 10U + (a % 10U >= 5U ? 1U : 0U);
  const char *sign = v < 0 && q != 0U ? "-" : "";

  if (six) {
    (void)snprintf(buf, 24, "%s%" PRIu32 ".%06" PRIu32, sign, q / scale, q % scale);
  } else {
    (void)snprintf(buf, 24, "%s%" PRIu32 ".%01" PRIu32, sign, q / scale, q % scale);
  }
}

size_t pair_format_position(char *buf, size_t len, int32_t lat_e7, int32_t lon_e7, int32_t alt_cm,
                            uint32_t acc_m, uint32_t acc_vert_m) {
  char lat[24];
  char lon[24];
  char alt[24];

  if (lat_e7 < -900000000 || lat_e7 > 900000000 || lon_e7 < -1800000000 || lon_e7 > 1800000000) {
    return 0U;
  }
  prv_fixed(lat, lat_e7, 7U);
  prv_fixed(lon, lon_e7, 7U);
  prv_fixed(alt, alt_cm, 2U);

  // Latitude, longitude, height, accuracy along the major and minor axes, bearing, vertical
  return prv_done(snprintf(buf, len, "PAIR600,%s,%s,%s,%" PRIu32 ".0,%" PRIu32 ".0,0,%" PRIu32 ".0",
                           lat, lon, alt, acc_m, acc_m, acc_vert_m),
                  len);
}

int pair_epo_sv_system(uint8_t sv) {
  if (sv >= 1U && sv <= 32U) {
    return PBL_GNSS_SYSTEM_GPS;
  }
  if (sv >= 33U && sv <= 39U) {
    return PBL_GNSS_SYSTEM_QZSS;
  }
  if (sv >= 65U && sv <= 88U) {
    return PBL_GNSS_SYSTEM_GLONASS;
  }
  if (sv >= 101U && sv <= 136U) {
    return PBL_GNSS_SYSTEM_GALILEO;
  }
  if ((sv >= 190U && sv <= 198U) || sv >= 201U) {
    return PBL_GNSS_SYSTEM_BEIDOU;
  }

  return -1;
}

uint8_t pair_epo_sv_prn(uint8_t sv) {
  switch (pair_epo_sv_system(sv)) {
    case PBL_GNSS_SYSTEM_GPS:
      return sv;
    case PBL_GNSS_SYSTEM_QZSS:
      return (uint8_t)(sv - 32U);
    case PBL_GNSS_SYSTEM_GLONASS:
      return (uint8_t)(sv - 64U);
    case PBL_GNSS_SYSTEM_GALILEO:
      return (uint8_t)(sv - 100U);
    case PBL_GNSS_SYSTEM_BEIDOU:
      return (uint8_t)(sv >= 201U ? sv - 200U : sv - 135U);
    default:
      return 0U;
  }
}

uint32_t pair_epo_record_hour(const uint8_t *record) {
  return (uint32_t)record[0] | ((uint32_t)record[1] << 8) | ((uint32_t)record[2] << 16);
}

size_t pair_format_epo(char *buf, size_t len, uint8_t system, uint8_t prn, const uint8_t *record) {
  int pos;

  if (prn == 0U || system >= PBL_GNSS_SYSTEM_COUNT) {
    return 0U;
  }

  pos = snprintf(buf, len, "PAIR471,%u,%X", (unsigned int)system, (unsigned int)prn);
  for (size_t i = 0; i < PAIR_EPO_RECORD_LEN / 4U && pos > 0 && (size_t)pos < len; i++) {
    const uint8_t *w = &record[i * 4U];
    const uint32_t v =
        (uint32_t)w[0] | ((uint32_t)w[1] << 8) | ((uint32_t)w[2] << 16) | ((uint32_t)w[3] << 24);

    pos += snprintf(buf + pos, len - (size_t)pos, ",%" PRIX32, v);
  }

  return prv_done(pos, len);
}
