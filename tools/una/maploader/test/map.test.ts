// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { describe, expect, it } from 'vitest';

import { classify, Cls, Geom } from '../src/classes.js';
import { buildMap, convertLayers, LEVELS, mergeLines } from '../src/convert.js';
import { crc32 } from '../src/crc32.js';
import { dumpUmap } from '../src/dump.js';
import { decodeMvt } from '../src/mvt.js';
import { decodeTile, decodeUmap, encodeTile, encodeUmap, type Feature } from '../src/umap.js';
import { encodeMvt } from './helpers.js';

const z14 = LEVELS[0]!;
const z12 = LEVELS[1]!;

describe('MVT decoder', () => {
  const tile = encodeMvt([
    {
      name: 'water',
      features: [
        {
          type: 3,
          id: 7,
          props: { class: 'lake' },
          parts: [
            [[0, 0], [4096, 0], [4096, 4096], [0, 4096]],
            [[1000, 1000], [1000, 2000], [2000, 2000], [2000, 1000]],
          ],
        },
      ],
    },
    {
      name: 'place',
      extent: 512,
      features: [
        { type: 1, props: { class: 'city', name: 'Zürich', 'name:latin': 'Zürich', rank: -3, capital: true, pop: 0.5 }, parts: [[[256, 128]]] },
      ],
    },
    {
      name: 'transportation',
      features: [{ type: 2, props: { class: 'primary' }, parts: [[[-100, 50], [5000, 60]], [[10, 10], [20, 20], [30, 10]]] }],
    },
  ]);
  const layers = decodeMvt(tile);

  it('reads layers, extents, properties', () => {
    expect([...layers.keys()]).toEqual(['water', 'place', 'transportation']);
    expect(layers.get('place')!.extent).toBe(512);
    const city = layers.get('place')!.features[0]!;
    expect(city.props).toEqual({ class: 'city', name: 'Zürich', 'name:latin': 'Zürich', rank: -3, capital: true, pop: 0.5 });
    expect(layers.get('water')!.features[0]!.id).toBe(7);
  });

  it('decodes geometry commands', () => {
    expect(layers.get('water')!.features[0]!.geometry).toEqual([
      [[0, 0], [4096, 0], [4096, 4096], [0, 4096]],
      [[1000, 1000], [1000, 2000], [2000, 2000], [2000, 1000]],
    ]);
    expect(layers.get('place')!.features[0]!.geometry).toEqual([[[256, 128]]]);
    expect(layers.get('transportation')!.features[0]!.geometry).toEqual([
      [[-100, 50], [5000, 60]],
      [[10, 10], [20, 20], [30, 10]],
    ]);
  });

  it('refuses a truncated tile', () => {
    expect(() => decodeMvt(tile.subarray(0, tile.length - 3))).toThrow();
  });

  it('converts to map features', () => {
    const f = convertLayers(layers, z14, { buildings: false });
    const water = f.find((x) => x.cls === Cls.Water)!;
    expect(water.parts).toEqual([
      [[0, 0], [1024, 0], [1024, 1024], [0, 1024]],
      [[250, 250], [250, 500], [500, 500], [500, 250]],
    ]);
    const city = f.find((x) => x.cls === Cls.City)!;
    expect(city).toEqual({ cls: Cls.City, geom: Geom.Point, parts: [[[512, 256]]], name: 'Zürich' });
    const roads = f.filter((x) => x.cls === Cls.Primary);
    // The long road clipped to the tile widened by 1/32 (32 units).
    expect(roads.map((r) => r.parts[0])).toContainEqual([[-25, 13], [1056, 15]]);
  });
});

