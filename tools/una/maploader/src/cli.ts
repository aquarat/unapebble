#!/usr/bin/env node
// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The map loader's command line:
//
//   convert --bbox minLon,minLat,maxLon,maxLat --name NAME -o out.umap
//           [--buildings] [--gpx in.gpx -o-route out.urte] [--cache DIR]
//   route   --gpx in.gpx -o out.urte [--name NAME]
//   epo     --epo EPO.DAT -o out.uepo [--days 7] [--now UNIX_S]
//   send    --tcp HOST:PORT FILE... [--line-max 128] [--pace-ms 20]
//   delete  --tcp HOST:PORT map|route|epo
//   info    --tcp HOST:PORT
//   stats   FILE.umap
//   dump    FILE.umap|FILE.urte|FILE.uepo

import { readFile, writeFile } from 'node:fs/promises';
import { basename } from 'node:path';

import { buildMap, LEVELS, planLevels, plannedTiles, totalTiles } from './convert.js';
import { dumpUmap, dumpUrte, formatStats, umapStats } from './dump.js';
import { buildUepo, hourToUnix, parseEpo } from './epo.js';
import type { BBox } from './mercator.js';
import { tileCount } from './mercator.js';
import { diskTileCache } from './node/cache.js';
import { connectConsole } from './node/console.js';
import { describeFrame, Kind, MapsClient, uploadWithResume, type Transport } from './protocol.js';
import { gpxToUrte } from './route.js';
import { fetchTiles, getTileSource, USER_AGENT } from './tiles.js';
import { encodeTile } from './umap.js';

type Args = { _: string[]; [k: string]: string | boolean | string[] };

function parseArgs(argv: string[]): Args {
  const a: Args = { _: [] };
  for (let i = 0; i < argv.length; i++) {
    const s = argv[i]!;
    if (s === '-o') a.o = argv[++i] ?? '';
    else if (s === '-o-route') a['o-route'] = argv[++i] ?? '';
    else if (s.startsWith('--')) {
      const k = s.slice(2);
      if (k === 'buildings' || k === 'verbose') a[k] = true;
      else a[k] = argv[++i] ?? '';
    } else a._.push(s);
  }
  return a;
}

const str = (a: Args, k: string): string | undefined => (typeof a[k] === 'string' ? (a[k] as string) : undefined);

function need(a: Args, k: string): string {
  const v = str(a, k);
  if (!v) throw new Error(`--${k} is required`);
  return v;
}

function parseBbox(s: string): BBox {
  const v = s.split(',').map(Number);
  if (v.length !== 4 || v.some((n) => !Number.isFinite(n))) throw new Error('--bbox minLon,minLat,maxLon,maxLat');
  return v as BBox;
}

async function convert(a: Args): Promise<void> {
  const bbox = parseBbox(need(a, 'bbox'));
  const name = need(a, 'name');
  const out = need(a, 'o');
  const buildings = a.buildings === true;
  const plan = planLevels(bbox);
  const tiles = plannedTiles(plan);
  for (const l of plan) console.log(`z${l.range.z}: ${l.range.cols} x ${l.range.rows} = ${tileCount(l.range)} tiles`);
  console.log(`${totalTiles(plan)} tiles in all`);

  const headers = { 'User-Agent': USER_AGENT };
  const source = await getTileSource(fetch, headers);
  console.log(`tiles: ${source.template}`);
  const cacheDir = str(a, 'cache');
  let last = 0;
  const got = await fetchTiles(source, tiles, {
    fetch,
    headers,
    ...(cacheDir ? { cache: diskTileCache(cacheDir) } : {}),
    onProgress: (s, total) => {
      if (Date.now() - last > 2000 || s.tiles === total) {
        last = Date.now();
        console.log(
          `  ${s.tiles}/${total} tiles: ${s.fetched} fetched, ${s.fromCache} cached, ${(s.networkBytes / 1e6).toFixed(2)} MB, ${s.retries} retries, ${(s.ms / 1000).toFixed(1)} s`,
        );
      }
    },
  });
  const t0 = Date.now();
  const { umap } = await buildMap({
    name,
    bbox,
    buildings,
    tile: (z, x, y) => got.get(`${z}/${x}/${y}`),
  });
  await writeFile(out, umap);
  console.log(`${out}: ${umap.length} bytes (converted in ${((Date.now() - t0) / 1000).toFixed(1)} s)`);

  const gpx = str(a, 'gpx');
  if (gpx) await route({ _: [], gpx, o: need(a, 'o-route'), ...(str(a, 'route-name') ? { name: str(a, 'route-name')! } : {}) });
}

async function route(a: Args): Promise<void> {
  const gpx = need(a, 'gpx');
  const out = need(a, 'o');
  const r = gpxToUrte(await readFile(gpx, 'utf8'), str(a, 'name') ?? basename(gpx).replace(/\.gpx$/i, ''));
  await writeFile(out, r.urte);
  console.log(`${out}: ${r.urte.length} bytes, "${r.name}", ${r.points} points of ${r.input} (tolerance ${r.tolerance.toFixed(1)} m)`);
}

function kindOf(file: Uint8Array, path: string): number {
  const magic = new TextDecoder().decode(file.subarray(0, 4));
  if (magic === 'UMAP') return Kind.Map;
  if (magic === 'URTE') return Kind.Route;
  if (magic === 'UEPO') return Kind.Epo;
  throw new Error(`${path}: not a .umap, .urte or .uepo file`);
}

