// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// GPX tracks and routes to the route file (URTE).

import { ByteReader, ByteWriter, fromFixed, fromUtf8, utf8, utf8Truncate } from './bytes.js';
import { crc32 } from './crc32.js';
import { simplifyLine, type Pt } from './geom.js';
import { e7, haversine } from './mercator.js';
import { CRC_START, NAME_LEN, NAME_MAX } from './umap.js';

export const URTE_MAGIC = 'URTE';
export const URTE_VERSION = 1;
export const URTE_HEADER_SIZE = 48;
export const URTE_MAX_POINTS = 2048;

/** [lat, lon] in degrees. */
export type LatLon = [number, number];

export interface Gpx {
  name: string;
  points: LatLon[];
}

function attr(tag: string, name: string): number | null {
  const m = new RegExp(`\\s${name}\\s*=\\s*(?:"([^"]*)"|'([^']*)')`).exec(tag);
  if (!m) return null;
  const v = Number(m[1] ?? m[2]);
  return Number.isFinite(v) ? v : null;
}

function unescapeXml(s: string): string {
  return s
    .replace(/<!\[CDATA\[([\s\S]*?)\]\]>/g, '$1')
    .replace(/&lt;/g, '<')
    .replace(/&gt;/g, '>')
    .replace(/&quot;/g, '"')
    .replace(/&apos;/g, "'")
    .replace(/&#x([0-9a-f]+);/gi, (_, h: string) => String.fromCodePoint(parseInt(h, 16)))
    .replace(/&#(\d+);/g, (_, d: string) => String.fromCodePoint(Number(d)))
    .replace(/&amp;/g, '&');
}

/**
 * Reads a GPX file's track points (every <trkseg> of every <trk>, in order)
 * or, without a track, its route points; and the name of the first track,
 * route or the metadata. Works without a DOM, for the command line too.
 */
export function parseGpx(xml: string): Gpx {
  const text = xml.replace(/<!--[\s\S]*?-->/g, '');
  const pts = (tag: string): LatLon[] => {
    const out: LatLon[] = [];
    const re = new RegExp(`<(?:\\w+:)?${tag}\\b[^>]*>`, 'g');
    for (let m; (m = re.exec(text)); ) {
      const lat = attr(m[0], 'lat');
      const lon = attr(m[0], 'lon');
      if (lat !== null && lon !== null && Math.abs(lat) <= 90 && Math.abs(lon) <= 180) out.push([lat, lon]);
    }
    return out;
  };
  let points = pts('trkpt');
  let container = 'trk';
  if (points.length < 2) {
    points = pts('rtept');
    container = 'rte';
  }
  let name = '';
  const block = new RegExp(`<(?:\\w+:)?${container}\\b[^>]*>([\\s\\S]*?)<\\/(?:\\w+:)?${container}>`).exec(text);
  const nameIn = (s: string) => /<(?:\w+:)?name\b[^>]*>([\s\S]*?)<\/(?:\w+:)?name>/.exec(s.replace(/<(?:\w+:)?(?:trkseg|trkpt|rtept)\b[\s\S]*/, ''))?.[1];
  name = (block && nameIn(block[1]!)) || nameIn(text) || '';
  return { name: unescapeXml(name).trim(), points };
}

/** Length along the points, metres. */
export function pathLength(points: LatLon[]): number {
  let l = 0;
  for (let i = 1; i < points.length; i++) l += haversine(points[i - 1]![0], points[i - 1]![1], points[i]![0], points[i]![1]);
  return l;
}

/**
 * Douglas-Peucker in local metres, from 2 m and more until the route has at
 * most max points.
 */
export function simplifyRoute(points: LatLon[], max = URTE_MAX_POINTS): { points: LatLon[]; tolerance: number } {
  // Drop exact repeats first.
  const uniq = points.filter((p, i) => i === 0 || p[0] !== points[i - 1]![0] || p[1] !== points[i - 1]![1]);
  if (uniq.length < 2) throw new Error('a route needs at least 2 distinct points');
  const lat0 = uniq.reduce((s, p) => s + p[0], 0) / uniq.length;
  const my = 111_195;
  const mx = my * Math.cos((lat0 * Math.PI) / 180);
  const local = uniq.map((p, i) => Object.assign([p[1] * mx, p[0] * my] as Pt, { i }));
  let tol = 2;
  for (;;) {
    const kept = simplifyLine(local, tol);
    if (kept.length <= max) return { points: kept.map((p) => uniq[(p as Pt & { i: number }).i]!), tolerance: tol };
    tol *= 1.25;
  }
}

export function encodeUrte(name: string, points: LatLon[]): Uint8Array {
  if (points.length < 2 || points.length > URTE_MAX_POINTS) throw new RangeError(`${points.length} points`);
  const w = new ByteWriter(URTE_HEADER_SIZE + 8 * points.length);
  w.bytes(utf8(URTE_MAGIC)).u16(URTE_VERSION).u16(URTE_HEADER_SIZE);
  w.u32(0).u32(0);
  w.u32(points.length).u32(Math.round(pathLength(points) * 10));
  w.fixed(utf8Truncate(name, NAME_MAX), NAME_LEN);
  for (const [lat, lon] of points) w.i32(e7(lat)).i32(e7(lon));
  const out = w.finish();
  const v = new DataView(out.buffer);
  v.setUint32(8, out.length, true);
  v.setUint32(12, crc32(out.subarray(CRC_START)), true);
  return out;
}

export interface DecodedUrte {
  name: string;
  lengthDm: number;
  crc: number;
  /** [lat_e7, lon_e7]. */
  points: [number, number][];
}

export function decodeUrte(b: Uint8Array): DecodedUrte {
  const r = new ByteReader(b);
  if (fromUtf8(r.bytes(4)) !== URTE_MAGIC) throw new Error('not a URTE file');
  if (r.u16() !== URTE_VERSION || r.u16() !== URTE_HEADER_SIZE) throw new Error('URTE version');
  const size = r.u32();
  const crc = r.u32();
  if (size !== b.length) throw new Error(`file size ${size}, have ${b.length}`);
  if (crc32(b.subarray(CRC_START)) !== crc) throw new Error('CRC mismatch');
  const n = r.u32();
  const lengthDm = r.u32();
  const name = fromFixed(r.bytes(NAME_LEN));
  if (n < 2 || n > URTE_MAX_POINTS || URTE_HEADER_SIZE + 8 * n !== b.length) throw new Error(`${n} points`);
  const points: [number, number][] = [];
  for (let i = 0; i < n; i++) points.push([r.i32(), r.i32()]);
  return { name, lengthDm, crc, points };
}

/** GPX text to a URTE file. */
export function gpxToUrte(xml: string, fallbackName: string): { urte: Uint8Array; name: string; points: number; input: number; tolerance: number } {
  const g = parseGpx(xml);
  if (g.points.length < 2) throw new Error('no track or route points in the GPX file');
  const { points, tolerance } = simplifyRoute(g.points);
  const name = g.name || fallbackName;
  return { urte: encodeUrte(name, points), name, points: points.length, input: g.points.length, tolerance };
}
