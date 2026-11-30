// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { describe, expect, it } from 'vitest';

import { ByteReader, ByteWriter, unzigzag, utf8Truncate, zigzag } from '../src/bytes.js';
import { crc32 } from '../src/crc32.js';
import { clipLine, clipRing, quantise, ringArea, simplifyLine, simplifyRing, type Pt } from '../src/geom.js';
import { latToY, lonToX, tileRange, WORLD, xToLon, yToLat } from '../src/mercator.js';

describe('varint and zigzag', () => {
  it('zigzags as (v << 1) ^ (v >> 31)', () => {
    expect([0, -1, 1, -2, 2, 2147483647, -2147483648].map(zigzag)).toEqual([0, 1, 2, 3, 4, 4294967294, 4294967295]);
    for (const v of [0, 1, -1, 1000, -1000, 2147483647, -2147483648]) expect(unzigzag(zigzag(v))).toBe(v);
  });

  it('writes LEB128', () => {
    const w = new ByteWriter(1);
    w.varint(0).varint(127).varint(128).varint(300).varint(0xffffffff);
    expect([...w.finish()]).toEqual([0, 0x7f, 0x80, 0x01, 0xac, 0x02, 0xff, 0xff, 0xff, 0xff, 0x0f]);
    const r = new ByteReader(w.finish());
    expect([r.varint(), r.varint(), r.varint(), r.varint(), r.varint()]).toEqual([0, 127, 128, 300, 0xffffffff]);
  });

  it('writes signed deltas', () => {
    const w = new ByteWriter();
    w.svarint(-1).svarint(64).svarint(-65);
    expect([...w.finish()]).toEqual([1, 0x80, 0x01, 0x81, 0x01]);
    const r = new ByteReader(w.finish());
    expect([r.svarint(), r.svarint(), r.svarint()]).toEqual([-1, 64, -65]);
  });

  it('refuses out-of-range varints', () => {
    expect(() => new ByteWriter().varint(-1)).toThrow();
    expect(() => new ByteWriter().varint(2 ** 32)).toThrow();
    expect(() => new ByteReader(new Uint8Array([0x80, 0x80])).varint()).toThrow();
  });

  it('cuts UTF-8 on a character boundary', () => {
    expect(new TextDecoder().decode(utf8Truncate('Zürich', 2))).toBe('Z');
    expect(new TextDecoder().decode(utf8Truncate('Zürich', 3))).toBe('Zü');
    expect(utf8Truncate('東京', 5).length).toBe(3);
  });
});

describe('CRC-32', () => {
  it('is zlib’s', () => {
    expect(crc32(new TextEncoder().encode('123456789'))).toBe(0xcbf43926);
    expect(crc32(new Uint8Array(0))).toBe(0);
    const a = new TextEncoder().encode('hello ');
    const b = new TextEncoder().encode('world');
    expect(crc32(b, crc32(a))).toBe(crc32(new TextEncoder().encode('hello world')));
  });
});

describe('Web Mercator', () => {
  it('maps the world to 2^28 units', () => {
    expect(lonToX(-180)).toBe(0);
    expect(lonToX(180)).toBe(WORLD);
    expect(latToY(0)).toBeCloseTo(WORLD / 2, 3);
    expect(xToLon(lonToX(8.54))).toBeCloseTo(8.54, 9);
    expect(yToLat(latToY(47.37))).toBeCloseTo(47.37, 9);
  });

  it('finds the tiles of a box', () => {
    // Zurich main station is in z14 tile 8580/5737.
    const r = tileRange([8.539, 47.377, 8.541, 47.379], 14);
    expect(r).toEqual({ z: 14, x0: 8580, y0: 5737, cols: 1, rows: 1 });
    const big = tileRange([8.35, 47.25, 8.75, 47.5], 12);
    expect(big.cols * big.rows).toBeGreaterThan(1);
  });
});

describe('clipping', () => {
  it('clips a ring to the square (Sutherland-Hodgman)', () => {
    const ring: Pt[] = [
      [-10, -10],
      [50, -10],
      [50, 50],
      [-10, 50],
    ];
    const c = clipRing(ring, 0, 100);
    expect(Math.abs(ringArea(c))).toBe(2500);
    for (const p of c) for (const v of p) expect(v).toBeGreaterThanOrEqual(0);
    expect(clipRing([[200, 200], [300, 200], [300, 300]], 0, 100)).toEqual([]);
    const inside: Pt[] = [[10, 10], [20, 10], [20, 20]];
    expect(clipRing(inside, 0, 100)).toEqual(inside);
  });

  it('keeps the winding of a clipped ring', () => {
    const cw: Pt[] = [[-5, -5], [105, -5], [105, 105], [-5, 105]];
    expect(ringArea(clipRing(cw, 0, 100))).toBe(10000);
    expect(ringArea(clipRing(cw.slice().reverse(), 0, 100))).toBe(-10000);
  });

  it('clips a line into pieces', () => {
    const line: Pt[] = [
      [-50, 50],
      [50, 50],
      [150, 50],
      [150, 60],
      [50, 60],
    ];
    const pieces = clipLine(line, 0, 100);
    expect(pieces).toEqual([
      [
        [0, 50],
        [50, 50],
        [100, 50],
      ],
      [
        [100, 60],
        [50, 60],
      ],
    ]);
    expect(clipLine([[200, 0], [300, 0]], 0, 100)).toEqual([]);
    expect(clipLine([[-10, -10], [110, 110]], 0, 100)).toEqual([[[0, 0], [100, 100]]]);
  });
});

describe('simplification', () => {
  it('drops points within the tolerance (Douglas-Peucker)', () => {
    const line: Pt[] = [
      [0, 0],
      [1, 0.4],
      [2, -0.3],
      [3, 0],
      [4, 5],
      [5, 0],
    ];
    expect(simplifyLine(line, 1)).toEqual([[0, 0], [3, 0], [4, 5], [5, 0]]);
    expect(simplifyLine(line, 0)).toEqual(line);
    expect(simplifyLine(line, 10)).toEqual([[0, 0], [5, 0]]);
  });

  it('simplifies rings, keeping their shape', () => {
    const ring: Pt[] = [];
    for (let i = 0; i < 100; i++) ring.push([i, 0.2 * Math.sin(i)]);
    ring.push([100, 50], [0, 50]);
    const s = simplifyRing(ring, 1);
    expect(s.length).toBe(4);
  });

  it('quantises and drops repeated points', () => {
    expect(quantise([[0.2, 0.1], [0.4, -0.3], [1.6, 1], [1.5, 1.4]], false)).toEqual([[0, 0], [2, 1]]);
    expect(quantise([[0, 0], [5, 0], [5, 5], [0.1, 0.2]], true)).toEqual([[0, 0], [5, 0], [5, 5]]);
  });
});
