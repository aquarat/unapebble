// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { gzipSync } from 'node:zlib';

import { describe, expect, it } from 'vitest';

import { DownloadLimitError, fetchTiles, getTileSource, tileUrl, type TileCache } from '../src/tiles.js';

const SRC = { template: 'https://t.example/planet/v1/{z}/{x}/{y}.pbf', maxzoom: 14 };

function memCache(): TileCache & { m: Map<string, Uint8Array> } {
  const m = new Map<string, Uint8Array>();
  return { m, get: async (u) => m.get(u), put: async (u, d) => void m.set(u, d) };
}

const tiles = (n: number) => Array.from({ length: n }, (_, i) => ({ z: 14, x: i, y: 0 }));

describe('tile fetching', () => {
  it('reads the template from TileJSON', async () => {
    const f = async () => new Response(JSON.stringify({ tiles: ['https://x/planet/123/{z}/{x}/{y}.pbf'], maxzoom: 14 }));
    expect(await getTileSource(f)).toEqual({ template: 'https://x/planet/123/{z}/{x}/{y}.pbf', maxzoom: 14 });
    expect(tileUrl(SRC.template, 14, 1, 2)).toBe('https://t.example/planet/v1/14/1/2.pbf');
  });

  it('fetches at most 3 at a time, caches, and sends the headers', async () => {
    let active = 0;
    let peak = 0;
    const seen: string[] = [];
    const fetchFn = async (url: string, init?: RequestInit) => {
      seen.push(url);
      expect((init?.headers as Record<string, string>)['User-Agent']).toBe('ua');
      active++;
      peak = Math.max(peak, active);
      await new Promise((r) => setTimeout(r, 2));
      active--;
      return new Response(new Uint8Array([1, 2, 3]));
    };
    const cache = memCache();
    const got = await fetchTiles(SRC, tiles(10), { fetch: fetchFn, cache, headers: { 'User-Agent': 'ua' } });
    expect(peak).toBe(3);
    expect(got.size).toBe(10);
    expect([...got.get('14/4/0')!]).toEqual([1, 2, 3]);
    expect(cache.m.size).toBe(10);
    const again = await fetchTiles(SRC, tiles(10), { fetch: fetchFn, cache, headers: { 'User-Agent': 'ua' } });
    expect(again.size).toBe(10);
    expect(seen.length).toBe(10);
  });

  it('retries on 429 and 5xx with backoff', async () => {
    let n = 0;
    const waits: number[] = [];
    const fetchFn = async () => {
      n++;
      if (n === 1) return new Response('', { status: 429, headers: { 'retry-after': '2' } });
      if (n === 2) return new Response('', { status: 503 });
      return new Response(new Uint8Array([7]));
    };
    const got = await fetchTiles(SRC, tiles(1), { fetch: fetchFn, sleep: async (ms) => void waits.push(ms) });
    expect([...got.get('14/0/0')!]).toEqual([7]);
    expect(waits[0]).toBe(2000);
    expect(waits.length).toBe(2);
  });

  it('does not retry a 403, and takes a 404 as an empty tile', async () => {
    await expect(fetchTiles(SRC, tiles(1), { fetch: async () => new Response('', { status: 403 }) })).rejects.toThrow(/403/);
    const got = await fetchTiles(SRC, tiles(1), { fetch: async () => new Response('', { status: 404 }) });
    expect(got.get('14/0/0')!.length).toBe(0);
  });

  it('refuses more than 3,000 tiles and stops at 50 MB', async () => {
    await expect(fetchTiles(SRC, tiles(3001), { fetch: async () => new Response('') })).rejects.toBeInstanceOf(DownloadLimitError);
    const big = new Uint8Array(1000);
    await expect(fetchTiles(SRC, tiles(20), { fetch: async () => new Response(big), maxBytes: 5000 })).rejects.toBeInstanceOf(DownloadLimitError);
  });

  it('decompresses gzip tiles', async () => {
    const got = await fetchTiles(SRC, tiles(1), { fetch: async () => new Response(gzipSync(Buffer.from([4, 5, 6]))) });
    expect([...got.get('14/0/0')!]).toEqual([4, 5, 6]);
  });
});
