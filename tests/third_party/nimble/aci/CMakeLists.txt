# SPDX-FileCopyrightText: 2026 The unapebble authors
# SPDX-License-Identifier: Apache-2.0

pbl_clar_test(test_aci_gatts_map
  SOURCES
    third_party/nimble/aci/gatts_map.c
  INCLUDES
    third_party/nimble/aci
    third_party/nimble/port/include
    third_party/nimble/mynewt-nimble/nimble/include
    third_party/nimble/mynewt-nimble/nimble/host/include
    third_party/nimble/mynewt-nimble/porting/nimble/include
)

pbl_clar_test(test_aci_central
  SOURCES
    third_party/nimble/aci/central.c
  DEFINES CONFIG_NIMBLE_LOG_LEVEL=0 CONFIG_NIMBLE_ACI_BLUENRG2_LOG_LEVEL=0
  INCLUDES
    third_party/nimble/aci
    third_party/nimble/port/include
    third_party/nimble/mynewt-nimble/nimble/include
    third_party/nimble/mynewt-nimble/nimble/host/include
    third_party/nimble/mynewt-nimble/porting/nimble/include
    third_party/nimble/mynewt-nimble/nimble/transport/include
)
