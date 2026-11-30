/* SPDX-FileCopyrightText: 2026 The unapebble authors */
/* SPDX-License-Identifier: Apache-2.0 */

// The hrstrap shell command: scan, list what was heard, remember and forget straps, show the
// reading, and report a made-up one.

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include <pbl/bluetooth/types.h>
#include <pbl/services/hr_strap.h>
#include <pbl/shell/shell.h>

static const char *const s_contact[] = {"n/a", "no", "yes"};
static const char *const s_state[] = {"off", "searching", "connected"};

static void prv_print_device(const struct pbl_shell *sh, size_t i, const HrStrapDevice *d) {
  pbl_shell_print(sh, "%u " PBL_BT_ADDR_FMT " (%u) %4d dBm %s%s %s", (unsigned)i,
                  PBL_BT_ADDR_XPLODE_VAL(d->addr.val), d->addr.type, d->rssi,
                  d->hrs ? "HRS" : "   ", d->remembered ? " *" : "  ",
                  d->name[0] != '\0' ? d->name : "-");
}

static int prv_found(const struct pbl_shell *sh) {
  HrStrapDevice found[HR_STRAP_MAX_FOUND];
  const size_t n = hr_strap_scan_results(found, HR_STRAP_MAX_FOUND);

  pbl_shell_print(sh, "%u heard: index address (type) rssi HRS remembered name", (unsigned)n);
  for (size_t i = 0; i < n && i < HR_STRAP_MAX_FOUND; i++) {
    prv_print_device(sh, i, &found[i]);
  }

  return 0;
}

static int prv_list(const struct pbl_shell *sh) {
  HrStrapDevice straps[HR_STRAP_MAX_REMEMBERED];
  const size_t n = hr_strap_get_remembered(straps, HR_STRAP_MAX_REMEMBERED);

  pbl_shell_print(sh, "%u remembered", (unsigned)n);
  for (size_t i = 0; i < n; i++) {
    straps[i].hrs = true;
    prv_print_device(sh, i, &straps[i]);
  }

  return 0;
}

static int prv_status(const struct pbl_shell *sh) {
  HrStrapReading r;
  const bool ok = hr_strap_get_reading(&r);

  pbl_shell_print(sh, "%s %s: %u bpm, contact %s, %lu ms ago%s", s_state[r.state], r.name, r.bpm,
                  s_contact[r.contact], (unsigned long)r.age_ms, ok ? "" : " (none)");

  return 0;
}

static int prv_cmd(const struct pbl_shell *sh, size_t argc, char **argv) {
  const char *what = argc > 1 ? argv[1] : "status";

  if (strcmp(what, "status") == 0) {
    return prv_status(sh);
  }
  if (strcmp(what, "scan") == 0) {
    if (argc > 2 && strcmp(argv[2], "stop") == 0) {
      hr_strap_scan_stop();
      return 0;
    }
    return hr_strap_scan_start(!(argc > 2 && strcmp(argv[2], "passive") == 0));
  }
  if (strcmp(what, "hold") == 0 && argc > 2) {
    hr_strap_hold(strcmp(argv[2], "on") == 0);
    return 0;
  }
  if (strcmp(what, "add") == 0 && argc > 3) {
    // A strap by its address, e.g. for a test that must never find one
    HrStrapDevice d = {.addr.type = (uint8_t)strtoul(argv[3], NULL, 0)};
    unsigned v[6];
    if (sscanf(argv[2], "%x:%x:%x:%x:%x:%x", &v[5], &v[4], &v[3], &v[2], &v[1], &v[0]) != 6) {
      pbl_shell_error(sh, "address as AA:BB:CC:DD:EE:FF");
      return -EINVAL;
    }
    for (size_t i = 0; i < 6; i++) {
      d.addr.val[i] = (uint8_t)v[i];
    }
    strncpy(d.name, argc > 4 ? argv[4] : "Test", sizeof(d.name) - 1);
    return hr_strap_remember(&d);
  }
  if (strcmp(what, "found") == 0) {
    return prv_found(sh);
  }
  if (strcmp(what, "list") == 0) {
    return prv_list(sh);
  }
  if (strcmp(what, "remember") == 0 && argc > 2) {
    HrStrapDevice found[HR_STRAP_MAX_FOUND];
    const size_t n = hr_strap_scan_results(found, HR_STRAP_MAX_FOUND);
    const size_t i = strtoul(argv[2], NULL, 0);
    if (i >= n || i >= HR_STRAP_MAX_FOUND) {
      pbl_shell_error(sh, "no device %u heard", (unsigned)i);
      return -ENOENT;
    }
    return hr_strap_remember(&found[i]);
  }
  if (strcmp(what, "forget") == 0 && argc > 2) {
    HrStrapDevice straps[HR_STRAP_MAX_REMEMBERED];
    const size_t n = hr_strap_get_remembered(straps, HR_STRAP_MAX_REMEMBERED);
    const size_t i = strtoul(argv[2], NULL, 0);
    if (i >= n) {
      pbl_shell_error(sh, "no strap %u remembered", (unsigned)i);
      return -ENOENT;
    }
    return hr_strap_forget(&straps[i].addr);
  }
  if (strcmp(what, "inject") == 0 && argc > 2) {
    const uint16_t bpm = (uint16_t)strtoul(argv[2], NULL, 0);
    const unsigned long contact = argc > 3 ? strtoul(argv[3], NULL, 0) : HrStrapContact_Yes;
    // RR intervals to match the rate, 1/1024 s
    const uint16_t rr = bpm > 0 ? (uint16_t)(60U * 1024U / bpm) : 0;
    const unsigned long hold_s = argc > 4 ? strtoul(argv[4], NULL, 0) : 0;
    hr_strap_inject(bpm,
                    contact <= HrStrapContact_Yes ? (HrStrapContact)contact : HrStrapContact_Yes,
                    &rr, bpm > 0 ? 1 : 0, (uint32_t)hold_s * 1000U);
    return 0;
  }

  pbl_shell_error(sh,
                  "hrstrap [status|scan [stop|passive]|found|list|remember N|forget N|"
                  "add ADDR TYPE [NAME]|hold on|off|inject BPM [CONTACT 0|1|2 [SECONDS]]]");
  return -EINVAL;
}

PBL_SHELL_CMD_ARG_REGISTER(hrstrap, nullptr,
                           "Heart rate straps: hrstrap [status|scan [stop|passive]|found|list|"
                           "remember N|forget N|add ADDR TYPE [NAME]|hold on|off|"
                           "inject BPM [CONTACT [SECONDS]]]",
                           prv_cmd, 1, 4);