describe('classes', () => {
  const o = { buildings: false, overview: false };
  it('maps OpenMapTiles classes', () => {
    expect(classify('water', { class: 'river' }, 3, o)).toBe(Cls.Water);
    expect(classify('landcover', { class: 'wood' }, 3, o)).toBe(Cls.Wood);
    expect(classify('landcover', { class: 'grass', subclass: 'park' }, 3, o)).toBe(Cls.Green);
    expect(classify('landcover', { class: 'farmland' }, 3, o)).toBe(0);
    expect(classify('landuse', { class: 'cemetery' }, 3, o)).toBe(Cls.Green);
    expect(classify('park', { class: 'park' }, 3, o)).toBe(Cls.Green);
    expect(classify('park', { class: 'state_forest' }, 3, o)).toBe(Cls.Wood);
    expect(classify('park', { class: 'nature_reserve' }, 3, o)).toBe(0);
    expect(classify('landuse', { class: 'residential' }, 3, o)).toBe(0);
    expect(classify('building', {}, 3, o)).toBe(0);
    expect(classify('building', {}, 3, { ...o, buildings: true })).toBe(Cls.Building);
    expect(classify('waterway', { class: 'stream' }, 2, o)).toBe(Cls.Waterway);
    expect(classify('waterway', { class: 'stream', brunnel: 'tunnel' }, 2, o)).toBe(0);
    expect(classify('waterway', { class: 'ditch' }, 2, o)).toBe(0);
    expect(classify('transportation', { class: 'motorway_link' }, 2, o)).toBe(Cls.Motorway);
    expect(classify('transportation', { class: 'rail' }, 2, o)).toBe(Cls.Rail);
    expect(classify('transportation', { class: 'rail', service: 'yard' }, 2, o)).toBe(0);
    expect(classify('transportation', { class: 'path', subclass: 'footway' }, 2, o)).toBe(Cls.Path);
    expect(classify('transportation', { class: 'path' }, 3, o)).toBe(0);
    expect(classify('place', { class: 'town' }, 1, o)).toBe(Cls.City);
    expect(classify('place', { class: 'hamlet' }, 1, o)).toBe(Cls.Suburb);
    expect(classify('mountain_peak', { class: 'peak' }, 1, o)).toBe(Cls.Peak);
  });

  it('keeps only the overview classes at zoom 12', () => {
    const ov = { buildings: true, overview: true };
    expect(classify('transportation', { class: 'tertiary' }, 2, ov)).toBe(Cls.Tertiary);
    expect(classify('transportation', { class: 'minor' }, 2, ov)).toBe(0);
    expect(classify('waterway', { class: 'stream' }, 2, ov)).toBe(0);
    expect(classify('waterway', { class: 'river' }, 2, ov)).toBe(Cls.Waterway);
    expect(classify('place', { class: 'suburb' }, 1, ov)).toBe(0);
    expect(classify('place', { class: 'village' }, 1, ov)).toBe(Cls.Village);
    expect(classify('building', {}, 3, ov)).toBe(0);
  });
});

describe('tile encoding', () => {
  it('encodes sections with deltas and a cursor reset per section', () => {
    const feats: Feature[] = [
      { cls: Cls.City, geom: Geom.Point, parts: [[[3, 4]]], name: 'A' },
      { cls: Cls.Minor, geom: Geom.Line, parts: [[[10, 10], [12, 9]]] },
      { cls: Cls.Water, geom: Geom.Polygon, parts: [[[1, 1], [2, 1], [2, 2]]] },
    ];
    const t = encodeTile(feats);
    // polygons: count 1, head 0x41, rings 1, n 3, (1,1) (1,0) (0,1) as zigzag
    const poly = [1, 0x41, 1, 3, 2, 2, 2, 0, 0, 2];
    // lines: count 1, head 0x2d, n 2, (10,10), (2,-1)
    const line = [1, 0x2d, 2, 20, 20, 4, 1];
    // points: count 1, head 0x98 | 0x80, (3,4), name
    const point = [1, 0x98, 6, 8, 1, 0x41];
    expect([...t]).toEqual([poly.length, line.length, ...poly, ...line, ...point]);
    expect(decodeTile(t)).toEqual([feats[2], feats[1], feats[0]]);
  });

  it('writes a count of 0 for an empty section, and no bytes for an empty tile', () => {
    expect(encodeTile([]).length).toBe(0);
    const t = encodeTile([{ cls: Cls.Peak, geom: Geom.Point, parts: [[[0, 0]]] }]);
    expect([...t]).toEqual([1, 1, 0, 0, 1, 27, 0, 0]);
    // A reader also takes zero-length sections.
    expect(decodeTile(new Uint8Array([0, 0, 1, 27, 0, 0]))).toEqual([{ cls: 27, geom: 0, parts: [[[0, 0]]] }]);
  });

  it('sorts by class within a section, stably', () => {
    const l = (cls: number, x: number): Feature => ({ cls, geom: Geom.Line, parts: [[[x, 0], [x, 1]]] });
    const out = decodeTile(encodeTile([l(18, 1), l(10, 2), l(13, 3), l(10, 4)]));
    expect(out.map((f) => [f.cls, f.parts[0]![0]![0]])).toEqual([[10, 2], [10, 4], [13, 3], [18, 1]]);
  });

  it('merges lines that meet', () => {
    const m = mergeLines([
      [[0, 0], [1, 0]],
      [[2, 0], [1, 0]],
      [[2, 0], [3, 0]],
      [[9, 9], [8, 8]],
    ]);
    expect(m.length).toBe(2);
    expect(m.find((l) => l.length === 4)!.map((p) => p[0]).sort()).toEqual([0, 1, 2, 3]);
  });
});

