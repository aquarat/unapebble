// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// OpenMapTiles vector tiles to map file tiles: classify, clip, simplify,
// quantise, merge, and the whole map from a bounding box.

import { classGeom, classify, featureName, Geom } from './classes.js';
import { clipLine, clipRing, lineLength, quantise, ringArea, simplifyLine, simplifyRing, type Pt } from './geom.js';
import { tileCount, tileRange, type BBox, type TileRange } from './mercator.js';
import { decodeMvt, MVT_LINE, MVT_POINT, MVT_POLYGON, type MvtLayer } from './mvt.js';
import { encodeTile, encodeUmap, type Feature, type LevelData } from './umap.js';

export interface LevelSpec {
  z: number;
  extentBits: number;
  /** Keep only the overview classes. */
  overview: boolean;
  /** Douglas-Peucker tolerance, in units. */
  simplify: number;
  /** Smallest polygon ring kept, in square units. */
  minArea: number;
  /** Shortest line kept, in units. */
  minLength: number;
}

/** The loader's two levels: detail at zoom 14, overview at zoom 12. */
export const LEVELS: readonly LevelSpec[] = [
  { z: 14, extentBits: 10, overview: false, simplify: 1, minArea: 12, minLength: 0 },
  { z: 12, extentBits: 10, overview: true, simplify: 1, minArea: 200, minLength: 8 },
];

/** OpenFreeMap's terms: one download at most 3,000 tiles and 50 MB. */
export const MAX_TILES = 3000;
export const MAX_DOWNLOAD_BYTES = 50 * 1000 * 1000;

export interface TileOptions {
  buildings: boolean;
}

/** Converts one decoded vector tile into the features of the same tile at a level. */
export function convertLayers(layers: Map<string, MvtLayer>, spec: LevelSpec, opts: TileOptions): Feature[] {
  const S = 2 ** spec.extentBits;
  const pad = S / 32;
  const out: Feature[] = [];
  const lines = new Map<number, Pt[][]>();

  for (const layer of layers.values()) {
    const k = S / layer.extent;
    for (const f of layer.features) {
      const cls = classify(layer.name, f.props, f.type, { buildings: opts.buildings, overview: spec.overview });
      if (!cls) continue;
      const geom = classGeom(cls);
      const scaled = f.geometry.map((part) => part.map(([x, y]): Pt => [x * k, y * k]));

      if (geom === Geom.Polygon && f.type === MVT_POLYGON) {
        let rings: Pt[][] | null = null;
        const flush = () => {
          if (rings && rings.length) out.push({ cls, geom, parts: rings });
          rings = null;
        };
        for (const ring of scaled) {
          const a = ringArea(ring);
          if (a === 0) continue;
          const outer = a > 0;
          if (outer) flush();
          else if (!rings) continue; // a hole without its outer ring (dropped)
          const q = quantise(simplifyRing(clipRing(ring, 0, S), spec.simplify), true);
          if (q.length < 3 || Math.abs(ringArea(q)) < spec.minArea) {
            if (outer) rings = [];
            continue;
          }
          if (outer) rings = [q];
          else if (rings!.length) rings!.push(q);
        }
        flush();
      } else if (geom === Geom.Line && f.type === MVT_LINE) {
        let list = lines.get(cls);
        if (!list) lines.set(cls, (list = []));
        for (const line of scaled) {
          for (const piece of clipLine(line, -pad, S + pad)) {
            const q = quantise(simplifyLine(piece, spec.simplify), false);
            if (q.length >= 2) list.push(q);
          }
        }
      } else if (geom === Geom.Point && f.type === MVT_POINT) {
        for (const part of scaled) {
          const p = part[0];
          if (!p) continue;
          const x = Math.round(p[0]);
          const y = Math.round(p[1]);
          if (x < 0 || y < 0 || x >= S || y >= S) continue; // in the neighbour's buffer
          const name = featureName(f.props);
          const feat: Feature = { cls, geom, parts: [[[x, y]]] };
          if (name) feat.name = name;
          out.push(feat);
        }
      }
    }
  }

  for (const [cls, list] of lines) {
    for (const line of mergeLines(list)) {
      if (lineLength(line) >= Math.max(spec.minLength, 1e-9)) out.push({ cls, geom: Geom.Line, parts: [line] });
    }
  }
  return out;
}

const key = (p: Pt) => `${p[0]},${p[1]}`;

/**
 * Joins lines of one class that meet end to end (either way round), so that a
 * road split into many ways is one feature: fewer heads, counts and jumps.
 */
