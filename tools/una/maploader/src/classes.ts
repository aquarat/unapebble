// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Feature classes of the map format and their mapping from the OpenMapTiles
// schema (docs/boards/unawatch/maps-format.md, "Classes").

import { MVT_LINE, MVT_POINT, MVT_POLYGON, type MvtValue } from './mvt.js';

export const Cls = {
  Water: 1,
  Wood: 2,
  Green: 3,
  Ice: 4,
  Building: 5,
  Waterway: 8,
  Rail: 9,
  Path: 10,
  Track: 11,
  Service: 12,
  Minor: 13,
  Tertiary: 14,
  Secondary: 15,
  Primary: 16,
  Trunk: 17,
  Motorway: 18,
  Ferry: 19,
  City: 24,
  Village: 25,
  Suburb: 26,
  Peak: 27,
} as const;

export const CLASS_NAMES: Record<number, string> = Object.fromEntries(
  Object.entries(Cls).map(([k, v]) => [v, k.toLowerCase()]),
);

export const Geom = { Point: 0, Line: 1, Polygon: 2 } as const;
export type GeomType = (typeof Geom)[keyof typeof Geom];

/** The geometry each class has. */
export function classGeom(cls: number): GeomType {
  if (cls < 8) return Geom.Polygon;
  if (cls < 24) return Geom.Line;
  return Geom.Point;
}

/** Classes the overview level (zoom 12) keeps. */
const OVERVIEW = new Set<number>([
  Cls.Water,
  Cls.Wood,
  Cls.Green,
  Cls.Rail,
  Cls.Waterway, // rivers only, below
  Cls.Tertiary,
  Cls.Secondary,
  Cls.Primary,
  Cls.Trunk,
  Cls.Motorway,
  Cls.City,
  Cls.Village,
]);

const ROADS: Record<string, number> = {
  path: Cls.Path,
  track: Cls.Track,
  service: Cls.Service,
  minor: Cls.Minor,
  tertiary: Cls.Tertiary,
  secondary: Cls.Secondary,
  primary: Cls.Primary,
  trunk: Cls.Trunk,
  motorway: Cls.Motorway,
  ferry: Cls.Ferry,
  rail: Cls.Rail,
  transit: Cls.Rail,
};

export interface ClassifyOptions {
  buildings: boolean;
  overview: boolean;
}

function str(v: MvtValue | undefined): string {
  return typeof v === 'string' ? v : '';
}

/** The map class of an OpenMapTiles feature, or 0 to leave it out. */
export function classify(
  layer: string,
  props: Record<string, MvtValue>,
  mvtType: number,
  opts: ClassifyOptions,
): number {
  const cls = classifyAny(layer, props, mvtType, opts.buildings);
  if (!cls || !opts.overview) return cls;
  if (!OVERVIEW.has(cls)) return 0;
  if (cls === Cls.Waterway && str(props.class) !== 'river') return 0;
  if (cls === Cls.Rail && str(props.class) !== 'rail') return 0;
  return cls;
}

function classifyAny(
  layer: string,
  props: Record<string, MvtValue>,
  t: number,
  buildings: boolean,
): number {
  const c = str(props.class);
  if (t === MVT_POLYGON) {
    switch (layer) {
      case 'water':
        return Cls.Water;
      case 'landcover':
        if (c === 'wood') return Cls.Wood;
        if (c === 'grass') return Cls.Green;
        if (c === 'ice') return Cls.Ice;
        return 0;
      case 'park':
        // OpenMapTiles' park layer is mostly protected areas (nature_reserve,
        // protected_area, wildlife_refuge, national_park, historic...): huge
        // polygons over lakes, woods and towns that green, drawn after water
        // and wood, would paint over. Only forests (wood) and class park.
        if (/forest/.test(c)) return Cls.Wood;
        return c === 'park' ? Cls.Green : 0;
      case 'landuse':
        return c === 'cemetery' || c === 'pitch' || c === 'playground' ? Cls.Green : 0;
      case 'building':
        return buildings ? Cls.Building : 0;
      default:
        return 0;
    }
  }
  if (t === MVT_LINE) {
    if (layer === 'waterway') {
      if (c !== 'river' && c !== 'canal' && c !== 'stream') return 0;
      return str(props.brunnel) === 'tunnel' ? 0 : Cls.Waterway;
    }
    if (layer === 'transportation') {
      const base = c.endsWith('_link') ? c.slice(0, -5) : c;
      const cls = ROADS[base] ?? 0;
      if (cls === Cls.Rail && base === 'rail' && str(props.service) !== '') return 0;
      return cls;
    }
    return 0;
  }
  if (t === MVT_POINT) {
    if (layer === 'place') {
      if (c === 'city' || c === 'town') return Cls.City;
      if (c === 'village') return Cls.Village;
      if (c === 'suburb' || c === 'quarter' || c === 'neighbourhood' || c === 'hamlet') return Cls.Suburb;
      return 0;
    }
    if (layer === 'mountain_peak') return Cls.Peak;
  }
  return 0;
}

/** A point's name: name:latin, else name. */
export function featureName(props: Record<string, MvtValue>): string {
  return str(props['name:latin']) || str(props.name);
}
