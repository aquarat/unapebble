// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Satellite orbit predictions for the watch's GNSS receiver (Airoha AG3335): MediaTek's EPO file,
// checked, and the days of it from now wrapped in the UEPO file the watch stores
// (docs/boards/unawatch/maps-format.md). An EPO file is records of 72 bytes, one a satellite for
// six hours, its first three bytes the GPS hour it starts at (little-endian) and its fourth the
// satellite; the records of a six-hour set come together, sets one after another.

import { ByteWriter } from './bytes.js';
import { crc32 } from './crc32.js';

export const RECORD_LEN = 72;
export const SET_HOURS = 6;
export const GPS_SATS = 32;
export const UEPO_HEADER_SIZE = 64;
export const UEPO_VERSION = 1;
/** GPS time ahead of UTC since 2017, in seconds. */
export const GPS_LEAP_S = 18;
/** 1980-01-06, the GPS epoch, in Unix time. */
export const GPS_EPOCH_UNIX = 315964800;
/** The largest file the watch takes. */
export const UEPO_MAX_SIZE = UEPO_HEADER_SIZE + 56 * 56 * RECORD_LEN;
/** Constellation bits, as the watch numbers them. */
export const SYSTEM_GPS = 0x01;

export const gpsHour = (unixS: number): number =>
  Math.floor((unixS - GPS_EPOCH_UNIX + GPS_LEAP_S) / 3600);
export const hourToUnix = (hour: number): number => hour * 3600 + GPS_EPOCH_UNIX - GPS_LEAP_S;

export interface Epo {
  /** The first set's GPS hour. */
  firstHour: number;
  sets: number;
  perSet: number;
  /** The records, sets one after another. */
  records: Uint8Array;
}

const recordHour = (b: Uint8Array, at: number) => b[at]! | (b[at + 1]! << 8) | (b[at + 2]! << 16);

/**
 * Checks a GPS EPO file (MediaTek's EPO.DAT): whole records, sets of the 32 GPS satellites, each
 * record of its set's hour, sets six hours apart; a record of satellite 0 is an empty slot.
 */
export function parseEpo(b: Uint8Array): Epo {
  const setLen = GPS_SATS * RECORD_LEN;
  if (b.length === 0 || b.length % setLen !== 0) {
    throw new Error(`not an EPO file of GPS sets: ${b.length} bytes`);
  }
  const sets = b.length / setLen;
  const firstHour = recordHour(b, 0);
  if (firstHour % SET_HOURS !== 0) throw new Error(`the first set starts at hour ${firstHour}, not on a set`);
  for (let i = 0; i < sets * GPS_SATS; i++) {
    const at = i * RECORD_LEN;
    const want = firstHour + Math.floor(i / GPS_SATS) * SET_HOURS;
    if (recordHour(b, at) !== want) throw new Error(`record ${i} is for hour ${recordHour(b, at)}, not ${want}`);
    // 0 for a satellite without predictions, which the watch skips
    const sv = b[at + 3]!;
    if (sv > GPS_SATS) throw new Error(`record ${i} is of satellite ${sv}, not a GPS one`);
  }
  return { firstHour, sets, perSet: GPS_SATS, records: b };
}

export interface UepoOptions {
  /** Now, Unix time in seconds. */
  nowS: number;
  /** Days to take from now, the sets left if fewer. */
  days: number;
  /** When the source published it, Unix time, 0 if unknown. */
  sourceUtc?: number;
  name?: string;
}

export interface Uepo {
  bytes: Uint8Array;
  firstHour: number;
  sets: number;
  /** Unix times it holds from and until. */
  start: number;
  end: number;
}

/** The sets from the one holding now, for the days asked, as the watch's UEPO file. */
export function buildUepo(epo: Epo, o: UepoOptions): Uepo {
  const now = gpsHour(o.nowS);
  const endHour = epo.firstHour + epo.sets * SET_HOURS;
  if (now >= endHour) throw new Error('the predictions have run out: they hold until ' + new Date(hourToUnix(endHour) * 1000).toISOString());
  const first = Math.max(0, Math.floor((now - epo.firstHour) / SET_HOURS));
  const sets = Math.min(epo.sets - first, Math.max(1, Math.round(o.days * (24 / SET_HOURS))));
  const setLen = epo.perSet * RECORD_LEN;
  const size = UEPO_HEADER_SIZE + sets * setLen;
  if (size > UEPO_MAX_SIZE) throw new Error(`${size} bytes is more than the watch takes`);
  const firstHour = epo.firstHour + first * SET_HOURS;
  const name = new TextEncoder().encode(o.name ?? 'MediaTek EPO GPS').slice(0, 23);

  const out = new Uint8Array(size);
  const head = new ByteWriter(UEPO_HEADER_SIZE)
    .bytes(new TextEncoder().encode('UEPO'))
    .u16(UEPO_VERSION)
    .u16(UEPO_HEADER_SIZE)
    .u32(size)
    .u32(0)
    .u32(firstHour)
    .u16(sets)
    .u16(epo.perSet)
    .u8(SYSTEM_GPS)
    .u8(0)
    .u16(0)
    .u32(o.sourceUtc ?? 0)
    .bytes(new Uint8Array(8))
    .bytes(name)
    .finish();
  out.set(head);
  out.set(epo.records.subarray(first * setLen, (first + sets) * setLen), UEPO_HEADER_SIZE);
  new DataView(out.buffer).setUint32(12, crc32(out.subarray(16)), true);
  return { bytes: out, firstHour, sets, start: hourToUnix(firstHour), end: hourToUnix(firstHour + sets * SET_HOURS) };
}
