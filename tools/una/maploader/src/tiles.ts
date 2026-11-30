// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Fetching OpenFreeMap's vector tiles within its terms
// (https://openfreemap.org/tos/): each download started by the user, at most
// 3,000 tiles and 50 MB, at most 4 requests at a time (we use 3), retries with
// backoff, and a cache keyed by the versioned URL so that a re-run does not
// fetch again.

import { MAX_DOWNLOAD_BYTES, MAX_TILES } from './convert.js';
import { gunzip, isGzip } from './mvt.js';

export const TILEJSON_URL = 'https://tiles.openfreemap.org/planet';
export const USER_AGENT = 'unapebble-maploader/0.1 (+https://unapebble.aquarat.co.uk)';
export const CONCURRENCY = 3;

export type FetchFn = (url: string, init?: RequestInit) => Promise<Response>;

/** Decompressed tiles by URL; a zero-length entry is an empty tile. */
export interface TileCache {
  get(url: string): Promise<Uint8Array | undefined>;
  put(url: string, data: Uint8Array): Promise<void>;
}

export interface TileSource {
  /** e.g. https://tiles.openfreemap.org/planet/20251119_001001_pt/{z}/{x}/{y}.pbf */
  template: string;
  maxzoom: number;
}

export async function getTileSource(fetchFn: FetchFn, headers: Record<string, string> = {}, url = TILEJSON_URL): Promise<TileSource> {
  const res = await fetchFn(url, { headers });
  if (!res.ok) throw new Error(`TileJSON: HTTP ${res.status}`);
  const j = (await res.json()) as { tiles?: string[]; maxzoom?: number };
  const template = j.tiles?.[0];
  if (!template) throw new Error('TileJSON without tiles');
  return { template, maxzoom: j.maxzoom ?? 14 };
}

export function tileUrl(template: string, z: number, x: number, y: number): string {
  return template.replace('{z}', String(z)).replace('{x}', String(x)).replace('{y}', String(y));
}

export interface FetchStats {
  tiles: number;
  fromCache: number;
  fetched: number;
  /** Bytes over the network (as received, before decompression where we can tell). */
  networkBytes: number;
  retries: number;
  ms: number;
}

export interface FetchOptions {
  fetch: FetchFn;
  cache?: TileCache;
  headers?: Record<string, string>;
  concurrency?: number;
  maxTiles?: number;
  maxBytes?: number;
  retries?: number;
  /** Backoff base, in milliseconds. */
  backoffMs?: number;
  signal?: AbortSignal;
  onProgress?: (s: FetchStats, total: number) => void;
  sleep?: (ms: number) => Promise<void>;
}

export class DownloadLimitError extends Error {}

const sleepDefault = (ms: number) => new Promise<void>((res) => setTimeout(res, ms));

/** Fetches tiles; the result maps "z/x/y" to the decompressed tile (empty for none). */
export async function fetchTiles(
  source: TileSource,
  tiles: { z: number; x: number; y: number }[],
  opts: FetchOptions,
): Promise<Map<string, Uint8Array>> {
  const maxTiles = opts.maxTiles ?? MAX_TILES;
  const maxBytes = opts.maxBytes ?? MAX_DOWNLOAD_BYTES;
  if (tiles.length > maxTiles) {
    throw new DownloadLimitError(`${tiles.length} tiles: OpenFreeMap allows ${maxTiles} a download; choose a smaller area`);
  }
  const concurrency = Math.min(opts.concurrency ?? CONCURRENCY, 4);
  const sleep = opts.sleep ?? sleepDefault;
  const t0 = Date.now();
  const stats: FetchStats = { tiles: 0, fromCache: 0, fetched: 0, networkBytes: 0, retries: 0, ms: 0 };
  const out = new Map<string, Uint8Array>();
  let next = 0;
  let failed: unknown = null;

  const one = async (z: number, x: number, y: number): Promise<Uint8Array> => {
    const url = tileUrl(source.template, z, x, y);
    const cached = await opts.cache?.get(url);
    if (cached) {
      stats.fromCache++;
      return cached;
    }
    const retries = opts.retries ?? 6;
    for (let attempt = 0; ; attempt++) {
      opts.signal?.throwIfAborted();
      let res: Response | null = null;
      let err: unknown = null;
      try {
        res = await opts.fetch(url, { headers: opts.headers ?? {}, signal: opts.signal ?? null });
      } catch (e) {
        if (opts.signal?.aborted) throw e;
        err = e;
      }
      if (res && (res.status === 404 || res.status === 204)) {
        await opts.cache?.put(url, new Uint8Array(0));
        stats.fetched++;
        return new Uint8Array(0);
      }
      if (res && res.ok) {
        let data: Uint8Array = new Uint8Array(await res.arrayBuffer());
        const len = Number(res.headers.get('content-length')) || data.length;
        stats.networkBytes += len;
        stats.fetched++;
        if (stats.networkBytes > maxBytes) {
          throw new DownloadLimitError(`stopped at ${maxBytes / 1e6} MB, OpenFreeMap's limit for a download`);
        }
        if (isGzip(data)) data = await gunzip(data);
        await opts.cache?.put(url, data);
        return data;
      }
      const retryable = !res || res.status === 429 || res.status >= 500;
      if (!retryable || attempt >= retries) {
        throw new Error(`${url}: ${res ? `HTTP ${res.status}` : String(err)}`);
      }
      stats.retries++;
      const ra = Number(res?.headers.get('retry-after'));
      const base = opts.backoffMs ?? 1000;
      const wait = ra > 0 ? ra * 1000 : base * 2 ** attempt * (0.75 + Math.random() / 2);
      await sleep(Math.min(wait, 60_000));
    }
  };

  const worker = async () => {
    while (!failed && next < tiles.length) {
      const t = tiles[next++]!;
      try {
        out.set(`${t.z}/${t.x}/${t.y}`, await one(t.z, t.x, t.y));
      } catch (e) {
        failed ??= e;
        return;
      }
      stats.tiles++;
      stats.ms = Date.now() - t0;
      opts.onProgress?.({ ...stats }, tiles.length);
    }
  };
  await Promise.all(Array.from({ length: concurrency }, worker));
  if (failed) throw failed;
  stats.ms = Date.now() - t0;
  opts.onProgress?.({ ...stats }, tiles.length);
  return out;
}

/** The browser's cache, the Cache API, keyed by the versioned tile URL. */
export function browserTileCache(name = 'unapebble-tiles-v1'): TileCache | undefined {
  if (typeof caches === 'undefined') return undefined;
  return {
    async get(url) {
      try {
        const c = await caches.open(name);
        const r = await c.match(url);
        return r ? new Uint8Array(await r.arrayBuffer()) : undefined;
      } catch {
        return undefined;
      }
    },
    async put(url, data) {
      try {
        const c = await caches.open(name);
        await c.put(url, new Response(data as BodyInit, { headers: { 'content-type': 'application/x-protobuf' } }));
      } catch {
        // A full or unavailable cache only costs a fetch next time.
      }
    },
  };
}