async function epo(a: Args): Promise<void> {
  const out = need(a, 'o');
  const e = parseEpo(new Uint8Array(await readFile(need(a, 'epo'))));
  const u = buildUepo(e, { nowS: Number(str(a, 'now') ?? Date.now() / 1000), days: Number(str(a, 'days') ?? 7) });
  await writeFile(out, u.bytes);
  const iso = (t: number) => new Date(t * 1000).toISOString();
  console.log(`${out}: ${u.bytes.length} bytes, ${u.sets} sets of ${e.perSet}, ${iso(u.start)} to ${iso(u.end)}`);
}

async function withConsole<T>(a: Args, fn: (connect: () => Promise<Transport>) => Promise<T>): Promise<T> {
  const tcp = need(a, 'tcp');
  const verbose = a.verbose === true;
  const opts = {
    lineMax: Number(str(a, 'line-max') ?? 128),
    paceMs: Number(str(a, 'pace-ms') ?? 20),
    log: (s: string) => console.log(s),
  };
  let open: Transport | null = null;
  const connect = async () => {
    const t = await connectConsole(tcp, opts);
    if (verbose) {
      const send = t.sendControl.bind(t);
      t.sendControl = async (f) => {
        console.log(`> ${describeFrame({ type: f[2]!, payload: f.subarray(3) })}`);
        await send(f);
      };
    }
    open = t;
    return t;
  };
  try {
    return await fn(connect);
  } finally {
    await (open as Transport | null)?.close();
  }
}

async function send(a: Args): Promise<void> {
  if (!a._.length) throw new Error('send --tcp HOST:PORT FILE...');
  await withConsole(a, async (connect) => {
    for (const path of a._) {
      const file = new Uint8Array(await readFile(path));
      const kind = kindOf(file, path);
      const t0 = Date.now();
      let lastPrint = 0;
      await uploadWithResume(connect, kind, file, {
        log: (s) => console.log(`  ${s}`),
        onProgress: (p) => {
          if (Date.now() - lastPrint > 1000 || p.acked === p.total) {
            lastPrint = Date.now();
            console.log(`  ${path}: ${p.acked}/${p.total} (${(p.rate / 1024).toFixed(1)} KiB/s, ${p.frameData} B a frame)`);
          }
        },
      });
      console.log(`${path}: done in ${((Date.now() - t0) / 1000).toFixed(1)} s`);
    }
  });
}

async function info(a: Args): Promise<void> {
  await withConsole(a, async (connect) => {
    const c = new MapsClient(await connect());
    console.log(JSON.stringify(await c.hello(), null, 2));
  });
}

async function del(a: Args): Promise<void> {
  const what = a._[0];
  const kind = what === 'map' ? Kind.Map : what === 'route' ? Kind.Route : what === 'epo' ? Kind.Epo : 0;
  if (!kind) throw new Error('delete --tcp HOST:PORT map|route|epo');
  await withConsole(a, async (connect) => {
    const c = new MapsClient(await connect());
    await c.hello();
    await c.delete(kind);
    console.log(`deleted the ${what}`);
  });
}

async function stats(a: Args): Promise<void> {
  for (const path of a._) {
    const b = new Uint8Array(await readFile(path));
    // A feature's bytes: its tile encoded with it alone, less the tile's 5 bytes of lengths and counts.
    const st = umapStats(b, (f) => encodeTile([f]).length - 5);
    console.log(formatStats(st, path));
  }
}

async function dump(a: Args): Promise<void> {
  for (const path of a._) {
    const b = new Uint8Array(await readFile(path));
    const kind = kindOf(b, path);
    if (kind === Kind.Epo) {
      const v = new DataView(b.buffer, b.byteOffset);
      const first = v.getUint32(16, true);
      const sets = v.getUint16(20, true);
      const iso = (h: number) => new Date(hourToUnix(h) * 1000).toISOString();
      console.log(`uepo size=${b.length} sets=${sets} per_set=${v.getUint16(22, true)} systems=${b[24]} ${iso(first)} to ${iso(first + sets * 6)}`);
    } else process.stdout.write(kind === Kind.Map ? dumpUmap(b) : dumpUrte(b));
  }
}

const USAGE = `unapebble map loader

  convert --bbox minLon,minLat,maxLon,maxLat --name NAME -o out.umap
          [--buildings] [--cache DIR] [--gpx in.gpx -o-route out.urte]
  route   --gpx in.gpx -o out.urte [--name NAME]
  epo     --epo EPO.DAT -o out.uepo [--days 7] [--now UNIX_S]
  send    --tcp HOST:PORT FILE... [--line-max 128] [--pace-ms 20] [--verbose]
  info    --tcp HOST:PORT
  delete  --tcp HOST:PORT map|route|epo
  stats   FILE.umap...
  dump    FILE.umap|FILE.urte|FILE.uepo...

Levels: ${LEVELS.map((l) => `z${l.z}`).join(', ')}. Tiles from OpenFreeMap (© OpenMapTiles, © OpenStreetMap contributors).`;

async function main(): Promise<void> {
  const [cmd, ...rest] = process.argv.slice(2);
  const a = parseArgs(rest);
  switch (cmd) {
    case 'convert':
      return convert(a);
    case 'route':
      return route(a);
    case 'epo':
      return epo(a);
    case 'send':
      return send(a);
    case 'info':
      return info(a);
    case 'delete':
      return del(a);
    case 'stats':
      return stats(a);
    case 'dump':
      return dump(a);
    default:
      console.log(USAGE);
      if (cmd && cmd !== 'help' && cmd !== '--help') process.exitCode = 2;
  }
}

main().catch((e: unknown) => {
  console.error(`error: ${e instanceof Error ? e.message : String(e)}`);
  process.exitCode = 1;
});
