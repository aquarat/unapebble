// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The map file (UMAP): tiles, levels, header; writing and reading.

import { ByteReader, ByteWriter, fromFixed, fromUtf8, utf8Truncate } from './bytes.js';
import { Geom, type GeomType } from './classes.js';
import { crc32 } from './crc32.js';
import type { Pt } from './geom.js';
import { e7, type BBox } from './mercator.js';

export const UMAP_MAGIC = 'UMAP';
export const UMAP_VERSION = 1;
export const UMAP_HEADER_SIZE = 64;
export const UMAP_LEVEL_SIZE = 16;
export const CRC_START = 16;
export const NAME_LEN = 24;
/** Longest file name kept, so that it stays NUL terminated in its 24 bytes. */
export const NAME_MAX = NAME_LEN - 1;
export const FEATURE_NAME_MAX = 63;
export const F_NAMES = 0x01;
export const HEAD_NAME = 0x80;

/** A feature in tile coordinates (integers once quantised). */
export interface Feature {
  cls: number;
  geom: GeomType;
  /** Point: [[p]]. Line: [points]. Polygon: rings, outer first. */
  parts: Pt[][];
  name?: string;
}

/** Encodes a tile's features; no features is an empty tile (no bytes). */
export function encodeTile(features: Feature[]): Uint8Array {
  if (features.length === 0) return new Uint8Array(0);
  const sections: Feature[][] = [[], [], []];
  for (const f of features) {
    const s = f.geom === Geom.Polygon ? 0 : f.geom === Geom.Line ? 1 : 2;
    sections[s]!.push(f);
  }
  const bytes = sections.map((fs) => {
    // Stable sort: by class, ascending.
    const sorted = fs.map((f, i) => [f, i] as const).sort((a, b) => a[0].cls - b[0].cls || a[1] - b[1]);
    const w = new ByteWriter();
    w.varint(sorted.length);
    let cx = 0;
    let cy = 0;
    const pt = (p: Pt) => {
      const x = p[0];
      const y = p[1];
      if (!Number.isInteger(x) || !Number.isInteger(y)) throw new RangeError(`unquantised point ${x},${y}`);
      w.svarint(x - cx).svarint(y - cy);
      cx = x;
      cy = y;
    };
    for (const [f] of sorted) {
      const name = f.name ? utf8Truncate(f.name, FEATURE_NAME_MAX) : undefined;
      if (f.cls < 0 || f.cls > 31) throw new RangeError(`class ${f.cls}`);
      w.u8(f.cls | (f.geom << 5) | (name && name.length ? HEAD_NAME : 0));
      if (f.geom === Geom.Point) {
        pt(f.parts[0]![0]!);
      } else if (f.geom === Geom.Line) {
        const line = f.parts[0]!;
        if (line.length < 2) throw new RangeError('line of fewer than 2 points');
        w.varint(line.length);
        for (const p of line) pt(p);
      } else {
        w.varint(f.parts.length);
        for (const ring of f.parts) {
          if (ring.length < 3) throw new RangeError('ring of fewer than 3 points');
          w.varint(ring.length);
          for (const p of ring) pt(p);
        }
      }
      if (name && name.length) w.varint(name.length).bytes(name);
    }
    return w.finish();
  });
  const out = new ByteWriter();
  out.varint(bytes[0]!.length).varint(bytes[1]!.length);
  for (const b of bytes) out.bytes(b);
  return out.finish();
}

/** Decodes a tile's features, in file order. An empty section may also be 0 bytes. */
export function decodeTile(tile: Uint8Array): Feature[] {
  if (tile.length === 0) return [];
  const r = new ByteReader(tile);
  const polyBytes = r.varint();
  const lineBytes = r.varint();
  const start = r.pos;
  const spans: [number, number][] = [
    [start, start + polyBytes],
    [start + polyBytes, start + polyBytes + lineBytes],
    [start + polyBytes + lineBytes, tile.length],
  ];
  if (spans[2]![0] > tile.length) throw new RangeError('section lengths past the tile');
  const out: Feature[] = [];
  for (let s = 0; s < 3; s++) {
    const [a, b] = spans[s]!;
    if (a === b) continue;
    const sr = new ByteReader(tile, a, b);
    const count = sr.varint();
    let cx = 0;
    let cy = 0;
    const pt = (): Pt => {
      cx += sr.svarint();
      cy += sr.svarint();
      return [cx, cy];
    };
    for (let i = 0; i < count; i++) {
      const head = sr.u8();
      const cls = head & 0x1f;
      const geom = ((head >> 5) & 3) as GeomType;
      const want = s === 0 ? Geom.Polygon : s === 1 ? Geom.Line : Geom.Point;
      if (geom !== want) throw new RangeError(`geometry ${geom} in section ${s}`);
      const parts: Pt[][] = [];
      if (geom === Geom.Point) {
        parts.push([pt()]);
      } else if (geom === Geom.Line) {
        const n = sr.varint();
        if (n < 2) throw new RangeError('short line');
        const line: Pt[] = [];
        for (let k = 0; k < n; k++) line.push(pt());
        parts.push(line);
      } else {
        const rings = sr.varint();
        for (let k = 0; k < rings; k++) {
          const n = sr.varint();
          if (n < 3) throw new RangeError('short ring');
          const ring: Pt[] = [];
          for (let j = 0; j < n; j++) ring.push(pt());
          parts.push(ring);
        }
      }
      const f: Feature = { cls, geom, parts };
      if (head & HEAD_NAME) {
        const n = sr.varint();
        if (n > FEATURE_NAME_MAX) throw new RangeError('name too long');
        f.name = fromUtf8(sr.bytes(n));
      }
      out.push(f);
    }
    if (sr.pos !== b) throw new RangeError(`section ${s}: ${b - sr.pos} bytes left over`);
  }
  return out;
}

