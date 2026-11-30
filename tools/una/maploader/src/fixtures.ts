// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Writes the firmware tests' fixtures (tests/fixtures/maps): a small map and
// route with their canonical dumps, and a scripted host-to-watch session.
//
//   node cli-dist/fixtures.js ../../../tests/fixtures/maps

import { writeFile } from 'node:fs/promises';
import { join } from 'node:path';

import { concat } from './bytes.js';
import { Cls, Geom } from './classes.js';
import { crc32 } from './crc32.js';
import { dumpUmap, dumpUrte } from './dump.js';
import { buildUepo, GPS_SATS, hourToUnix, parseEpo, RECORD_LEN } from './epo.js';
import { WORLD, xToLon, yToLat, type BBox } from './mercator.js';
import { begin, data, describeFrame, end, hello, Kind, splitFrames } from './protocol.js';
import { encodeUrte, type LatLon } from './route.js';
import { encodeTile, encodeUmap, type Feature } from './umap.js';

const P = Geom.Polygon;
const L = Geom.Line;
const T = Geom.Point;

/** Fixed, so that the files do not change from run to run: 2026-01-01T00:00:00Z. */
export const FIXTURE_CREATED = 1767225600;

export function smallMap(): Uint8Array {
  // Level 0: zoom 14, 2 x 2 tiles over Zurich; level 1: zoom 12, the tile holding them.
  const z0 = { z: 14, x0: 8580, y0: 5735, cols: 2, rows: 2 };
  const z1 = { z: 12, x0: 2145, y0: 1433, cols: 1, rows: 1 };

  const t00: Feature[] = [
    // Given out of class order: the encoder sorts each section by class.
    { cls: Cls.Minor, geom: L, parts: [[[-20, 500], [300, 520], [1040, 530]]] },
    { cls: Cls.City, geom: T, parts: [[[512, 300]]], name: 'Zürich' },
    {
      cls: Cls.Water,
      geom: P,
      parts: [
        [[100, 100], [600, 100], [600, 600], [100, 600]],
        [[200, 200], [200, 400], [400, 400], [400, 200]],
      ],
    },
    { cls: Cls.Path, geom: L, parts: [[[0, 0], [1, 1], [1023, 1023]]] },
    { cls: Cls.Green, geom: P, parts: [[[700, 700], [1024, 700], [1024, 1024]]] },
    { cls: Cls.Building, geom: P, parts: [[[650, 50], [690, 50], [690, 80], [650, 80]]] },
    { cls: Cls.Peak, geom: T, parts: [[[1023, 0]]] },
  ];
  const t01: Feature[] = [
    { cls: Cls.Waterway, geom: L, parts: [[[-32, -5], [250, 400], [500, 1055]]], name: 'Limmat' },
    { cls: Cls.Wood, geom: P, parts: [[[0, 0], [300, 0], [300, 300], [0, 300]]], name: 'Wald – Üto' },
    { cls: Cls.Motorway, geom: L, parts: [[[1056, 10], [-31, 990]]] },
  ];
  const t11: Feature[] = [
    { cls: Cls.Suburb, geom: T, parts: [[[10, 20]]], name: 'Enge' },
    { cls: Cls.Village, geom: T, parts: [[[900, 950]]], name: 'Café 東京' },
  ];
  const o00: Feature[] = [
    { cls: Cls.Motorway, geom: L, parts: [[[0, 512], [1023, 600]]] },
    { cls: Cls.Wood, geom: P, parts: [[[10, 10], [200, 10], [100, 150]]] },
    { cls: Cls.City, geom: T, parts: [[[535, 335]]], name: 'Zürich' },
  ];

  const side0 = WORLD / 2 ** z0.z;
  const bbox: BBox = [
    xToLon(z0.x0 * side0),
    yToLat((z0.y0 + z0.rows) * side0),
    xToLon((z0.x0 + z0.cols) * side0),
    yToLat(z0.y0 * side0),
  ];
  return encodeUmap(
    {
      name: 'Zürich fixture',
      bbox,
      created: FIXTURE_CREATED,
      levels: [
        { ...z0, extentBits: 10, tiles: [encodeTile(t00), encodeTile([]), encodeTile(t01), encodeTile(t11)] },
        { ...z1, extentBits: 10, tiles: [encodeTile(o00)] },
      ],
    },
    true,
  );
}