export function mergeLines(lines: Pt[][]): Pt[][] {
  const alive = lines.map((l) => l.slice());
  const done = new Uint8Array(alive.length);
  const ends = new Map<string, number[]>();
  const add = (k: string, i: number) => {
    const a = ends.get(k);
    if (a) a.push(i);
    else ends.set(k, [i]);
  };
  alive.forEach((l, i) => {
    add(key(l[0]!), i);
    add(key(l[l.length - 1]!), i);
  });
  const take = (k: string, not: number): number => {
    const a = ends.get(k);
    if (!a) return -1;
    for (let j = 0; j < a.length; j++) {
      const i = a[j]!;
      if (i !== not && !done[i]) return i;
    }
    return -1;
  };
  const out: Pt[][] = [];
  for (let i = 0; i < alive.length; i++) {
    if (done[i]) continue;
    done[i] = 1;
    let line = alive[i]!;
    // Grow at the end, then at the start.
    for (let pass = 0; pass < 2; pass++) {
      for (;;) {
        const tail = line[line.length - 1]!;
        const j = take(key(tail), i);
        if (j < 0) break;
        done[j] = 1;
        let other = alive[j]!;
        if (key(other[0]!) !== key(tail)) other = other.slice().reverse();
        line = line.concat(other.slice(1));
      }
      line.reverse();
    }
    out.push(line);
  }
  return out;
}

export interface PlannedLevel {
  spec: LevelSpec;
  range: TileRange;
}

export function planLevels(bbox: BBox, levels: readonly LevelSpec[] = LEVELS): PlannedLevel[] {
  return levels.map((spec) => ({ spec, range: tileRange(bbox, spec.z) }));
}

export function plannedTiles(plan: PlannedLevel[]): { z: number; x: number; y: number }[] {
  const out: { z: number; x: number; y: number }[] = [];
  for (const { range: r } of plan) {
    for (let row = 0; row < r.rows; row++) {
      for (let col = 0; col < r.cols; col++) out.push({ z: r.z, x: r.x0 + col, y: r.y0 + row });
    }
  }
  return out;
}

export function totalTiles(plan: PlannedLevel[]): number {
  return plan.reduce((n, l) => n + tileCount(l.range), 0);
}

/** A rough output size from experience (Zurich: see the README). */
export function estimateBytes(plan: PlannedLevel[], buildings: boolean): number {
  let n = 0;
  for (const l of plan) {
    const per = l.spec.overview ? 8000 : buildings ? 16000 : 8100;
    n += tileCount(l.range) * per;
  }
  return n;
}

export interface BuildOptions extends TileOptions {
  name: string;
  bbox: BBox;
  /** Unix time; now if omitted. */
  created?: number;
  levels?: readonly LevelSpec[];
  /** A decompressed vector tile, or null for an empty one. */
  tile: (z: number, x: number, y: number) => Uint8Array | null | undefined;
  onProgress?: (done: number, total: number) => void;
}

export interface BuildResult {
  umap: Uint8Array;
  levels: LevelData[];
}

/** Builds the map file; async so that a page can show progress between tiles. */
export async function buildMap(opts: BuildOptions): Promise<BuildResult> {
  const plan = planLevels(opts.bbox, opts.levels ?? LEVELS);
  const total = totalTiles(plan);
  let done = 0;
  let names = false;
  const levels: LevelData[] = [];
  for (const { spec, range: r } of plan) {
    const tiles: Uint8Array[] = [];
    for (let row = 0; row < r.rows; row++) {
      for (let col = 0; col < r.cols; col++) {
        const mvt = opts.tile(r.z, r.x0 + col, r.y0 + row);
        const feats = mvt && mvt.length ? convertLayers(decodeMvt(mvt), spec, opts) : [];
        if (feats.some((f) => f.name)) names = true;
        tiles.push(encodeTile(feats));
        done++;
        if (done % 16 === 0) {
          opts.onProgress?.(done, total);
          await new Promise((res) => setTimeout(res, 0));
        }
      }
    }
    levels.push({ z: r.z, extentBits: spec.extentBits, x0: r.x0, y0: r.y0, cols: r.cols, rows: r.rows, tiles });
  }
  opts.onProgress?.(total, total);
  const umap = encodeUmap(
    { name: opts.name, bbox: opts.bbox, created: opts.created ?? Math.floor(Date.now() / 1000), levels },
    names,
  );
  return { umap, levels };
}
