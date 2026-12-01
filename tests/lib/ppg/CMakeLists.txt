# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0

pbl_clar_test(test_ppg_common
  SOURCES
    lib/ppg/common.c
  INCLUDES
    lib/ppg
)

pbl_clar_test(test_ppg_hr
  SOURCES
    lib/ppg/common.c
    lib/ppg/hr.c
)

pbl_clar_test(test_ppg_hrv
  SOURCES
    lib/ppg/common.c
    lib/ppg/hrv.c
)

pbl_clar_test(test_ppg_spo2
  SOURCES
    lib/ppg/common.c
    lib/ppg/spo2.c
)

pbl_clar_test(test_ppg_recorded
  SOURCES
    lib/ppg/common.c
    lib/ppg/hr.c
)
