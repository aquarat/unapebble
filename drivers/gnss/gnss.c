/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

#include <errno.h>
#include <inttypes.h>

#include <pbl/drivers/gnss.h>
#include <pbl/logging/logging.h>
#include <pbl/util/misc.h>

#ifdef CONFIG_GNSS_REPLAY
#include "sim_track.h"
#endif

PBL_LOG_MODULE_DEFINE(driver_gnss, CONFIG_DRIVER_GNSS_LOG_LEVEL);
PBL_DEVICE_CLASS_DEFINE(pbl_gnss_class, "gnss");

int pbl_gnss_dev_init(const struct pbl_device *dev) {
  const struct pbl_gnss *gnss = PBL_CONTAINER_OF(dev, const struct pbl_gnss, dev);
  int ret = 0;

  if (gnss->ops->init == nullptr) {
    return 0;
  }

  pbl_gnss_lock(gnss);
  ret = gnss->ops->init(gnss);
  pbl_gnss_unlock(gnss);

  return ret;
}

void pbl_gnss_lock(const struct pbl_gnss *gnss) {
  pbl_mutex_lock(&gnss->state->lock, PBL_FOREVER);
}

void pbl_gnss_unlock(const struct pbl_gnss *gnss) {
  pbl_mutex_unlock(&gnss->state->lock);
}

int pbl_gnss_set_listener(const struct pbl_gnss *gnss, const struct pbl_gnss_listener *listener) {
  pbl_gnss_lock(gnss);
  gnss->state->listener = listener;
  pbl_gnss_unlock(gnss);

  return 0;
}

int pbl_gnss_start(const struct pbl_gnss *gnss, uint32_t interval_ms) {
  int ret;

  if (!pbl_device_is_ready(&gnss->dev)) {
    return -ENODEV;
  }

  if (interval_ms == 0U) {
    return -EINVAL;
  }

  pbl_gnss_lock(gnss);
  if (gnss->state->interval_ms == 0U) {
    gnss->state->has_last = false;
  }
  ret = gnss->ops->start(gnss, interval_ms);
  if (ret == 0) {
    gnss->state->interval_ms = interval_ms;
    PBL_LOG_DBG("started, %" PRIu32 " ms", interval_ms);
  }
  pbl_gnss_unlock(gnss);

  return ret;
}

int pbl_gnss_stop(const struct pbl_gnss *gnss) {
  int ret = 0;

  if (!pbl_device_is_ready(&gnss->dev)) {
    return -ENODEV;
  }

  pbl_gnss_lock(gnss);
  if (gnss->state->interval_ms != 0U) {
    ret = gnss->ops->stop(gnss);
    if (ret == 0) {
      gnss->state->interval_ms = 0U;
      PBL_LOG_DBG("stopped");
    }
  }
  pbl_gnss_unlock(gnss);

  return ret;
}

bool pbl_gnss_is_running(const struct pbl_gnss *gnss) {
  if (!pbl_device_is_ready(&gnss->dev)) {
    return false;
  }

  return gnss->state->interval_ms != 0U;
}

int pbl_gnss_peek(const struct pbl_gnss *gnss, struct pbl_gnss_fix *fix) {
  int ret = 0;

  if (!pbl_device_is_ready(&gnss->dev)) {
    return -ENODEV;
  }

  pbl_gnss_lock(gnss);
  if (gnss->state->has_last) {
    *fix = gnss->state->last;
  } else {
    ret = -ENODATA;
  }
  pbl_gnss_unlock(gnss);

  return ret;
}

int pbl_gnss_get_stats(const struct pbl_gnss *gnss, struct pbl_gnss_stats *stats) {
  if (!pbl_device_is_ready(&gnss->dev)) {
    return -ENODEV;
  }

  if (gnss->ops->get_stats == nullptr) {
    return -ENOTSUP;
  }

  *stats = (struct pbl_gnss_stats){0};
  pbl_gnss_lock(gnss);
  gnss->ops->get_stats(gnss, stats);
  pbl_gnss_unlock(gnss);

  return 0;
}

int pbl_gnss_assist(const struct pbl_gnss *gnss, const struct pbl_gnss_assist *data) {
  int ret;

  if (!pbl_device_is_ready(&gnss->dev)) {
    return -ENODEV;
  }

  if (gnss->ops->assist == nullptr) {
    return -ENOTSUP;
  }

  pbl_gnss_lock(gnss);
  ret = gnss->state->interval_ms != 0U ? gnss->ops->assist(gnss, data) : -ENODEV;
  pbl_gnss_unlock(gnss);

  return ret;
}

void pbl_gnss_report_assist_request(const struct pbl_gnss *gnss,
                                    const struct pbl_gnss_assist_request *req) {
  const struct pbl_gnss_listener *listener = gnss->state->listener;

  pbl_mutex_assert_held(&gnss->state->lock, true);

  if (listener != nullptr && listener->assist != nullptr) {
    listener->assist(gnss, req, listener->user_data);
  }
}

#ifdef CONFIG_GNSS_REPLAY
static bool s_replay;
static struct gnss_sim_track s_replay_track;
static struct pbl_gnss_fix s_replay_fix;

void pbl_gnss_replay_set(bool on) {
  if (on && !s_replay) {
    gnss_sim_track_reset(&s_replay_track);
  }
  s_replay = on;
  PBL_LOG_INFO("replay %s", on ? "on" : "off");
}

bool pbl_gnss_replay_get(void) {
  return s_replay;
}
#endif

void pbl_gnss_report_fix(const struct pbl_gnss *gnss, const struct pbl_gnss_fix *fix) {
  const struct pbl_gnss_listener *listener = gnss->state->listener;

  pbl_mutex_assert_held(&gnss->state->lock, true);

#ifdef CONFIG_GNSS_REPLAY
  if (s_replay) {
    // The receiver's epoch, its time and timing, at the next second of the route.
    s_replay_fix = *fix;
    gnss_sim_track_step(&s_replay_track, &s_replay_fix);
    s_replay_fix.quality = PBL_GNSS_FIX_3D;
    if (s_replay_fix.sats_used < 7U) {
      s_replay_fix.sats_used = 7U;
    }
    fix = &s_replay_fix;
  }
#endif

  gnss->state->last = *fix;
  gnss->state->has_last = true;

  if (listener == nullptr || listener->fix == nullptr) {
    return;
  }

  listener->fix(gnss, fix, listener->user_data);
}
