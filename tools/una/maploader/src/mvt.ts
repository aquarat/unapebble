// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// A small Mapbox Vector Tile (v2) decoder: protobuf by hand, geometry
// commands decoded to rings, lines and points in tile coordinates.

export type MvtValue = string | number | boolean;

export const MVT_POINT = 1;
export const MVT_LINE = 2;
export const MVT_POLYGON = 3;

export interface MvtFeature {
  id?: number;
  /** 1 point, 2 line string, 3 polygon (0 unknown). */
  type: number;
  props: Record<string, MvtValue>;
  /** Points: one part of one point each. Lines: one part per line. Polygons: one part per ring. */
  geometry: [number, number][][];
}

export interface MvtLayer {
  name: string;
  extent: number;
  features: MvtFeature[];
}

/** Protobuf wire reader. */
class Pbf {
  pos: number;
  constructor(
    readonly buf: Uint8Array,
    pos = 0,
    readonly end = buf.length,
  ) {
    this.pos = pos;
  }

  varint(): number {
    let v = 0;
    let mul = 1;
    for (let i = 0; i < 10; i++) {
      if (this.pos >= this.end) throw new RangeError('truncated varint');
      const b = this.buf[this.pos++]!;
      v += (b & 0x7f) * mul;
      if (b < 0x80) return v;
      mul *= 128;
    }
    throw new RangeError('varint too long');
  }

  /** A length-delimited field's bounds; moves past it. */
  sub(): [number, number] {
    const len = this.varint();
    const start = this.pos;
    if (start + len > this.end) throw new RangeError('truncated field');
    this.pos += len;
    return [start, start + len];
  }

  skip(wire: number): void {
    switch (wire) {
      case 0:
        this.varint();
        break;
      case 1:
        this.pos += 8;
        break;
      case 2:
        this.sub();
        break;
      case 5:
        this.pos += 4;
        break;
      default:
        throw new RangeError(`unknown wire type ${wire}`);
    }
    if (this.pos > this.end) throw new RangeError('truncated field');
  }
}

const textDecoder = new TextDecoder();

function zz64(n: number): number {
  // Zigzag for values up to 2^53: n is non-negative.
  return n % 2 === 0 ? n / 2 : -(n + 1) / 2;
}

function readValue(p: Pbf, end: number): MvtValue {
  let v: MvtValue = '';
  const view = new DataView(p.buf.buffer, p.buf.byteOffset, p.buf.byteLength);
  while (p.pos < end) {
    const tag = p.varint();
    const field = Math.floor(tag / 8);
    const wire = tag & 7;
    if (field === 1 && wire === 2) {
      const [s, e] = p.sub();
      v = textDecoder.decode(p.buf.subarray(s, e));
    } else if (field === 2 && wire === 5) {
      v = view.getFloat32(p.pos, true);
      p.pos += 4;
    } else if (field === 3 && wire === 1) {
      v = view.getFloat64(p.pos, true);
      p.pos += 8;
    } else if (field === 4 && wire === 0) {
      const u = p.varint();
      // int64: two's complement over 64 bits.
      v = u >= 2 ** 63 ? u - 2 ** 64 : u;
    } else if (field === 5 && wire === 0) {
      v = p.varint();
    } else if (field === 6 && wire === 0) {
      v = zz64(p.varint());
    } else if (field === 7 && wire === 0) {
      v = p.varint() !== 0;
    } else {
      p.skip(wire);
    }
  }
  return v;
}

function readPacked(p: Pbf, wire: number, out: number[]): void {
  if (wire === 2) {
    const [s, e] = p.sub();
    const q = new Pbf(p.buf, s, e);
    while (q.pos < e) out.push(q.varint());
  } else if (wire === 0) {
    out.push(p.varint());
  } else {
    p.skip(wire);
  }
}

