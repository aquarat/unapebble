/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The receiver's assistance, as UNA's kernel gives it (AirohaAiding.cpp): only what it asks for,
// when it asks. The time from the clock, which the phone and the GNSS set; the last fix, which
// UNA keeps in the RTC's backup registers and this keeps in a file, older ones given as less
// certain; the orbits of the maps store's EPO file for the six hours asked for.

#include "assist.h"

#include <errno.h>
#include <string.h>

#include <pbl/crc/crc.h>
#include <pbl/drivers/gnss.h>
#include <pbl/fs/fs.h>
#include <pbl/kernel/mutex.h>
#include <pbl/kernel/time.h>
#include <pbl/kernel/work.h>
#include <pbl/logging/logging.h>
#include <pbl/util/byteorder.h>
#include <pbl/util/math.h>
#ifdef CONFIG_SERVICE_MAPS
#include <pbl/services/maps.h>
#endif

PBL_LOG_MODULE_DECLARE(service_location, CONFIG_SERVICE_LOCATION_LOG_LEVEL);

#define POS_MAGIC   "GPOS"
#define POS_VERSION 1U
#define POS_LEN     28U

// Uncertainty: what a fix has, growing with its age as the watch may have moved, to the most the
// receiver takes for a reference position
#define ACC_MIN_M      50U
#define ACC_PER_HOUR_M 2000U
#define ACC_MAX_M      30000U
#define ACC_VERT_2D_M  2000U

// Orbits the driver still sends are asked again this much later
#define RETRY_MS 2000U

struct prv_pos {
  bool valid;
  uint8_t quality;
  int64_t utc;
  int32_t lat_e7;
  int32_t lon_e7;
  int32_t alt_cm;
};

static PBL_MUTEX_DEFINE(s_lock);
static void prv_work(struct pbl_work *work);
static PBL_DELAYED_WORK_DEFINE(s_work, prv_work);

// Under s_lock: the last fix, the time of the one in the file, and what waits to be done
static struct prv_pos s_last;
static int64_t s_saved_utc;
static bool s_loaded;
static bool s_want_time;
static bool s_want_pos;
static bool s_want_save;
static uint8_t s_want_orbits;
static uint32_t s_orbit_hour[PBL_GNSS_SYSTEM_COUNT];

// The worker's
static uint8_t s_records[PBL_GNSS_ORBIT_MAX_RECORDS][PBL_GNSS_ORBIT_RECORD_LEN];

uint32_t location_assist_accuracy_m(int64_t age_s) {
  const int64_t acc = ACC_MIN_M + PBL_MAX(age_s, 0) * ACC_PER_HOUR_M / 3600;

  return (uint32_t)PBL_MIN(acc, (int64_t)ACC_MAX_M);
}

