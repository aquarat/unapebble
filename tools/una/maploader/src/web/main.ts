// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The map loader page: pick an area, build the map (and a route), send them
// to the watch over Bluetooth or USB.

/// <reference types="vite/client" />

import 'maplibre-gl/dist/maplibre-gl.css';
import './style.css';

import type { FeatureCollection } from 'geojson';
import * as maplibregl from 'maplibre-gl';
// The worker is a module of its own; the bundle would otherwise look for it next to itself.
import workerUrl from 'maplibre-gl/dist/maplibre-gl-worker.mjs?url';

import { Geom } from '../classes.js';
import { buildUepo, hourToUnix, parseEpo, SET_HOURS, type Epo } from '../epo.js';
import { buildMap, estimateBytes, MAX_TILES, planLevels, plannedTiles, totalTiles, type BuildResult } from '../convert.js';
import { tileCount, type BBox } from '../mercator.js';
import { Cancelled, Kind, MapsClient, STATUS_TEXT, uploadWithResume, WatchError, type Info, type Transport } from '../protocol.js';
import { gpxToUrte } from '../route.js';
import { browserTileCache, fetchTiles, getTileSource } from '../tiles.js';
import { decodeTile } from '../umap.js';
import { bluetoothAvailable, connectBle, requestWatch } from './ble.js';
import { connectUsb, requestUsbWatch, usbAvailable } from './usb.js';

const $ = <T extends HTMLElement>(id: string) => document.getElementById(id) as T;
const STYLE = 'https://tiles.openfreemap.org/styles/liberty';

const ui = {
  draw: $<HTMLButtonElement>('draw'),
  useview: $<HTMLButtonElement>('useview'),
  areainfo: $('areainfo'),
  name: $<HTMLInputElement>('name'),
  buildings: $<HTMLInputElement>('buildings'),
  gpx: $<HTMLInputElement>('gpx'),
  routeinfo: $('routeinfo'),
  build: $<HTMLButtonElement>('build'),
  buildinfo: $('buildinfo'),
  buildprog: $<HTMLProgressElement>('buildprog'),
  preview: $<HTMLCanvasElement>('preview'),
  dlmap: $<HTMLButtonElement>('dlmap'),
  dlroute: $<HTMLButtonElement>('dlroute'),
  connble: $<HTMLButtonElement>('connble'),
  connusb: $<HTMLButtonElement>('connusb'),
  linkinfo: $('linkinfo'),
  sendmap: $<HTMLButtonElement>('sendmap'),
  sendroute: $<HTMLButtonElement>('sendroute'),
  cancel: $<HTMLButtonElement>('cancel'),
  delmap: $<HTMLButtonElement>('delmap'),
  delroute: $<HTMLButtonElement>('delroute'),
  sendprog: $<HTMLProgressElement>('sendprog'),
  sendinfo: $('sendinfo'),
  getepo: $<HTMLButtonElement>('getepo'),
  epodays: $<HTMLSelectElement>('epodays'),
  epoinfo: $('epoinfo'),
  sendepo: $<HTMLButtonElement>('sendepo'),
  delepo: $<HTMLButtonElement>('delepo'),
  log: $('log'),
};

const state: {
  bbox: BBox | null;
  map: { bytes: Uint8Array; name: string } | null;
  route: { bytes: Uint8Array; name: string } | null;
  epo: { epo: Epo; published: number } | null;
  link: { kind: 'ble'; dev: BluetoothDevice } | { kind: 'usb'; dev: USBDevice } | null;
  transport: Transport | null;
  info: Info | null;
  busy: boolean;
  abort: AbortController | null;
} = { bbox: null, map: null, route: null, epo: null, link: null, transport: null, info: null, busy: false, abort: null };

function log(s: string): void {
  const t = new Date().toLocaleTimeString();
  ui.log.textContent = `${t} ${s}\n${ui.log.textContent ?? ''}`.slice(0, 20000);
}

const day = (unixS: number) => new Date(unixS * 1000).toLocaleString(undefined, { dateStyle: 'medium', timeStyle: 'short' });

/** "5 days left", from a Unix time it holds until. */
function left(end: number): string {
  const s = end - Date.now() / 1000;
  if (s <= 0) return 'expired';
  if (s < 86400) return `${Math.floor(s / 3600)} hours left`;
  const d = Math.floor(s / 86400);
  return `${d} day${d === 1 ? '' : 's'} left`;
}

const kb = (n: number) => (n < 1e6 ? `${(n / 1024).toFixed(1)} KiB` : `${(n / 1048576).toFixed(2)} MiB`);