/** Decodes geometry commands into parts (MoveTo starts a part). */
export function decodeGeometry(cmds: number[]): [number, number][][] {
  const parts: [number, number][][] = [];
  let cur: [number, number][] | null = null;
  let x = 0;
  let y = 0;
  let i = 0;
  while (i < cmds.length) {
    const ci = cmds[i++]!;
    const id = ci & 7;
    const count = ci >>> 3;
    if (id === 1 || id === 2) {
      for (let k = 0; k < count; k++) {
        if (i + 2 > cmds.length) throw new RangeError('truncated geometry');
        x += zz64(cmds[i++]!);
        y += zz64(cmds[i++]!);
        if (id === 1) {
          cur = [[x, y]];
          parts.push(cur);
        } else {
          if (!cur) throw new RangeError('LineTo before MoveTo');
          cur.push([x, y]);
        }
      }
    } else if (id === 7) {
      // ClosePath: rings are closed implicitly here.
    } else {
      throw new RangeError(`unknown geometry command ${id}`);
    }
  }
  return parts;
}

function readFeature(p: Pbf, end: number, keys: string[], values: MvtValue[]): MvtFeature {
  const tags: number[] = [];
  const cmds: number[] = [];
  let type = 0;
  let id: number | undefined;
  while (p.pos < end) {
    const tag = p.varint();
    const field = Math.floor(tag / 8);
    const wire = tag & 7;
    if (field === 1 && wire === 0) id = p.varint();
    else if (field === 2) readPacked(p, wire, tags);
    else if (field === 3 && wire === 0) type = p.varint();
    else if (field === 4) readPacked(p, wire, cmds);
    else p.skip(wire);
  }
  const props: Record<string, MvtValue> = {};
  for (let i = 0; i + 1 < tags.length; i += 2) {
    const k = keys[tags[i]!];
    const v = values[tags[i + 1]!];
    if (k !== undefined && v !== undefined) props[k] = v;
  }
  const f: MvtFeature = { type, props, geometry: decodeGeometry(cmds) };
  if (id !== undefined) f.id = id;
  return f;
}

function readLayer(p: Pbf, end: number): MvtLayer {
  let name = '';
  let extent = 4096;
  const keys: string[] = [];
  const values: MvtValue[] = [];
  const featureSpans: [number, number][] = [];
  while (p.pos < end) {
    const tag = p.varint();
    const field = Math.floor(tag / 8);
    const wire = tag & 7;
    if (field === 1 && wire === 2) {
      const [s, e] = p.sub();
      name = textDecoder.decode(p.buf.subarray(s, e));
    } else if (field === 2 && wire === 2) {
      featureSpans.push(p.sub());
    } else if (field === 3 && wire === 2) {
      const [s, e] = p.sub();
      keys.push(textDecoder.decode(p.buf.subarray(s, e)));
    } else if (field === 4 && wire === 2) {
      const [s, e] = p.sub();
      values.push(readValue(new Pbf(p.buf, s, e), e));
    } else if (field === 5 && wire === 0) {
      extent = p.varint();
    } else {
      p.skip(wire);
    }
  }
  // Features may come before the keys and values they refer to.
  const features = featureSpans.map(([s, e]) => readFeature(new Pbf(p.buf, s, e), e, keys, values));
  return { name, extent, features };
}

/** Decodes a tile (already decompressed) into its layers by name. */
export function decodeMvt(buf: Uint8Array): Map<string, MvtLayer> {
  const p = new Pbf(buf);
  const layers = new Map<string, MvtLayer>();
  while (p.pos < p.end) {
    const tag = p.varint();
    const field = Math.floor(tag / 8);
    const wire = tag & 7;
    if (field === 3 && wire === 2) {
      const [s, e] = p.sub();
      const layer = readLayer(new Pbf(buf, s, e), e);
      layers.set(layer.name, layer);
    } else {
      p.skip(wire);
    }
  }
  return layers;
}

/** Whether a tile is gzip compressed (some servers send .pbf without Content-Encoding). */
export function isGzip(b: Uint8Array): boolean {
  return b.length >= 2 && b[0] === 0x1f && b[1] === 0x8b;
}

export async function gunzip(b: Uint8Array): Promise<Uint8Array> {
  const ds = new DecompressionStream('gzip');
  const stream = new Blob([b as BlobPart]).stream().pipeThrough(ds);
  return new Uint8Array(await new Response(stream).arrayBuffer());
}
