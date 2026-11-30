// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Planar geometry for tiles: clipping, simplification, quantisation.

export type Pt = [number, number];

/** Twice the signed area (shoelace); positive is clockwise with y down. */
export function ringArea2(ring: Pt[]): number {
  let a = 0;
  for (let i = 0, j = ring.length - 1; i < ring.length; j = i++) {
    a += ring[j]![0] * ring[i]![1] - ring[i]![0] * ring[j]![1];
  }
  return a;
}

export function ringArea(ring: Pt[]): number {
  return ringArea2(ring) / 2;
}

/**
 * Sutherland-Hodgman: a ring (implicitly closed, no repeated first point)
 * clipped to the square [min, max]². May come back empty.
 */
export function clipRing(ring: Pt[], min: number, max: number): Pt[] {
  let out = ring;
  for (let edge = 0; edge < 4 && out.length > 0; edge++) {
    const axis = edge & 1; // 0 x, 1 y
    const lo = edge < 2; // keep >= min, else keep <= max
    const bound = lo ? min : max;
    const inside = (p: Pt) => (lo ? p[axis]! >= bound : p[axis]! <= bound);
    const input = out;
    out = [];
    for (let i = 0; i < input.length; i++) {
      const cur = input[i]!;
      const prev = input[(i + input.length - 1) % input.length]!;
      const ci = inside(cur);
      const pi = inside(prev);
      if (ci !== pi) {
        const t = (bound - prev[axis]!) / (cur[axis]! - prev[axis]!);
        const p: Pt = [prev[0] + (cur[0] - prev[0]) * t, prev[1] + (cur[1] - prev[1]) * t];
        p[axis] = bound;
        out.push(p);
      }
      if (ci) out.push(cur);
    }
  }
  return out;
}

/** A line clipped to the square [min, max]² (Liang-Barsky per segment): the pieces inside. */
export function clipLine(line: Pt[], min: number, max: number): Pt[][] {
  const pieces: Pt[][] = [];
  let cur: Pt[] | null = null;
  for (let i = 0; i + 1 < line.length; i++) {
    const a = line[i]!;
    const b = line[i + 1]!;
    const dx = b[0] - a[0];
    const dy = b[1] - a[1];
    let t0 = 0;
    let t1 = 1;
    let visible = true;
    for (const [p, q] of [
      [-dx, a[0] - min],
      [dx, max - a[0]],
      [-dy, a[1] - min],
      [dy, max - a[1]],
    ] as const) {
      if (p === 0) {
        if (q < 0) {
          visible = false;
          break;
        }
      } else {
        const r = q / p;
        if (p < 0) {
          if (r > t1) {
            visible = false;
            break;
          }
          if (r > t0) t0 = r;
        } else {
          if (r < t0) {
            visible = false;
            break;
          }
          if (r < t1) t1 = r;
        }
      }
    }
    if (!visible) {
      cur = null;
      continue;
    }
    const pa: Pt = t0 === 0 ? a : [a[0] + dx * t0, a[1] + dy * t0];
    const pb: Pt = t1 === 1 ? b : [a[0] + dx * t1, a[1] + dy * t1];
    if (!cur || t0 > 0) {
      cur = [pa];
      pieces.push(cur);
    }
    cur.push(pb);
    if (t1 < 1) cur = null;
  }
  return pieces;
}

function segDist2(p: Pt, a: Pt, b: Pt): number {
  let x = a[0];
  let y = a[1];
  const dx = b[0] - x;
  const dy = b[1] - y;
  if (dx !== 0 || dy !== 0) {
    const t = ((p[0] - x) * dx + (p[1] - y) * dy) / (dx * dx + dy * dy);
    if (t > 1) {
      x = b[0];
      y = b[1];
    } else if (t > 0) {
      x += dx * t;
      y += dy * t;
    }
  }
  return (p[0] - x) ** 2 + (p[1] - y) ** 2;
}

/** Douglas-Peucker of an open line, keeping its ends. */
export function simplifyLine<P extends Pt>(pts: P[], tol: number): P[] {
  if (pts.length <= 2 || tol <= 0) return pts.slice();
  const keep = new Uint8Array(pts.length);
  keep[0] = keep[pts.length - 1] = 1;
  const tol2 = tol * tol;
  const stack: [number, number][] = [[0, pts.length - 1]];
  while (stack.length) {
    const [first, last] = stack.pop()!;
    let maxD = 0;
    let idx = -1;
    for (let i = first + 1; i < last; i++) {
      const d = segDist2(pts[i]!, pts[first]!, pts[last]!);
      if (d > maxD) {
        maxD = d;
        idx = i;
      }
    }
    if (idx >= 0 && maxD > tol2) {
      keep[idx] = 1;
      stack.push([first, idx], [idx, last]);
    }
  }
  return pts.filter((_, i) => keep[i]);
}

/** Douglas-Peucker of a ring (implicitly closed), anchored at its first point. */
export function simplifyRing(ring: Pt[], tol: number): Pt[] {
  if (ring.length <= 3) return ring.slice();
  const closed = simplifyLine([...ring, ring[0]!], tol);
  closed.pop();
  return closed;
}

/** Rounds to integers and drops repeated points (and, for rings, a last point equal to the first). */
export function quantise(pts: Pt[], ring: boolean): Pt[] {
  const out: Pt[] = [];
  for (const p of pts) {
    const q: Pt = [Math.round(p[0]), Math.round(p[1])];
    const last = out[out.length - 1];
    if (last && last[0] === q[0] && last[1] === q[1]) continue;
    out.push(q);
  }
  if (ring) {
    while (out.length > 1 && out[0]![0] === out[out.length - 1]![0] && out[0]![1] === out[out.length - 1]![1]) {
      out.pop();
    }
  }
  return out;
}

export function lineLength(pts: Pt[]): number {
  let l = 0;
  for (let i = 1; i < pts.length; i++) l += Math.hypot(pts[i]![0] - pts[i - 1]![0], pts[i]![1] - pts[i - 1]![1]);
  return l;
}