describe('map file', () => {
  const tile = encodeTile([{ cls: Cls.Water, geom: Geom.Polygon, parts: [[[0, 0], [10, 0], [10, 10]]] }]);
  const file = encodeUmap(
    {
      name: 'Test – ü',
      bbox: [8.5, 47.3, 8.6, 47.4],
      created: 1767225600,
      levels: [
        { z: 14, extentBits: 10, x0: 100, y0: 200, cols: 2, rows: 1, tiles: [tile, new Uint8Array(0)] },
        { z: 12, extentBits: 10, x0: 25, y0: 50, cols: 1, rows: 1, tiles: [tile] },
      ],
    },
    false,
  );

  it('writes the header, level table and indexes', () => {
    const v = new DataView(file.buffer);
    expect(new TextDecoder().decode(file.subarray(0, 4))).toBe('UMAP');
    expect(v.getUint16(4, true)).toBe(1);
    expect(v.getUint16(6, true)).toBe(64);
    expect(v.getUint32(8, true)).toBe(file.length);
    expect(v.getUint32(12, true)).toBe(crc32(file.subarray(16)));
    expect(file[16]).toBe(2);
    expect(file[17]).toBe(0);
    expect(v.getInt32(20, true)).toBe(473000000);
    expect(v.getInt32(24, true)).toBe(85000000);
    expect(v.getInt32(28, true)).toBe(474000000);
    expect(v.getInt32(32, true)).toBe(86000000);
    expect(v.getUint32(36, true)).toBe(1767225600);
    // Levels at 64: zoom, extent, x0, y0, cols, rows, index offset.
    expect([file[64], file[65], v.getUint16(68, true), v.getUint16(70, true), v.getUint16(72, true), v.getUint16(74, true)]).toEqual([14, 10, 100, 200, 2, 1]);
    const idx0 = v.getUint32(76, true);
    const idx1 = v.getUint32(92, true);
    expect(idx0).toBe(96);
    expect(idx1).toBe(96 + 3 * 4);
    const tiles = idx1 + 2 * 4;
    expect([v.getUint32(idx0, true), v.getUint32(idx0 + 4, true), v.getUint32(idx0 + 8, true)]).toEqual([tiles, tiles + tile.length, tiles + tile.length]);
    expect([v.getUint32(idx1, true), v.getUint32(idx1 + 4, true)]).toEqual([tiles + tile.length, file.length]);
  });

  it('reads back, and refuses a damaged file', () => {
    const m = decodeUmap(file);
    expect(m.header.name).toBe('Test – ü');
    expect(m.levels[0]!.tiles[1]!.length).toBe(0);
    const bad = file.slice();
    bad[bad.length - 1]! ^= 1;
    expect(() => decodeUmap(bad)).toThrow(/CRC/);
    expect(() => decodeUmap(file.subarray(0, file.length - 1))).toThrow();
  });

  it('cuts a long name to 23 bytes', () => {
    const f = encodeUmap({ name: 'x'.repeat(40), bbox: [0, 0, 1, 1], created: 0, levels: [{ z: 0, extentBits: 10, x0: 0, y0: 0, cols: 1, rows: 1, tiles: [new Uint8Array(0)] }] }, false);
    expect(decodeUmap(f).header.name).toBe('x'.repeat(23));
  });

  it('builds a whole map from tiles', async () => {
    const mvt = encodeMvt([
      { name: 'water', features: [{ type: 3, props: { class: 'lake' }, parts: [[[100, 100], [3000, 100], [3000, 3000], [100, 3000]]] }] },
      {
        name: 'transportation',
        features: [
          { type: 2, props: { class: 'minor' }, parts: [[[0, 0], [4000, 4000]]] },
          { type: 2, props: { class: 'motorway' }, parts: [[[0, 2000], [4000, 2000]]] },
        ],
      },
      { name: 'place', features: [{ type: 1, props: { class: 'suburb', name: 'Enge' }, parts: [[[2048, 2048]]] }] },
    ]);
    const res = await buildMap({ name: 'T', bbox: [8.53, 47.36, 8.55, 47.38], buildings: false, created: 1, tile: () => mvt });
    const m = decodeUmap(res.umap);
    expect(m.levels.map((l) => l.z)).toEqual([14, 12]);
    expect(m.header.flags).toBe(1);
    const z14f = decodeTile(m.levels[0]!.tiles[0]!);
    expect(z14f.map((f) => f.cls)).toEqual([Cls.Water, Cls.Minor, Cls.Motorway, Cls.Suburb]);
    const z12f = decodeTile(m.levels[1]!.tiles[0]!);
    expect(z12f.map((f) => f.cls)).toEqual([Cls.Water, Cls.Motorway]);
    expect(dumpUmap(res.umap)).toContain('point 26 512,512 name=Enge');
  });

  it('drops tiny polygons and small holes', () => {
    const mvt = encodeMvt([
      {
        name: 'water',
        features: [
          { type: 3, props: {}, parts: [[[0, 0], [8, 0], [8, 8], [0, 8]]] },
          { type: 3, props: {}, parts: [[[0, 0], [400, 0], [400, 400], [0, 400]], [[100, 100], [100, 104], [104, 104], [104, 100]]] },
        ],
      },
    ]);
    const f = convertLayers(decodeMvt(mvt), z12, { buildings: false });
    expect(f.length).toBe(1);
    expect(f[0]!.parts.length).toBe(1);
  });
});
