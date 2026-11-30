# Two heart rate sources at once: the wrist and a chest strap

- Status: Accepted
- Date: 2026-11-30 11:06 UTC
- Decided by: maintainer (both sources logged at once); agent (which is shown, how they are
  stored and exported)

## Context
The maintainer wants the Run, Walk and Bike apps to record the wrist's optical sensor and a
Bluetooth chest strap at the same time. Garmin's watches take several heart rate sensors but
log one. The wrist's sensor reaches the apps through the HRM manager and the workout service
(its driver is separate work); a strap through the standard Heart Rate Service
(261130-110613-02, 261130-110613-03). FIT's `record.heart_rate` holds one value; the protocol
has developer fields for more, named by a `field_description` and tied to an application by a
`developer_data_id`, which tools that do not know them skip, and an `hrv` message for RR
intervals.

## Decision
- **Shown:** the strap's heart rate while it is connected, its reading at most 3 s old, not 0,
  and its sensor contact bit not saying "no contact" (a strap without the bit counts as in
  contact); the wrist's otherwise. The heart rate field's label says which, `STRAP` or `WRIST`;
  the ready screen shows the strap and its rate, or that it is looked for, or how to pair one.
  Zones and the lap and session averages are of the rate shown.
- **Journal:** each sample keeps both, `wrist_hr` and `strap_hr` (0 for none), in the two bytes
  of the record header that were reserved and always written 0, beside `hr_bpm`, the rate
  shown. A strap's rate is only kept while it counts as above. The journal's version stays 1:
  older recordings read as having neither. RR intervals (1/1024 s, as the strap gives them) go
  in a new record type, `SportJournalType_Rr`, up to 10 a record, gathered over at most 8 s;
  readers that do not know the type skip it.
- **FIT:** `record.heart_rate` is the rate shown. Every record also carries two developer fields,
  `wrist_hr` and `strap_hr` (uint8, bpm, invalid when there is none), described once after
  `file_id` with unapebble's own application id (a fixed UUID), `native_mesg_num` 20 (record)
  and no `native_field_num`, so that no tool takes them for its own heart rate. RR intervals go
  in `hrv` messages, five to a message in seconds, as Garmin writes them. The USB drive's FIT
  stream is the same encoder, so it has them too.
- **Health:** its heart rate history stays the wrist's, as PebbleOS has it: the strap's rate is
  not given to the HRM manager or to the workout service.

## Consequences
- Both series are in every file under fixed names whether or not a strap was used, so analysis
  needs no guessing; a file with neither has the fields, invalid.
- Strava, Garmin Connect and intervals.icu import the files and ignore the developer fields;
  fitdecode and fitparse read them by name (`tests/pebble/apps/system_apps/sport/check_fit.py`).
  An upload to Strava or Garmin Connect has not been tried yet.
- With a strap, RR records add about 32 bytes every 4 to 8 s to the journal's 32 bytes a
  second.
- Health's heart rate, zones and averages for the workout stay the wrist's even when the Sport
  app showed the strap's.