// ---- Map and area ---------------------------------------------------------

maplibregl.setWorkerUrl(workerUrl);

const map = new maplibregl.Map({
  container: 'map',
  style: STYLE,
  center: [8.54, 47.37],
  zoom: 10,
  attributionControl: false,
});
map.addControl(
  new maplibregl.AttributionControl({
    compact: false,
    customAttribution: [
      '<a href="https://openfreemap.org" target="_blank">OpenFreeMap</a>',
      '<a href="https://www.openmaptiles.org/" target="_blank">© OpenMapTiles</a>',
      '<a href="https://www.openstreetmap.org/copyright" target="_blank">© OpenStreetMap contributors</a>',
    ],
  }),
);
map.addControl(new maplibregl.NavigationControl({ showCompass: false }));
map.addControl(new maplibregl.GeolocateControl({}));

function rectGeoJSON(b: BBox | null): FeatureCollection {
  if (!b) return { type: 'FeatureCollection', features: [] };
  const [w, s, e, n] = b;
  return {
    type: 'FeatureCollection',
    features: [
      {
        type: 'Feature',
        properties: {},
        geometry: { type: 'Polygon', coordinates: [[[w, s], [e, s], [e, n], [w, n], [w, s]]] },
      },
    ],
  };
}

map.on('load', () => {
  map.addSource('area', { type: 'geojson', data: rectGeoJSON(state.bbox) });
  map.addLayer({ id: 'area-fill', type: 'fill', source: 'area', paint: { 'fill-color': '#e8590c', 'fill-opacity': 0.12 } });
  map.addLayer({ id: 'area-line', type: 'line', source: 'area', paint: { 'line-color': '#e8590c', 'line-width': 2 } });
});

function setArea(b: BBox | null): void {
  state.bbox = b;
  (map.getSource('area') as maplibregl.GeoJSONSource | undefined)?.setData(rectGeoJSON(b));
  updateArea();
}

function updateArea(): void {
  const b = state.bbox;
  if (!b) {
    ui.build.disabled = true;
    return;
  }
  const plan = planLevels(b);
  const total = totalTiles(plan);
  const parts = plan.map((l) => `z${l.range.z}: ${tileCount(l.range)}`).join(', ');
  const est = estimateBytes(plan, ui.buildings.checked);
  const over = total > MAX_TILES;
  ui.areainfo.innerHTML =
    `${b.map((v) => v.toFixed(4)).join(', ')}<br>` +
    `Tiles ${parts}; ${total} in all${over ? ` <b class="bad">(over ${MAX_TILES}: choose a smaller area)</b>` : ''}. ` +
    `About ${kb(est)} on the watch` +
    (state.info?.largestMap && est > state.info.largestMap ? ` <b class="bad">(the watch takes ${kb(state.info.largestMap)})</b>` : '') +
    '.';
  ui.areainfo.classList.remove('muted');
  ui.build.disabled = over || state.busy;
}

let drawing = false;
let start: maplibregl.LngLat | null = null;
const canvas = map.getCanvasContainer();

function setDrawing(on: boolean): void {
  drawing = on;
  ui.draw.classList.toggle('active', on);
  canvas.style.cursor = on ? 'crosshair' : '';
  if (on) {
    map.dragPan.disable();
    map.touchZoomRotate.disable();
  } else {
    map.dragPan.enable();
    map.touchZoomRotate.enable();
  }
}

function lngLatAt(ev: PointerEvent): maplibregl.LngLat {
  const r = canvas.getBoundingClientRect();
  return map.unproject([ev.clientX - r.left, ev.clientY - r.top]);
}

function boxOf(a: maplibregl.LngLat, b: maplibregl.LngLat): BBox {
  return [Math.min(a.lng, b.lng), Math.min(a.lat, b.lat), Math.max(a.lng, b.lng), Math.max(a.lat, b.lat)];
}

canvas.addEventListener('pointerdown', (ev) => {
  if (!drawing) return;
  ev.preventDefault();
  canvas.setPointerCapture(ev.pointerId);
  start = lngLatAt(ev);
});
canvas.addEventListener('pointermove', (ev) => {
  if (!drawing || !start) return;
  const b = boxOf(start, lngLatAt(ev));
  (map.getSource('area') as maplibregl.GeoJSONSource | undefined)?.setData(rectGeoJSON(b));
});
canvas.addEventListener('pointerup', (ev) => {
  if (!drawing || !start) return;
  const b = boxOf(start, lngLatAt(ev));
  start = null;
  setDrawing(false);
  if (b[2] - b[0] > 1e-5 && b[3] - b[1] > 1e-5) setArea(b);
  else setArea(state.bbox);
});

