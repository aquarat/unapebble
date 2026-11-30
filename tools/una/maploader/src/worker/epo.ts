// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// /epo/EPO.DAT: MediaTek's GPS orbit predictions, which the page cannot fetch itself (the server
// sends no CORS headers), fetched by the Worker, checked against their MD5 file and cached at the
// edge for a few hours. One fixed upstream file and nothing else: no path or query reaches the
// upstream.

import { parseEpo } from '../epo.js';

export const EPO_PATH = '/epo/EPO.DAT';
export const UPSTREAM = 'https://epodownload.mediatek.com/EPO.DAT';
export const UPSTREAM_MD5 = 'https://epodownload.mediatek.com/EPO.MD5';
/** The edge keeps a copy this long; MediaTek publishes a new file once a day. */
export const EDGE_TTL_S = 6 * 3600;
/** Browsers this long. */
export const BROWSER_TTL_S = 3600;
/** MediaTek's file is 270 KiB, 30 days of GPS. */
export const MAX_BYTES = 512 * 1024;

export interface EpoDeps {
  fetch: (url: string, init?: RequestInit) => Promise<Response>;
  /** The edge cache, or null. */
  cache: Cache | null;
  waitUntil: (p: Promise<unknown>) => void;
  /** Lower-case hex MD5 of the bytes. */
  md5: (b: Uint8Array) => Promise<string>;
}

const text = (status: number, body: string, extra: Record<string, string> = {}) =>
  new Response(body, {
    status,
    headers: { 'Content-Type': 'text/plain; charset=utf-8', 'Cache-Control': 'no-store', ...extra },
  });

/** The response a browser gets, from what is cached or fetched. */
function forBrowser(r: Response, head: boolean): Response {
  const headers = new Headers(r.headers);
  headers.set('Cache-Control', `public, max-age=${BROWSER_TTL_S}`);
  return new Response(head ? null : r.body, { status: 200, headers });
}

async function fetchChecked(deps: EpoDeps): Promise<{ bytes: Uint8Array; lastModified: string }> {
  const [dat, md5] = await Promise.all([deps.fetch(UPSTREAM), deps.fetch(UPSTREAM_MD5)]);
  if (!dat.ok) throw new Error(`EPO.DAT: HTTP ${dat.status}`);
  if (!md5.ok) throw new Error(`EPO.MD5: HTTP ${md5.status}`);
  const declared = Number(dat.headers.get('Content-Length') ?? '0');
  if (declared > MAX_BYTES) throw new Error(`EPO.DAT: ${declared} bytes`);
  const bytes = new Uint8Array(await dat.arrayBuffer());
  if (bytes.length > MAX_BYTES) throw new Error(`EPO.DAT: ${bytes.length} bytes`);
  const want = /[0-9a-f]{32}/i.exec(await md5.text())?.[0]?.toLowerCase();
  if (!want) throw new Error('EPO.MD5 holds no MD5');
  const have = await deps.md5(bytes);
  if (have !== want) throw new Error(`EPO.DAT's MD5 is ${have}, EPO.MD5 says ${want}`);
  parseEpo(bytes);
  return { bytes, lastModified: dat.headers.get('Last-Modified') ?? '' };
}

export async function handleEpo(req: Request, deps: EpoDeps): Promise<Response> {
  const url = new URL(req.url);
  if (url.pathname !== EPO_PATH) return text(404, 'Not found');
  if (req.method !== 'GET' && req.method !== 'HEAD') {
    return text(405, 'Method not allowed', { Allow: 'GET, HEAD' });
  }
  const head = req.method === 'HEAD';
  // One cache entry, whatever the query
  const key = new Request(new URL(EPO_PATH, url.origin).toString());

  const hit = await deps.cache?.match(key);
  if (hit) return forBrowser(hit, head);

  let got: { bytes: Uint8Array; lastModified: string };
  try {
    got = await fetchChecked(deps);
  } catch (e) {
    return text(502, `The satellite data could not be fetched: ${(e as Error).message}`);
  }

  const headers = new Headers({
    'Content-Type': 'application/octet-stream',
    'Content-Length': String(got.bytes.length),
    'X-Content-Type-Options': 'nosniff',
    'Cache-Control': `public, max-age=${EDGE_TTL_S}`,
  });
  if (got.lastModified) headers.set('X-EPO-Last-Modified', got.lastModified);
  const fresh = new Response(got.bytes as BodyInit, { status: 200, headers });
  if (deps.cache) deps.waitUntil(deps.cache.put(key, fresh.clone()));
  return forBrowser(fresh, head);
}
