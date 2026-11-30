# One transfer protocol over Bluetooth, USB and the console

- Status: Accepted
- Date: 2026-11-30 14:30 UTC
- Decided by: agent

## Context
Maps of a few MB and routes of a few KB go from a browser to the watch over Web Bluetooth, then
WebUSB too (261130-143000-01); development needs the same without either, in QEMU. Links drop,
the BlueNRG-2 has no flow control a page can see for writes without response, and the eMMC takes
2 to 4 ms a write, 110 ms after it powers up (261127-130125-03).

## Decision
UMTX, in `docs/boards/unawatch/maps-format.md`: frames of a u16 length, a type and a payload, the
same on every link; a parser that takes them split or merged (`pebble/services/maps/proto.c`).

- HELLO and INFO (sizes, the watch's limits, whether transfers are allowed now); BEGIN with the
  file's kind, size and CRC-32, READY with the offset to send from; DATA with its offset; ACK as
  the data is stored; ERROR with the offset expected; END, which reads the file back and checks
  its CRC and header before it becomes current, then DONE; CANCEL; DELETE.
- A window of unacknowledged data: 8 KiB on Bluetooth, 16 KiB on USB and the console; ACKs every
  half window and 200 ms after the last frame. DATA at most MTU − 10 bytes on Bluetooth (210 at
  the chip's MTU of 220), 4096 elsewhere.
- Resume: the data stored and the file's identity stay in RAM after a link drops, so a BEGIN of
  the same file, over any link, carries on from there. Not across a restart.
- One transfer at a time across links; another BEGIN is Busy.
- Over Bluetooth, a GATT service (control: write and notify; data: write without response, which
  the chip passes on without a round trip to the host); over USB, a vendor interface with two
  bulk endpoints (261130-143000-11); over the console (debug builds), `maps rx BASE64`.
- One worker thread ("Maps") runs the protocol and does every filesystem write; Bluetooth writes
  are copied off NimBLE's host thread into a 9 KiB queue, USB data waits in its buffer until the
  worker takes it.

## Consequences
The browser's client is the same over both links (`tools/una/maploader/src/protocol.ts`), tested
against a simulated watch; the firmware replays the web app's recorded session in a unit test.
In QEMU a 3 MB map loads over the console in 30 s. Bluetooth throughput is estimated at 20 to
40 kB/s, not yet measured (a 3 MB map in 1.5 to 2.5 minutes).
