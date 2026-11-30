// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { createHash } from 'node:crypto';

import { describe, expect, it } from 'vitest';

import { crc32 } from '../src/crc32.js';
import { buildUepo, gpsHour, hourToUnix, parseEpo, RECORD_LEN, UEPO_HEADER_SIZE } from '../src/epo.js';
import { syntheticEpo } from '../src/fixtures.js';
import { BROWSER_TTL_S, EDGE_TTL_S, EPO_PATH, handleEpo, MAX_BYTES, UPSTREAM, UPSTREAM_MD5, type EpoDeps } from '../src/worker/epo.js';

// 2026-11-30 00:00 GPS
const FIRST = 411120;
const SET = 32 * RECORD_LEN;
const le32 = (b: Uint8Array, at: number) => new DataView(b.buffer, b.byteOffset).getUint32(at, true);
const le16 = (b: Uint8Array, at: number) => new DataView(b.buffer, b.byteOffset).getUint16(at, true);

describe('GPS time', () => {
  it('is 18 s ahead of UTC, in hours from 1980-01-06', () => {
    expect(gpsHour(Date.UTC(2026, 10, 30) / 1000 - 18)).toBe(FIRST);
    expect(gpsHour(Date.UTC(2026, 10, 30) / 1000 - 19)).toBe(FIRST - 1);
    expect(hourToUnix(FIRST)).toBe(Date.UTC(2026, 10, 30) / 1000 - 18);
  });
});

describe('parseEpo', () => {
  it('takes sets of the 32 GPS satellites, six hours apart', () => {
    const e = parseEpo(syntheticEpo(FIRST, 120));
    expect(e).toMatchObject({ firstHour: FIRST, sets: 120, perSet: 32 });
    expect(e.records.length).toBe(276480);
  });

  it('refuses what is not', () => {
    expect(() => parseEpo(new Uint8Array(0))).toThrow(/not an EPO file/);
    expect(() => parseEpo(syntheticEpo(FIRST, 2).subarray(72))).toThrow(/not an EPO file/);
    expect(() => parseEpo(syntheticEpo(FIRST + 1, 1))).toThrow(/not on a set/);
    const late = syntheticEpo(FIRST, 2);
    late[SET + 5 * RECORD_LEN] ^= 1;
    expect(() => parseEpo(late)).toThrow(/record 37 is for hour/);
    const glonass = syntheticEpo(FIRST, 1);
    glonass[3] = 65;
    expect(() => parseEpo(glonass)).toThrow(/satellite 65/);
    // An empty slot is no error
    const empty = syntheticEpo(FIRST, 1);
    empty[5 * RECORD_LEN + 3] = 0;
    expect(parseEpo(empty).sets).toBe(1);
  });
});

describe('buildUepo', () => {
  const epo = parseEpo(syntheticEpo(FIRST, 120));

  it('takes the days from the set holding now', () => {
    // 2026-12-01 13:00 GPS: set 6 of the file, from 12:00
    const now = hourToUnix(FIRST + 37) + 100;
    const u = buildUepo(epo, { nowS: now, days: 7, sourceUtc: 1796000000 });
    expect(u.firstHour).toBe(FIRST + 36);
    expect(u.sets).toBe(28);
    expect(u.start).toBe(hourToUnix(FIRST + 36));
    expect(u.end).toBe(hourToUnix(FIRST + 36 + 168));

    const b = u.bytes;
    expect(b.length).toBe(UEPO_HEADER_SIZE + 28 * SET);
    expect(new TextDecoder().decode(b.subarray(0, 4))).toBe('UEPO');
    expect(le16(b, 4)).toBe(1);
    expect(le16(b, 6)).toBe(64);
    expect(le32(b, 8)).toBe(b.length);
    expect(le32(b, 12)).toBe(crc32(b.subarray(16)));
    expect(le32(b, 16)).toBe(FIRST + 36);
    expect(le16(b, 20)).toBe(28);
    expect(le16(b, 22)).toBe(32);
    expect(b[24]).toBe(1);
    expect(b[25]).toBe(0);
    expect(le32(b, 28)).toBe(1796000000);
    expect(new TextDecoder().decode(b.subarray(40, 56))).toBe('MediaTek EPO GPS');
    expect(b.subarray(64)).toEqual(epo.records.subarray(6 * SET, 34 * SET));
  });

  it('takes what is left near the end, and nothing past it', () => {
    const last = hourToUnix(FIRST + 119 * 6);
    expect(buildUepo(epo, { nowS: last, days: 7 }).sets).toBe(1);
    expect(() => buildUepo(epo, { nowS: last + 6 * 3600, days: 7 })).toThrow(/run out/);
  });

  it('starts at the first set before it', () => {
    expect(buildUepo(epo, { nowS: hourToUnix(FIRST) - 86400, days: 3 }).firstHour).toBe(FIRST);
  });

  it('refuses more than the watch takes', () => {
    const big = parseEpo(syntheticEpo(FIRST, 400));
    expect(() => buildUepo(big, { nowS: hourToUnix(FIRST), days: 100 })).toThrow(/more than the watch takes/);
  });
});