static void prv_submit(uint32_t delay_ms) {
  (void)pbl_delayed_work_reschedule(&pbl_sys_workq, &s_work, PBL_MSEC(delay_ms));
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// The position file

static void prv_encode(const struct prv_pos *p, uint8_t buf[POS_LEN]) {
  memset(buf, 0, POS_LEN);
  memcpy(buf, POS_MAGIC, 4);
  buf[4] = POS_VERSION;
  buf[5] = p->quality;
  pbl_put_le32((uint32_t)p->utc, &buf[8]);
  pbl_put_le32((uint32_t)p->lat_e7, &buf[12]);
  pbl_put_le32((uint32_t)p->lon_e7, &buf[16]);
  pbl_put_le32((uint32_t)p->alt_cm, &buf[20]);
  pbl_put_le32(pbl_crc32(0, buf, POS_LEN - 4U), &buf[POS_LEN - 4U]);
}

static bool prv_decode(const uint8_t buf[POS_LEN], struct prv_pos *p) {
  if (memcmp(buf, POS_MAGIC, 4) != 0 || buf[4] != POS_VERSION ||
      pbl_get_le32(&buf[POS_LEN - 4U]) != pbl_crc32(0, buf, POS_LEN - 4U)) {
    return false;
  }

  *p = (struct prv_pos){
    .valid = true,
    .quality = buf[5],
    .utc = pbl_get_le32(&buf[8]),
    .lat_e7 = (int32_t)pbl_get_le32(&buf[12]),
    .lon_e7 = (int32_t)pbl_get_le32(&buf[16]),
    .alt_cm = (int32_t)pbl_get_le32(&buf[20]),
  };

  return true;
}

static void prv_load(void) {
  uint8_t buf[POS_LEN];
  struct pbl_fs_file f;
  struct prv_pos p;
  bool ok = false;

  if (pbl_fs_open(&f, LOCATION_ASSIST_PATH, PBL_FS_O_READ) >= 0) {
    ok = pbl_fs_read(&f, buf, POS_LEN) == (ssize_t)POS_LEN && prv_decode(buf, &p);
    (void)pbl_fs_close(&f);
  }

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_loaded = true;
  if (ok) {
    s_saved_utc = p.utc;
    if (!s_last.valid || s_last.utc < p.utc) {
      s_last = p;
    }
  }
  pbl_mutex_unlock(&s_lock);
}

static void prv_save(const struct prv_pos *p) {
  uint8_t buf[POS_LEN];
  struct pbl_fs_file f;
  int ret;

  prv_encode(p, buf);
  ret = pbl_fs_open(&f, LOCATION_ASSIST_PATH, PBL_FS_O_REPLACE | PBL_FS_O_CREATE);
  if (ret >= 0) {
    ret = pbl_fs_truncate(&f, POS_LEN);
    if (ret == 0 && pbl_fs_write(&f, buf, POS_LEN) != (ssize_t)POS_LEN) {
      ret = -EIO;
    }
    // Closed without its bytes, the file stays as it was
    if (ret == 0) {
      ret = pbl_fs_close(&f);
    } else {
      (void)pbl_fs_close(&f);
    }
  }
  if (ret != 0) {
    PBL_LOG_WRN("position not kept (%d)", ret);
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// What is given

static void prv_give_time(void) {
  const uint64_t utc_ms = pbl_realtime_ms();
  const struct pbl_gnss_assist a = {.type = PBL_GNSS_ASSIST_TIME, .time = {.utc_ms = utc_ms}};

  if (utc_ms < (uint64_t)LOCATION_ASSIST_MIN_UTC * 1000U) {
    PBL_LOG_DBG("no time to give: the clock is not set");
    return;
  }
  (void)pbl_gnss_assist(GNSS, &a);
}

static void prv_give_position(void) {
  const int64_t now = (int64_t)(pbl_realtime_ms() / 1000U);
  struct pbl_gnss_assist a = {.type = PBL_GNSS_ASSIST_POSITION};
  struct prv_pos p;
  int64_t age;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  p = s_last;
  pbl_mutex_unlock(&s_lock);

  if (!p.valid) {
    PBL_LOG_DBG("no position to give");
    return;
  }
  // Without the time it is as uncertain as can be
  age = now >= LOCATION_ASSIST_MIN_UTC ? now - p.utc : LOCATION_ASSIST_MAX_AGE_S;
  if (age > LOCATION_ASSIST_MAX_AGE_S) {
    PBL_LOG_DBG("the last position is too old to give");
    return;
  }

  a.position.lat_e7 = p.lat_e7;
  a.position.lon_e7 = p.lon_e7;
  a.position.acc_m = location_assist_accuracy_m(age);
  if (p.quality >= PBL_GNSS_FIX_3D) {
    a.position.alt_cm = p.alt_cm;
    a.position.acc_vert_m = PBL_MAX(a.position.acc_m, 100U);
  } else {
    a.position.acc_vert_m = ACC_VERT_2D_M;
  }
  (void)pbl_gnss_assist(GNSS, &a);
}

#ifdef CONFIG_SERVICE_MAPS
// The constellation of an EPO record's satellite ID (UNA's AirohaEpoParser.cpp)
static int prv_sv_system(uint8_t sv) {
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

// The records of a constellation in the set for an hour, from the stored file
static int prv_read_orbits(struct pbl_fs_file *f, uint8_t system, uint32_t gps_hour) {
  MapsUepoHeader h;
  uint8_t rec[MAPS_EPO_RECORD_LEN];
  uint32_t hour;
  int set;
  int count = 0;

  if (pbl_fs_read(f, &h, sizeof(h)) != (ssize_t)sizeof(h) ||
      memcmp(h.magic, MAPS_UEPO_MAGIC, 4) != 0 || h.per_set > MAPS_UEPO_MAX_PER_SET ||
      (h.systems & (1U << system)) == 0U) {
    return -ENODATA;
  }
  set = maps_epo_set_for(&h, gps_hour);
  if (set < 0) {
    return -ENODATA;
  }
  hour = h.first_hour + (uint32_t)set * MAPS_EPO_SET_HOURS;

  const off_t at = MAPS_UEPO_HEADER_SIZE + (off_t)set * h.per_set * MAPS_EPO_RECORD_LEN;
  if (pbl_fs_seek(f, at, PBL_FS_SEEK_SET) != at) {
    return -EIO;
  }
  for (uint16_t i = 0; i < h.per_set; i++) {
    if (pbl_fs_read(f, rec, sizeof(rec)) != (ssize_t)sizeof(rec)) {
      return -EIO;
    }
    // Each record says its hour: one of another set is not given
    if (prv_sv_system(rec[3]) == system && count < (int)PBL_GNSS_ORBIT_MAX_RECORDS &&
        ((uint32_t)rec[0] | ((uint32_t)rec[1] << 8) | ((uint32_t)rec[2] << 16)) == hour) {
      memcpy(s_records[count++], rec, sizeof(rec));
    }
  }

  return count > 0 ? count : -ENODATA;
}

static int prv_give_orbits(uint8_t system, uint32_t gps_hour) {
  struct pbl_fs_file f;
  int count;

  if (maps_store_open(MapsKind_Epo, &f) != 0) {
    PBL_LOG_DBG("no orbits to give");
    return -ENOENT;
  }
  count = prv_read_orbits(&f, system, gps_hour);
  maps_store_close(MapsKind_Epo, &f);
  if (count < 0) {
    PBL_LOG_DBG("no orbits of system %u for hour %lu", system, (unsigned long)gps_hour);
    return count;
  }

  const struct pbl_gnss_assist a = {
    .type = PBL_GNSS_ASSIST_ORBITS,
    .orbits = {.system = system, .count = (uint8_t)count, .records = &s_records[0][0]},
  };
  PBL_LOG_DBG("giving %d orbits of system %u", count, system);
  return pbl_gnss_assist(GNSS, &a);
}
#endif

static void prv_work(struct pbl_work *work) {
  bool load;
  bool time;
  bool pos;
  bool save;
  uint8_t orbits;
  uint32_t hours[PBL_GNSS_SYSTEM_COUNT];
  struct prv_pos last;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  load = !s_loaded;
  time = s_want_time;
  pos = s_want_pos;
  save = s_want_save;
  orbits = s_want_orbits;
  memcpy(hours, s_orbit_hour, sizeof(hours));
  s_want_time = false;
  s_want_pos = false;
  s_want_save = false;
  s_want_orbits = 0U;
  pbl_mutex_unlock(&s_lock);

  if (load) {
    prv_load();
  }

  // In the order the receiver's makers advise: time, position, orbits
  if (time) {
    prv_give_time();
  }
  if (pos) {
    prv_give_position();
  }
#ifdef CONFIG_SERVICE_MAPS
  for (uint8_t sys = 0; sys < PBL_GNSS_SYSTEM_COUNT; sys++) {
    if ((orbits & (1U << sys)) != 0U && prv_give_orbits(sys, hours[sys]) == -ENOMEM) {
      // The driver still sends another constellation's
      pbl_mutex_lock(&s_lock, PBL_FOREVER);
      if ((s_want_orbits & (1U << sys)) == 0U) {
        s_want_orbits |= (uint8_t)(1U << sys);
        s_orbit_hour[sys] = hours[sys];
      }
      pbl_mutex_unlock(&s_lock);
      prv_submit(RETRY_MS);
    }
  }
#else
  (void)orbits;
  (void)hours;
#endif

  if (save) {
    pbl_mutex_lock(&s_lock, PBL_FOREVER);
    last = s_last;
    if (last.valid && last.utc > s_saved_utc) {
      s_saved_utc = last.utc;
    } else {
      last.valid = false;
    }
    pbl_mutex_unlock(&s_lock);
    if (last.valid) {
      prv_save(&last);
    }
  }
}

////////////////////////////////////////////////////////////////////////////////////////////////////
// From the location service

void location_assist_fix(const struct pbl_gnss_fix *fix) {
  bool due;

  if (fix->quality < PBL_GNSS_FIX_2D || fix->utc_ms == 0U) {
    return;
  }
#ifdef CONFIG_GNSS_REPLAY
  // The simulator's route is nowhere the watch is
  if (pbl_gnss_replay_get()) {
    return;
  }
#endif

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  s_last = (struct prv_pos){
    .valid = true,
    .quality = fix->quality,
    .utc = (int64_t)(fix->utc_ms / 1000U),
    .lat_e7 = fix->lat_e7,
    .lon_e7 = fix->lon_e7,
    .alt_cm = fix->alt_cm,
  };
  // The first fix after a while, then every so often
  due = s_last.utc - s_saved_utc >= LOCATION_ASSIST_SAVE_INTERVAL_S && !s_want_save;
  if (due) {
    s_want_save = true;
  }
  pbl_mutex_unlock(&s_lock);

  if (due) {
    prv_submit(0U);
  }
}

void location_assist_request(const struct pbl_gnss_assist_request *req) {
  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  switch (req->type) {
    case PBL_GNSS_ASSIST_TIME:
      s_want_time = true;
      break;
    case PBL_GNSS_ASSIST_POSITION:
      s_want_pos = true;
      break;
    case PBL_GNSS_ASSIST_ORBITS:
      if (req->system < PBL_GNSS_SYSTEM_COUNT) {
        s_want_orbits |= (uint8_t)(1U << req->system);
        s_orbit_hour[req->system] = req->gps_hour;
      }
      break;
    default:
      break;
  }
  pbl_mutex_unlock(&s_lock);

  prv_submit(0U);
}

void location_assist_stopped(void) {
  bool due;

  pbl_mutex_lock(&s_lock, PBL_FOREVER);
  due = s_last.valid && s_last.utc > s_saved_utc;
  s_want_save = s_want_save || due;
  pbl_mutex_unlock(&s_lock);

  if (due) {
    prv_submit(0U);
  }
}
