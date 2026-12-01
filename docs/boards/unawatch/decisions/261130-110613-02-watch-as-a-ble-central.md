# The watch as a Bluetooth central to sensors, on the chip's stack

- Status: Accepted
- Date: 2026-11-30 11:06 UTC
- Decided by: agent

## Context
A heart rate strap is a peripheral: the watch has to scan for it and connect to it as the
central, while it stays the phone's peripheral. The NimBLE host API over the BlueNRG-2's ACI
(261128-081601-02) had the GATT client but no `ble_gap_disc()` nor `ble_gap_connect()`, and set
the chip up as a peripheral only. The chip's stack (2.1.3) takes the peripheral, central,
observer and broadcaster roles together, as a bitmap at `aci_gap_init`, and schedules its own
master and slave links. PebbleOS's Bluetooth services took every connection for the phone's.

## Decision
- `aci_gap_init` asks for the peripheral, central and observer roles when NimBLE's
  configuration has the central and observer roles and room for two connections; if the chip
  refuses, it is set up as a peripheral alone and the central's calls return
  `BLE_HS_ENOTSUP`.
- `ble_gap_disc()` is the chip's observation procedure (`aci_gap_start_observation_proc`,
  passive or active, duplicates filtered or not), its reports NimBLE's discovery events, its
  end, cancel or duration NimBLE's completion; `ble_gap_connect()` is the direct connection
  procedure (`aci_gap_create_connection`), with NimBLE's timeout and cancel events. A
  connection the chip makes as the master goes to the connect call's callback, not to the
  advertiser's, in `third_party/nimble/aci/central.c`; one that comes after its procedure was
  given up is terminated.
- A peripheral's L2CAP request for other connection parameters goes to the connection's
  callback as `BLE_GAP_EVENT_L2CAP_UPDATE_REQ` and is answered with
  `aci_l2cap_connection_parameter_update_resp`, accepted unless the callback refuses.
- The UNA Watch has `NIMBLE_BLE_MAX_CONNECTIONS` 2. The link service does not take a
  connection where the watch is the master as the phone's gateway, and the responsiveness
  service does not negotiate its parameters.
- A strap's connection asks for a 400 to 500 ms interval, no latency, a 6 s supervision timeout
  (a heart rate a second), and a scan of 60 ms in 30 ms while connecting.

## Consequences
- Unit tests (`tests/third_party/nimble/aci/test_aci_central.c`) hold the commands, the reports
  and the procedures' ends. On the watch, the chip took the three roles and a passive and an
  active scan listed the advertisers around it (2026-11-30).
- Not yet seen on the watch: a connection as the central, with a strap, and alongside a
  connected phone; how the chip shares its radio time between the two links.
- No pairing as the central: the Heart Rate Service needs none, and the ACI's pairing request
  for a master (`aci_gap_send_pairing_req`) is not wired. A sensor that asks for it is not
  supported.
- The chip's RAM for links is the DTM's: two links are within what it was built for.
