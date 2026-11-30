/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The maps transfer over the console, for development and the emulator: "maps rx BASE64" feeds
// frames, of a byte stream, and prints the watch's as "maps tx BASE64" lines.

#include "maps_priv.h"

#include <errno.h>
#include <inttypes.h>
#include <string.h>

#include <pbl/shell/shell.h>
#include <pbl/util/base64.h>

static void prv_tx(const uint8_t *frame, size_t len, void *ctx) {
  const struct pbl_shell *sh = ctx;
  char b64[4U * ((MAPS_INFO_LEN + 3U + 2U) / 3U) + 1U];

  (void)pbl_base64_encode(b64, sizeof(b64), frame, len);
  pbl_shell_print(sh, "maps tx %s", b64);
}

static int prv_rx(const struct pbl_shell *sh, size_t argc, char **argv) {
  static uint8_t s_buf[CONFIG_SHELL_CMD_BUFF_SIZE];
  int len = 0;
  int ret;

  if (argc > 1) {
    len = pbl_base64_decode(s_buf, sizeof(s_buf), argv[1], strlen(argv[1]));
    if (len < 0) {
      pbl_shell_error(sh, "not base64");
      return len;
    }
  }

  ret = maps_console_rx(s_buf, (size_t)len, prv_tx, (void *)sh);
  if (ret != 0) {
    pbl_shell_error(sh, "maps: %d", ret);
  }

  return ret;
}

static MapsKind prv_kind(const char *s) {
  if (strcmp(s, "map") == 0) {
    return MapsKind_Map;
  }
  if (strcmp(s, "route") == 0) {
    return MapsKind_Route;
  }
  if (strcmp(s, "epo") == 0) {
    return MapsKind_Epo;
  }

  return (MapsKind)0;
}

static int prv_allow(const struct pbl_shell *sh, size_t argc, char **argv) {
  if (strcmp(argv[1], "on") != 0 && strcmp(argv[1], "off") != 0) {
    pbl_shell_error(sh, "expected on or off");
    return -EINVAL;
  }
  maps_service_set_allowed(strcmp(argv[1], "on") == 0);

  return 0;
}

static int prv_info(const struct pbl_shell *sh, size_t argc, char **argv) {
  struct maps_store_summary s;

  maps_service_get_summary(&s);
  pbl_shell_print(sh, "map %" PRIu32 " bytes crc %08" PRIx32 " \"%s\" levels %" PRIu32, s.map.size,
                  s.map.crc, s.map.name, s.map.count);
  pbl_shell_print(sh, "  bbox %" PRId32 " %" PRId32 " %" PRId32 " %" PRId32, s.map.min_lat_e7,
                  s.map.min_lon_e7, s.map.max_lat_e7, s.map.max_lon_e7);
  pbl_shell_print(
      sh, "route %" PRIu32 " bytes crc %08" PRIx32 " \"%s\" %" PRIu32 " points %" PRIu32 " m",
      s.route.size, s.route.crc, s.route.name, s.route.count, s.route.length_dm / 10U);
  pbl_shell_print(sh,
                  "epo %" PRIu32 " bytes crc %08" PRIx32 " \"%s\" %" PRIu32 " sets, %lld to %lld",
                  s.epo.size, s.epo.crc, s.epo.name, s.epo.count, (long long)s.epo.start_utc,
                  (long long)s.epo.end_utc);
  pbl_shell_print(
      sh, "used %" PRIu32 ", largest map %" PRIu32 ", free %" PRIu32 ", generation %" PRIu32,
      s.used, s.map_cap, s.free, maps_store_generation());

  return 0;
}

static int prv_delete(const struct pbl_shell *sh, size_t argc, char **argv) {
  const MapsKind kind = prv_kind(argv[1]);
  MapsStatus st;

  if (kind == 0) {
    pbl_shell_error(sh, "expected map, route or epo");
    return -EINVAL;
  }
  st = maps_service_delete(kind);
  pbl_shell_print(sh, "%s", maps_status_text(st));

  return st == MapsStatus_Ok ? 0 : -EIO;
}

static int prv_status(const struct pbl_shell *sh, size_t argc, char **argv) {
  static const char *const s_states[] = {"idle", "running", "paused", "done", "failed"};
  static const char *const s_transports[] = {"-", "bluetooth", "usb", "console"};
  struct maps_status st;

  maps_service_get_status(&st);
  pbl_shell_print(
      sh, "allowed %d, %s, %s, kind %d, %" PRIu32 " of %" PRIu32 " bytes, %" PRIu32 " B/s, last %s",
      st.allowed, s_states[st.state], s_transports[st.transport], st.kind, st.stored, st.size,
      st.rate, maps_status_text(st.result));

  return 0;
}

PBL_SHELL_SUBCMD_SET_CREATE(sub_maps);
PBL_SHELL_SUBCMD_ADD(sub_maps, rx, nullptr, "Frames in, base64; prints the watch's as maps tx",
                     prv_rx, 1, 1);
PBL_SHELL_SUBCMD_ADD(sub_maps, allow, nullptr, "Allow transfers, as the Load maps screen: on|off",
                     prv_allow, 2, 0);
PBL_SHELL_SUBCMD_ADD(sub_maps, info, nullptr, "The stored map, route and orbits", prv_info, 1, 0);
PBL_SHELL_SUBCMD_ADD(sub_maps, delete, nullptr,
                     "Delete the map, the route or the orbits: map|route|epo", prv_delete, 2, 0);
PBL_SHELL_CMD_ARG_REGISTER(maps, sub_maps, "Map and route transfers", prv_status, 1, 0);