ui.draw.onclick = () => setDrawing(!drawing);
ui.useview.onclick = () => {
  const v = map.getBounds();
  setArea([v.getWest(), v.getSouth(), v.getEast(), v.getNorth()]);
};
ui.buildings.onchange = updateArea;

// ---- Route ----------------------------------------------------------------

ui.gpx.onchange = async () => {
  const f = ui.gpx.files?.[0];
  state.route = null;
  ui.dlroute.disabled = true;
  if (!f) {
    ui.routeinfo.textContent = '';
    updateButtons();
    return;
  }
  try {
    const r = gpxToUrte(await f.text(), f.name.replace(/\.gpx$/i, ''));
    state.route = { bytes: r.urte, name: r.name };
    ui.routeinfo.textContent = `"${r.name}": ${r.points} points (of ${r.input}, simplified to ${r.tolerance.toFixed(1)} m), ${kb(r.urte.length)}.`;
    ui.dlroute.disabled = false;
  } catch (e) {
    ui.routeinfo.textContent = `Could not read the GPX file: ${(e as Error).message}`;
  }
  updateButtons();
};

// ---- Build ----------------------------------------------------------------

ui.build.onclick = async () => {
  const bbox = state.bbox;
  if (!bbox || state.busy) return;
  state.busy = true;
  updateButtons();
  ui.build.disabled = true;
  ui.buildprog.hidden = false;
  ui.buildprog.value = 0;
  try {
    const plan = planLevels(bbox);
    const tiles = plannedTiles(plan);
    ui.buildinfo.textContent = 'Finding the current tiles…';
    // Browsers set the User-Agent themselves; OpenFreeMap sees this page's Origin and Referer.
    const source = await getTileSource(fetch);
    const got = await fetchTiles(source, tiles, {
      fetch: (u, i) => fetch(u, i),
      ...(browserTileCache() ? { cache: browserTileCache()! } : {}),
      onProgress: (s, total) => {
        ui.buildprog.value = (s.tiles / total) * 0.8;
        ui.buildinfo.textContent = `Tiles ${s.tiles} of ${total}: ${s.fetched} downloaded (${kb(s.networkBytes)}), ${s.fromCache} from the cache${s.retries ? `, ${s.retries} retries` : ''}.`;
      },
    });
    const name = ui.name.value.trim() || 'Map';
    const res: BuildResult = await buildMap({
      name,
      bbox,
      buildings: ui.buildings.checked,
      tile: (z, x, y) => got.get(`${z}/${x}/${y}`),
      onProgress: (d, t) => (ui.buildprog.value = 0.8 + (0.2 * d) / t),
    });
    state.map = { bytes: res.umap, name };
    ui.buildinfo.textContent = `"${name}": ${kb(res.umap.length)}, ${res.levels.map((l) => `z${l.z} ${l.tiles.filter((t) => t.length).length} tiles`).join(', ')}.`;
    ui.dlmap.disabled = false;
    drawPreview(res);
    log(`built "${name}", ${res.umap.length} bytes`);
  } catch (e) {
    ui.buildinfo.textContent = `Failed: ${(e as Error).message}`;
    log(`build failed: ${(e as Error).message}`);
  } finally {
    ui.buildprog.hidden = true;
    state.busy = false;
    updateArea();
    updateButtons();
  }
};

const COLORS: Record<number, string> = {
  1: '#9ec5e8',
  2: '#a9cf9b',
  3: '#cfe6bd',
  4: '#eef4f7',
  5: '#d8cfc4',
  8: '#6aa6dc',
  9: '#777',
  10: '#b88',
  11: '#a97',
  12: '#bbb',
  13: '#999',
  14: '#e6b85c',
  15: '#e69a4c',
  16: '#e6784c',
  17: '#d9544c',
  18: '#c33',
  19: '#68c',
};