// ---- The Worker's route ----------------------------------------------------

const md5 = async (b: Uint8Array) => createHash('md5').update(b).digest('hex');

class MemCache {
  map = new Map<string, Response>();
  puts = 0;
  async match(r: Request): Promise<Response | undefined> {
    return this.map.get(r.url)?.clone();
  }
  async put(r: Request, res: Response): Promise<void> {
    this.puts++;
    this.map.set(r.url, res);
  }
}

function deps(over: Partial<EpoDeps> & { upstream?: Uint8Array; md5Text?: string; status?: number } = {}) {
  const dat = over.upstream ?? syntheticEpo(FIRST, 120);
  const calls: string[] = [];
  const cache = new MemCache();
  const pending: Promise<unknown>[] = [];
  const d: EpoDeps = {
    fetch: async (u: string) => {
      calls.push(u);
      if (u === UPSTREAM) {
        return new Response(dat as BodyInit, {
          status: over.status ?? 200,
          headers: { 'Last-Modified': 'Mon, 30 Nov 2026 08:53:52 GMT' },
        });
      }
      if (u === UPSTREAM_MD5) return new Response(over.md5Text ?? `${createHash('md5').update(dat).digest('hex')}\n`);
      throw new Error(`unexpected fetch ${u}`);
    },
    cache: cache as unknown as Cache,
    waitUntil: (p) => pending.push(p),
    md5,
    ...over,
  };
  return { d, calls, cache, pending, dat };
}

const get = (path: string, method = 'GET') => new Request(`https://unapebble.aquarat.co.uk${path}`, { method });

describe('the /epo route', () => {
  it('fetches, checks and caches the one file', async () => {
    const t = deps();
    const r = await handleEpo(get(EPO_PATH), t.d);
    expect(r.status).toBe(200);
    expect(r.headers.get('Cache-Control')).toBe(`public, max-age=${BROWSER_TTL_S}`);
    expect(r.headers.get('X-EPO-Last-Modified')).toBe('Mon, 30 Nov 2026 08:53:52 GMT');
    expect(new Uint8Array(await r.arrayBuffer())).toEqual(t.dat);
    expect(t.calls).toEqual([UPSTREAM, UPSTREAM_MD5]);
    await Promise.all(t.pending);
    expect(t.cache.puts).toBe(1);
    const stored = t.cache.map.get(`https://unapebble.aquarat.co.uk${EPO_PATH}`)!;
    expect(stored.headers.get('Cache-Control')).toBe(`public, max-age=${EDGE_TTL_S}`);

    // Then from the cache, whatever the query
    const again = await handleEpo(get(`${EPO_PATH}?x=1`), t.d);
    expect(again.status).toBe(200);
    expect(again.headers.get('Cache-Control')).toBe(`public, max-age=${BROWSER_TTL_S}`);
    expect(new Uint8Array(await again.arrayBuffer())).toEqual(t.dat);
    expect(t.calls.length).toBe(2);

    const head = await handleEpo(get(EPO_PATH, 'HEAD'), t.d);
    expect(head.status).toBe(200);
    expect(await head.text()).toBe('');
  });

  it('serves nothing else and fetches nothing else', async () => {
    const t = deps();
    for (const p of ['/epo/', '/epo/EPO.MD5', '/epo/QG_R.DAT', '/epo/EPO.DAT/x', '/epo/..%2fEPO.DAT']) {
      expect((await handleEpo(get(p), t.d)).status).toBe(404);
    }
    expect((await handleEpo(get(EPO_PATH, 'POST'), t.d)).status).toBe(405);
    expect(t.calls).toEqual([]);
  });

  it('refuses what does not check, and caches none of it', async () => {
    const bad = [
      deps({ md5Text: '0123456789abcdef0123456789abcdef' }),
      deps({ md5Text: 'nothing' }),
      deps({ status: 503 }),
      deps({ upstream: new Uint8Array(1000) }),
      deps({ upstream: syntheticEpo(FIRST, Math.ceil(MAX_BYTES / SET) + 1) }),
    ];
    for (const t of bad) {
      const r = await handleEpo(get(EPO_PATH), t.d);
      expect(r.status).toBe(502);
      expect(r.headers.get('Cache-Control')).toBe('no-store');
      expect(t.cache.puts).toBe(0);
    }
  });
});
