// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Text dumps of map and route files (the canonical form the firmware's tests
// reproduce) and statistics.

import { CLASS_NAMES, Geom } from './classes.js';
import { decodeUrte } from './route.js';
import { decodeTile, decodeUmap, type Feature } from './umap.js';

const pts = (ps: [number, number][]) => ps.map(([x, y]) => `${x},${y}`).join(' ');
const nm = (f: Feature) => (f.name !== undefined ? ` name=${f.name}` : '');

/**
 * The canonical dump, one line each:
 *   level <i> z=<z> e=<extent_bits> x0=<> y0=<> cols=<> rows=<>
 *   tile <level> <col> <row> bytes=<n>           (non-empty tiles, index order)
 *   poly <class> rings=<k>[ name=..] / ring <x>,<y> ...
 *   line <class> <x>,<y> ...[ name=..]
 *   point <class> <x>,<y>[ name=..]
 */
export function dumpUmap(b: Uint8Array): string {
  const m = decodeUmap(b);
  const out: string[] = [];
  m.levels.forEach((l, i) => {
    out.push(`level ${i} z=${l.z} e=${l.extentBits} x0=${l.x0} y0=${l.y0} cols=${l.cols} rows=${l.rows}`);
  });
  m.levels.forEach((l, i) => {
    l.tiles.forEach((t, k) => {
      if (!t.length) return;
      out.push(`tile ${i} ${k % l.cols} ${Math.floor(k / l.cols)} bytes=${t.length}`);
      for (const f of decodeTile(t)) {
        if (f.geom === Geom.Polygon) {
          out.push(`poly ${f.cls} rings=${f.parts.length}${nm(f)}`);
          for (const r of f.parts) out.push(`ring ${pts(r)}`);
        } else if (f.geom === Geom.Line) {
          out.push(`line ${f.cls} ${pts(f.parts[0]!)}${nm(f)}`);
        } else {
          out.push(`point ${f.cls} ${pts(f.parts[0]!)}${nm(f)}`);
        }
      }
    });
  });
  return out.join('\n') + '\n';
}

export function dumpUrte(b: Uint8Array): string {
  const r = decodeUrte(b);
  const out = [`route n=${r.points.length} length_dm=${r.lengthDm} name=${r.name}`];
  for (const [lat, lon] of r.points) out.push(`pt ${lat} ${lon}`);
  return out.join('\n') + '\n';
}

export interface LevelStats {
  z: number;
  tiles: number;
  nonEmpty: number;
  bytes: number;
  byClass: Map<number, { features: number; bytes: number; points: number }>;
  largest: { col: number; row: number; bytes: number }[];
}

/** Bytes per class are each feature's share of its tile, measured by re-encoding it alone. */
export function umapStats(b: Uint8Array, encodeOne: (f: Feature) => number): { size: number; levels: LevelStats[] } {
  const m = decodeUmap(b);
  const levels = m.levels.map((l) => {
    const s: LevelStats = { z: l.z, tiles: l.tiles.length, nonEmpty: 0, bytes: 0, byClass: new Map(), largest: [] };
    l.tiles.forEach((t, k) => {
      if (!t.length) return;
      s.nonEmpty++;
      s.bytes += t.length;
      s.largest.push({ col: l.x0 + (k % l.cols), row: l.y0 + Math.floor(k / l.cols), bytes: t.length });
      for (const f of decodeTile(t)) {
        const c = s.byClass.get(f.cls) ?? { features: 0, bytes: 0, points: 0 };
        c.features++;
        c.bytes += encodeOne(f);
        c.points += f.parts.reduce((n, p) => n + p.length, 0);
        s.byClass.set(f.cls, c);
      }
    });
    s.largest.sort((a, b2) => b2.bytes - a.bytes);
    s.largest = s.largest.slice(0, 5);
    return s;
  });
  return { size: b.length, levels };
}

export function formatStats(st: ReturnType<typeof umapStats>, header: string): string {
  const out = [header, `file ${st.size} bytes`];
  for (const l of st.levels) {
    out.push(`level z${l.z}: ${l.tiles} tiles, ${l.nonEmpty} non-empty, ${l.bytes} bytes of tiles`);
    const rows = [...l.byClass.entries()].sort((a, b) => b[1].bytes - a[1].bytes);
    for (const [cls, c] of rows) {
      out.push(
        `  ${(CLASS_NAMES[cls] ?? String(cls)).padEnd(10)} ${String(cls).padStart(2)}  ${String(c.bytes).padStart(9)} bytes  ${String(c.features).padStart(7)} features  ${String(c.points).padStart(8)} points`,
      );
    }
    out.push(`  largest tiles: ${l.largest.map((t) => `${l.z}/${t.col}/${t.row} ${t.bytes}`).join(', ')}`);
  }
  return out.join('\n');
}