/** Draws the detailed level as the watch would (polygons, then lines, then points). */
function drawPreview(res: BuildResult): void {
  const l = res.levels[0]!;
  const c = ui.preview;
  const g = c.getContext('2d');
  if (!g) return;
  const side = 1 << l.extentBits;
  const scale = Math.min(c.width / (l.cols * side), c.height / (l.rows * side));
  g.fillStyle = '#f6f3ee';
  g.fillRect(0, 0, c.width, c.height);
  const decoded = l.tiles.map((t, i) => ({ ox: (i % l.cols) * side, oy: Math.floor(i / l.cols) * side, f: decodeTile(t) }));
  for (const pass of [Geom.Polygon, Geom.Line, Geom.Point]) {
    for (const { ox, oy, f } of decoded) {
      for (const feat of f) {
        if (feat.geom !== pass) continue;
        const color = COLORS[feat.cls] ?? '#333';
        g.beginPath();
        if (pass === Geom.Point) {
          const [x, y] = feat.parts[0]![0]!;
          g.fillStyle = '#000';
          g.fillRect((ox + x) * scale - 1.5, (oy + y) * scale - 1.5, 3, 3);
          continue;
        }
        for (const part of feat.parts) {
          part.forEach(([x, y], k) => (k ? g.lineTo((ox + x) * scale, (oy + y) * scale) : g.moveTo((ox + x) * scale, (oy + y) * scale)));
          if (pass === Geom.Polygon) g.closePath();
        }
        if (pass === Geom.Polygon) {
          g.fillStyle = color;
          g.fill('evenodd');
        } else {
          g.strokeStyle = color;
          g.lineWidth = feat.cls >= 14 ? 1.5 : 0.7;
          g.stroke();
        }
      }
    }
  }
  c.hidden = false;
}

function download(bytes: Uint8Array, name: string): void {
  const url = URL.createObjectURL(new Blob([bytes as BlobPart], { type: 'application/octet-stream' }));
  const a = document.createElement('a');
  a.href = url;
  a.download = name;
  a.click();
  setTimeout(() => URL.revokeObjectURL(url), 10_000);
}

const fileName = (s: string) => s.replace(/[^\p{L}\p{N}._-]+/gu, '_') || 'map';
ui.dlmap.onclick = () => state.map && download(state.map.bytes, `${fileName(state.map.name)}.umap`);
ui.dlroute.onclick = () => state.route && download(state.route.bytes, `${fileName(state.route.name)}.urte`);

// ---- Watch link -----------------------------------------------------------

async function transport(): Promise<Transport> {
  if (state.transport?.isOpen?.()) return state.transport;
  const l = state.link;
  if (!l) throw new Error('not connected');
  state.transport = l.kind === 'ble' ? await connectBle(l.dev) : await connectUsb(l.dev);
  return state.transport;
}

function showInfo(i: Info): void {
  state.info = i;
  const cur = (size: number) => (size ? kb(size) : 'none');
  ui.linkinfo.innerHTML =
    `Connected over ${state.link?.kind === 'ble' ? 'Bluetooth' : 'USB'}. ` +
    (i.allowed ? '' : '<b class="bad">The watch is not on its Load maps screen.</b> ') +
    `Map on the watch: ${cur(i.mapSize)}; route: ${cur(i.routeSize)}; satellite data: ` +
    (i.epo === null ? 'not taken by this firmware' : i.epo.size ? left(i.epo.end) : 'none') +
    `. Room for ${kb(i.free)}; largest map ${kb(i.largestMap)}.`;
  ui.linkinfo.classList.remove('muted');
  updateArea();
}

async function hello(): Promise<void> {
  const c = new MapsClient(await transport());
  showInfo(await c.hello());
}

async function connect(kind: 'ble' | 'usb'): Promise<void> {
  try {
    await state.transport?.close().catch(() => {});
    state.transport = null;
    state.link = kind === 'ble' ? { kind, dev: await requestWatch() } : { kind, dev: await requestUsbWatch() };
    await hello();
    log(`connected over ${kind === 'ble' ? 'Bluetooth' : 'USB'}`);
  } catch (e) {
    ui.linkinfo.textContent = `Could not connect: ${(e as Error).message}`;
    log(`connect failed: ${(e as Error).message}`);
  }
  updateButtons();
}

ui.connble.onclick = () => connect('ble');
ui.connusb.onclick = () => connect('usb');
if (!bluetoothAvailable()) {
  ui.connble.disabled = true;
  ui.connble.title = 'This browser has no Web Bluetooth';
}
if (!usbAvailable()) {
  ui.connusb.disabled = true;
  ui.connusb.title = 'This browser has no WebUSB';
}

function updateButtons(): void {
  const linked = !!state.link;
  ui.sendmap.disabled = !linked || !state.map || state.busy;
  ui.sendroute.disabled = !linked || !state.route || state.busy;
  ui.delmap.disabled = !linked || state.busy;
  ui.delroute.disabled = !linked || state.busy;
  const epoTaken = state.info?.epo !== null;
  ui.sendepo.disabled = !linked || !state.epo || state.busy || !epoTaken;
  ui.delepo.disabled = !linked || state.busy || !epoTaken;
  ui.cancel.disabled = !state.abort;
}