export interface LevelData {
  z: number;
  extentBits: number;
  x0: number;
  y0: number;
  cols: number;
  rows: number;
  /** Encoded tiles, row-major (r * cols + c); empty arrays for empty tiles. */
  tiles: Uint8Array[];
}

export interface UmapData {
  name: string;
  bbox: BBox;
  created: number;
  levels: LevelData[];
}

/**
 * Writes a map file: header, level table, indexes, then the tiles level by
 * level. hasNames sets the header flag "features carry names".
 */
export function encodeUmap(m: UmapData, hasNames: boolean): Uint8Array {
  if (m.levels.length < 1 || m.levels.length > 4) throw new RangeError('1 to 4 levels');
  const w = new ByteWriter(1 << 16);
  const [minLon, minLat, maxLon, maxLat] = m.bbox;
  w.bytes(new TextEncoder().encode(UMAP_MAGIC)).u16(UMAP_VERSION).u16(UMAP_HEADER_SIZE);
  w.u32(0).u32(0); // size, CRC: below
  w.u8(m.levels.length).u8(hasNames ? F_NAMES : 0).u16(0);
  w.i32(e7(minLat)).i32(e7(minLon)).i32(e7(maxLat)).i32(e7(maxLon));
  w.u32(m.created);
  w.fixed(utf8Truncate(m.name, NAME_MAX), NAME_LEN);

  let at = UMAP_HEADER_SIZE + UMAP_LEVEL_SIZE * m.levels.length;
  const indexAt: number[] = [];
  for (const l of m.levels) {
    if (l.tiles.length !== l.cols * l.rows) throw new RangeError('tiles do not match the grid');
    indexAt.push(at);
    at += 4 * (l.cols * l.rows + 1);
  }
  m.levels.forEach((l, i) => {
    w.u8(l.z).u8(l.extentBits).u16(0).u16(l.x0).u16(l.y0).u16(l.cols).u16(l.rows).u32(indexAt[i]!);
  });
  for (const l of m.levels) {
    for (const t of l.tiles) {
      w.u32(at);
      at += t.length;
    }
    w.u32(at);
  }
  for (const l of m.levels) for (const t of l.tiles) w.bytes(t);
  const out = w.finish();
  if (out.length !== at) throw new Error('layout mismatch');
  const view = new DataView(out.buffer);
  view.setUint32(8, out.length, true);
  view.setUint32(12, crc32(out.subarray(CRC_START)), true);
  return out;
}

export interface UmapHeader {
  version: number;
  fileSize: number;
  crc: number;
  flags: number;
  /** min lat, min lon, max lat, max lon, 1e-7 degrees. */
  bboxE7: [number, number, number, number];
  created: number;
  name: string;
}

export interface DecodedUmap {
  header: UmapHeader;
  levels: (Omit<LevelData, 'tiles'> & { indexOffset: number; tiles: Uint8Array[] })[];
}

/** Reads and checks a map file. */
export function decodeUmap(b: Uint8Array): DecodedUmap {
  const r = new ByteReader(b);
  if (fromUtf8(r.bytes(4)) !== UMAP_MAGIC) throw new Error('not a UMAP file');
  const version = r.u16();
  const headerSize = r.u16();
  if (version !== UMAP_VERSION || headerSize !== UMAP_HEADER_SIZE) throw new Error(`UMAP version ${version}`);
  const fileSize = r.u32();
  const crc = r.u32();
  if (fileSize !== b.length) throw new Error(`file size ${fileSize}, have ${b.length}`);
  if (crc32(b.subarray(CRC_START)) !== crc) throw new Error('CRC mismatch');
  const numLevels = r.u8();
  const flags = r.u8();
  r.u16();
  const bboxE7: [number, number, number, number] = [r.i32(), r.i32(), r.i32(), r.i32()];
  const created = r.u32();
  const name = fromFixed(r.bytes(NAME_LEN));
  if (numLevels < 1 || numLevels > 4) throw new Error(`${numLevels} levels`);
  const levels: DecodedUmap['levels'] = [];
  for (let i = 0; i < numLevels; i++) {
    const z = r.u8();
    const extentBits = r.u8();
    r.u16();
    const x0 = r.u16();
    const y0 = r.u16();
    const cols = r.u16();
    const rows = r.u16();
    const indexOffset = r.u32();
    const ir = new ByteReader(b, indexOffset);
    const offs: number[] = [];
    for (let k = 0; k <= cols * rows; k++) offs.push(ir.u32());
    const tiles: Uint8Array[] = [];
    for (let k = 0; k < cols * rows; k++) {
      const s = offs[k]!;
      const e = offs[k + 1]!;
      if (e < s || e > b.length) throw new Error(`level ${i} tile ${k}: bad offsets`);
      tiles.push(b.subarray(s, e));
    }
    levels.push({ z, extentBits, x0, y0, cols, rows, indexOffset, tiles });
  }
  return { header: { version, fileSize, crc, flags, bboxE7, created, name }, levels };
}
