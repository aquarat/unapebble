# A heart rate strap service, and pairing a strap from the Sport apps

- Status: Accepted
- Date: 2026-11-30 11:06 UTC
- Decided by: agent

## Context
The Sport apps are to connect to a remembered strap when a workout starts and reconnect if it
drops (261130-110613-01). Most straps advertise only while worn, so a strap taken off, or not
yet put on, disappears and comes back. Upstream PebbleOS has a sample central for the Heart
Rate Service (`samples/third_party/nimble/central_hr`) and had, until it was removed, heart rate
sharing in the other direction, the watch as the sensor; neither is a service.

## Decision
- `pebble/services/hr_strap` (`pbl/services/hr_strap.h`), kernel-side, no SDK API. Tasks start
  and stop it as they do the location service, and the process manager stops a task's use when
  it exits. The straps are remembered in `/hrstraps` on the filesystem, up to 4, by address and
  name, written by replacing the file.
- While a task uses it and a strap is remembered, it scans passively for the remembered
  addresses, every 60 ms for 30 ms during the first 30 s, then every 1.28 s for 80 ms until one
  is heard, connects (10 s at most), finds the Heart Rate Service and its measurement,
  subscribes, and keeps the last reading, its contact bit and the last 32 RR intervals. A
  disconnection or a failed attempt goes back to the fast scan; nothing gives up while the
  service is used. Every Bluetooth call and callback runs on NimBLE's host thread, through a
  callout the tasks kick.
- The Sport apps start it with the app, so that the strap is there by the start, and stop it
  when they close. Up on the ready screen opens the straps: those paired (Select twice forgets
  one) and **Pair a strap**, an active scan listing the devices that advertise the Heart Rate
  Service, by name and signal, Select remembering one. The scan stops the strap's connection
  meanwhile, and itself after 2 minutes.
- No bonding: the Heart Rate Service needs none.
- `hrstrap` in the shell: scan (passive or active), list, remember, forget, add an address,
  hold the service on, show the reading, and report a made-up reading for tests without a
  strap.

## Consequences
- A strap put on after the app opened is found within a few seconds during the fast scan, and
  then within about 16 s on average with a strap advertising once a second; while searching,
  the slow scan listens about 6% of the time, duplicate reports filtered by the chip. Measured
  on the watch (2026-11-30, `power measure`, 120 s, USB on, no phone connected), the service
  searching for an address never there drew 20.0 mA against 19.1 mA idle, within the
  measurement's noise; the CPU ran 3.5% of the time against 1.3%, with duplicates not yet
  filtered. The draw with a strap connected is not measured yet.
- A strap whose address changes (a resolvable private address) is not found again; straps
  sold for this use fixed addresses.
- The strap is let go when the Sport app closes; heart rate from a strap outside a workout is
  not offered.
