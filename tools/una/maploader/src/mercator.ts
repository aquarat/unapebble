// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Web Mercator in the map format's world units: a square of 2^28 a side.

export const WORLD_BITS = 28;
export const WORLD = 2 ** WORLD_BITS;
export const MAX_LAT = 85.0511287798066;

/** [minLon, minLat, maxLon, maxLat] in degrees. */
export type BBox = [number, number, number, number];

export function lonToX(lon: number): number {
  return ((lon + 180) / 360) * WORLD;
}

export function latToY(lat: number): number {
  const l = (Math.max(-MAX_LAT, Math.min(MAX_LAT, lat)) * Math.PI) / 180;
  return ((1 - Math.log(Math.tan(l) + 1 / Math.cos(l)) / Math.PI) / 2) * WORLD;
}

export function xToLon(x: number): number {
  return (x / WORLD) * 360 - 180;
}

export function yToLat(y: number): number {
  const n = Math.PI * (1 - (2 * y) / WORLD);
  return (Math.atan(Math.sinh(n)) * 180) / Math.PI;
}

export interface TileRange {
  z: number;
  x0: number;
  y0: number;
  cols: number;
  rows: number;
}

/** The tiles of zoom z that cover a bounding box. */
export function tileRange(bbox: BBox, z: number): TileRange {
  const [minLon, minLat, maxLon, maxLat] = bbox;
  if (!(minLon < maxLon && minLat < maxLat)) throw new RangeError('empty bounding box');
  const n = 2 ** z;
  const side = WORLD / n;
  const clampT = (t: number) => Math.max(0, Math.min(n - 1, Math.floor(t)));
  const x0 = clampT(lonToX(minLon) / side);
  const x1 = clampT((lonToX(maxLon) - 1e-6) / side);
  const y0 = clampT(latToY(maxLat) / side);
  const y1 = clampT((latToY(minLat) - 1e-6) / side);
  return { z, x0, y0, cols: x1 - x0 + 1, rows: y1 - y0 + 1 };
}

export function tileCount(r: TileRange): number {
  return r.cols * r.rows;
}

/** Degrees to 1e-7 degrees, rounded. */
export function e7(deg: number): number {
  return Math.round(deg * 1e7);
}

/** Great-circle distance in metres (spherical Earth, mean radius). */
export function haversine(lat1: number, lon1: number, lat2: number, lon2: number): number {
  const R = 6371008.8;
  const r = Math.PI / 180;
  const dLat = (lat2 - lat1) * r;
  const dLon = (lon2 - lon1) * r;
  const a =
    Math.sin(dLat / 2) ** 2 + Math.cos(lat1 * r) * Math.cos(lat2 * r) * Math.sin(dLon / 2) ** 2;
  return 2 * R * Math.asin(Math.min(1, Math.sqrt(a)));
}