export function smallRoute(): Uint8Array {
  const pts: LatLon[] = [
    [47.3769, 8.5417],
    [47.37, 8.53],
    [47.3497, 8.4917],
    [47.36, 8.52],
    [47.3769, 8.5417],
  ];
  return encodeUrte('Üetliberg loop', pts);
}

/** GPS orbit records of EPO's layout, from a GPS hour, a pattern in place of the orbits. */
export function syntheticEpo(firstHour: number, sets: number): Uint8Array {
  const b = new Uint8Array(sets * GPS_SATS * RECORD_LEN);
  for (let i = 0; i < sets * GPS_SATS; i++) {
    const at = i * RECORD_LEN;
    const hour = firstHour + Math.floor(i / GPS_SATS) * 6;
    b[at] = hour & 0xff;
    b[at + 1] = (hour >> 8) & 0xff;
    b[at + 2] = (hour >> 16) & 0xff;
    b[at + 3] = 1 + (i % GPS_SATS);
    for (let k = 4; k < RECORD_LEN; k++) b[at + k] = (i * 7 + k) & 0xff;
  }
  return b;
}

/** Two sets from 2026-11-30 00:00 GPS, as the watch stores them. */
export function smallEpo(): Uint8Array {
  const first = 411120;
  return buildUepo(parseEpo(syntheticEpo(first, 4)), {
    nowS: hourToUnix(first) + 3600,
    days: 0.5,
    sourceUtc: FIXTURE_CREATED,
    name: 'Fixture EPO',
  }).bytes;
}

/** HELLO, BEGIN (the route), its bytes in 3 DATA frames, END. */
export function session(route: Uint8Array): Uint8Array {
  const n = route.length;
  const cut = [0, Math.ceil(n / 3), Math.ceil((2 * n) / 3), n];
  const frames = [hello(), begin(Kind.Route, n, crc32(route))];
  for (let i = 0; i < 3; i++) frames.push(data(cut[i]!, route.subarray(cut[i]!, cut[i + 1]!)));
  frames.push(end());
  return concat(frames);
}

export function sessionText(bin: Uint8Array): string {
  const out: string[] = [];
  let at = 0;
  splitFrames(bin).forEach((f, i) => {
    out.push(`frame ${i} at=${at} len=${1 + f.payload.length} ${describeFrame(f)}`);
    at += 3 + f.payload.length;
  });
  return out.join('\n') + '\n';
}

async function main(dir: string): Promise<void> {
  const umap = smallMap();
  const urte = smallRoute();
  const sess = session(urte);
  const files: [string, Uint8Array | string][] = [
    ['small.umap', umap],
    ['small.umap.txt', dumpUmap(umap)],
    ['small.urte', urte],
    ['small.urte.txt', dumpUrte(urte)],
    ['session.bin', sess],
    ['session.txt', sessionText(sess)],
    ['small.uepo', smallEpo()],
  ];
  for (const [name, content] of files) {
    await writeFile(join(dir, name), content);
    console.log(`${join(dir, name)}: ${content.length} ${typeof content === 'string' ? 'characters' : 'bytes'}`);
  }
}

if (process.argv[1] && /fixtures\.[jt]s$/.test(process.argv[1])) {
  const dir = process.argv[2];
  if (!dir) {
    console.error('usage: fixtures.js OUTDIR');
    process.exit(2);
  }
  main(dir).catch((e: unknown) => {
    console.error(e);
    process.exit(1);
  });
}