const kindName = (kind: number) => (kind === Kind.Map ? 'map' : kind === Kind.Route ? 'route' : 'satellite data');

async function send(kind: number, bytes: Uint8Array): Promise<void> {
  state.busy = true;
  state.abort = new AbortController();
  updateButtons();
  ui.sendprog.hidden = false;
  ui.sendprog.value = 0;
  const what = kindName(kind);
  const t0 = performance.now();
  try {
    await uploadWithResume(transport, kind, bytes, {
      signal: state.abort.signal,
      log: (s) => log(s),
      onProgress: (p) => {
        ui.sendprog.value = p.acked / p.total;
        ui.sendinfo.textContent =
          `Sending the ${what}: ${kb(p.acked)} of ${kb(p.total)}, ${kb(p.rate)}/s` +
          `${p.resumedFrom ? `, resumed at ${kb(p.resumedFrom)}` : ''}${p.attempt > 1 ? `, attempt ${p.attempt}` : ''} (${p.frameData} B a frame).`;
      },
    });
    const s = (performance.now() - t0) / 1000;
    ui.sendinfo.textContent = `The ${what} is on the watch: ${kb(bytes.length)} in ${s.toFixed(1)} s (${kb(bytes.length / s)}/s).`;
    log(`sent the ${what}`);
    await hello().catch(() => {});
  } catch (e) {
    const msg = e instanceof Cancelled ? 'cancelled' : e instanceof WatchError ? `the watch said: ${STATUS_TEXT[e.status] ?? e.status}` : (e as Error).message;
    ui.sendinfo.textContent = `Sending the ${what} failed: ${msg}`;
    log(`send failed: ${msg}`);
  } finally {
    ui.sendprog.hidden = true;
    state.busy = false;
    state.abort = null;
    updateButtons();
  }
}

ui.sendmap.onclick = () => state.map && send(Kind.Map, state.map.bytes);
ui.sendroute.onclick = () => state.route && send(Kind.Route, state.route.bytes);
ui.cancel.onclick = () => state.abort?.abort();

async function remove(kind: number): Promise<void> {
  const what = kindName(kind);
  if (!confirm(`Delete the ${what} stored on the watch?`)) return;
  state.busy = true;
  updateButtons();
  try {
    const c = new MapsClient(await transport());
    await c.hello();
    await c.delete(kind);
    log(`deleted the ${what}`);
    await hello();
  } catch (e) {
    log(`delete failed: ${(e as Error).message}`);
  } finally {
    state.busy = false;
    updateButtons();
  }
}

ui.delmap.onclick = () => remove(Kind.Map);
ui.delroute.onclick = () => remove(Kind.Route);
ui.delepo.onclick = () => remove(Kind.Epo);

// ---- Satellite data ---------------------------------------------------------

ui.getepo.onclick = async () => {
  ui.getepo.disabled = true;
  ui.epoinfo.textContent = 'Fetching…';
  try {
    const r = await fetch('/epo/EPO.DAT', { cache: 'no-cache' });
    if (!r.ok) throw new Error((await r.text()) || `HTTP ${r.status}`);
    const epo = parseEpo(new Uint8Array(await r.arrayBuffer()));
    const modified = Date.parse(r.headers.get('X-EPO-Last-Modified') ?? '');
    state.epo = { epo, published: Number.isNaN(modified) ? 0 : Math.floor(modified / 1000) };
    const end = hourToUnix(epo.firstHour + epo.sets * SET_HOURS);
    ui.epoinfo.textContent =
      `GPS orbit predictions${state.epo.published ? `, published ${day(state.epo.published)}` : ''}: ` +
      `${day(hourToUnix(epo.firstHour))} to ${day(end)} (${left(end)}).`;
    log('got the satellite data');
  } catch (e) {
    state.epo = null;
    ui.epoinfo.textContent = `Could not get the satellite data: ${(e as Error).message}`;
  } finally {
    ui.getepo.disabled = false;
    updateButtons();
  }
};

ui.sendepo.onclick = () => {
  if (!state.epo) return;
  try {
    const u = buildUepo(state.epo.epo, {
      nowS: Date.now() / 1000,
      days: Number(ui.epodays.value),
      sourceUtc: state.epo.published,
    });
    ui.epoinfo.textContent = `Sending ${day(u.start)} to ${day(u.end)}.`;
    void send(Kind.Epo, u.bytes);
  } catch (e) {
    ui.epoinfo.textContent = (e as Error).message;
  }
};

updateButtons();
