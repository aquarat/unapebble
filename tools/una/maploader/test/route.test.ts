// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { describe, expect, it } from 'vitest';

import { crc32 } from '../src/crc32.js';
import { decodeUrte, encodeUrte, gpxToUrte, parseGpx, pathLength, simplifyRoute, type LatLon } from '../src/route.js';

const GPX = `<?xml version="1.0" encoding="UTF-8"?>
<gpx version="1.1" creator="test" xmlns="http://www.topografix.com/GPX/1/1">
  <metadata><name>Meta name</name></metadata>
  <!-- <trkpt lat="1" lon="1"/> a comment -->
  <trk>
    <name>Morning &amp; run</name>
    <trkseg>
      <trkpt lat="47.3769" lon="8.5417"><ele>408</ele><time>2026-01-01T00:00:00Z</time></trkpt>
      <trkpt lon='8.5427' lat='47.3770'/>
    </trkseg>
    <trkseg>
      <trkpt lat="47.3780" lon="8.5437"></trkpt>
    </trkseg>
  </trk>
  <rte><name>A route</name><rtept lat="1" lon="2"/><rtept lat="3" lon="4"/></rte>
</gpx>`;

describe('GPX', () => {
  it('reads track points of every segment, and the track name', () => {
    const g = parseGpx(GPX);
    expect(g.name).toBe('Morning & run');
    expect(g.points).toEqual([
      [47.3769, 8.5417],
      [47.377, 8.5427],
      [47.378, 8.5437],
    ]);
  });

  it('falls back to route points', () => {
    const g = parseGpx('<gpx><rte><name>R</name><rtept lat="1" lon="2"></rtept><rtept lat="3" lon="4"/></rte></gpx>');
    expect(g).toEqual({ name: 'R', points: [[1, 2], [3, 4]] });
  });

  it('handles namespaced tags', () => {
    const g = parseGpx('<g:gpx><g:trk><g:trkseg><g:trkpt lat="1" lon="2"/><g:trkpt lat="1.001" lon="2"/></g:trkseg></g:trk></g:gpx>');
    expect(g.points.length).toBe(2);
  });
});

describe('route simplification', () => {
  it('keeps at most 2048 points, starting from 2 m', () => {
    const pts: LatLon[] = [];
    for (let i = 0; i < 10000; i++) pts.push([47 + i * 1e-5, 8 + 0.001 * Math.sin(i / 30)]);
    const s = simplifyRoute(pts);
    expect(s.points.length).toBeLessThanOrEqual(2048);
    expect(s.tolerance).toBeGreaterThanOrEqual(2);
    expect(s.points[0]).toEqual(pts[0]);
    expect(s.points[s.points.length - 1]).toEqual(pts[pts.length - 1]);
    const straight: LatLon[] = [[47, 8], [47.0001, 8], [47.0002, 8.0000001], [47.0003, 8]];
    expect(simplifyRoute(straight)).toEqual({ points: [[47, 8], [47.0003, 8]], tolerance: 2 });
  });
});

describe('route file', () => {
  it('writes the URTE header and points', () => {
    const pts: LatLon[] = [[47.3769, 8.5417], [47.378, 8.5437], [-33.9, 18.4]];
    const f = encodeUrte('Zürich run', pts);
    const v = new DataView(f.buffer);
    expect(new TextDecoder().decode(f.subarray(0, 4))).toBe('URTE');
    expect(v.getUint16(4, true)).toBe(1);
    expect(v.getUint16(6, true)).toBe(48);
    expect(v.getUint32(8, true)).toBe(48 + 3 * 8);
    expect(v.getUint32(12, true)).toBe(crc32(f.subarray(16)));
    expect(v.getUint32(16, true)).toBe(3);
    expect(v.getUint32(20, true)).toBe(Math.round(pathLength(pts) * 10));
    expect(new TextDecoder().decode(f.subarray(24, 35))).toBe('Zürich run');
    expect(f[47]).toBe(0);
    expect([v.getInt32(48, true), v.getInt32(52, true)]).toEqual([473769000, 85417000]);
    expect([v.getInt32(64, true), v.getInt32(68, true)]).toEqual([-339000000, 184000000]);
    expect(decodeUrte(f)).toMatchObject({ name: 'Zürich run', points: [[473769000, 85417000], [473780000, 85437000], [-339000000, 184000000]] });
  });

  it('converts GPX', () => {
    const r = gpxToUrte(GPX, 'fallback');
    expect(r.name).toBe('Morning & run');
    expect(decodeUrte(r.urte).points.length).toBe(3);
    expect(() => gpxToUrte('<gpx></gpx>', 'x')).toThrow();
  });

  it('measures length in decimetres', () => {
    // 0.001 degrees of latitude is about 111.2 m.
    const f = encodeUrte('', [[47, 8], [47.001, 8]]);
    expect(decodeUrte(f).lengthDm).toBe(1112);
  });
});
