// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The site's Worker. It runs first only for /epo/* (wrangler.jsonc, run_worker_first); everything
// else is the static assets.

import { handleEpo } from './epo.js';

interface Env {
  ASSETS: { fetch(req: Request): Promise<Response> };
}

interface Context {
  waitUntil(p: Promise<unknown>): void;
}

async function md5(b: Uint8Array): Promise<string> {
  const d = new Uint8Array(await crypto.subtle.digest('MD5', b as BufferSource));
  return Array.from(d, (x) => x.toString(16).padStart(2, '0')).join('');
}

export default {
  async fetch(req: Request, env: Env, ctx: Context): Promise<Response> {
    if (new URL(req.url).pathname.startsWith('/epo/')) {
      return handleEpo(req, {
        fetch: (u, i) => fetch(u, i),
        cache: (caches as unknown as { default: Cache }).default,
        waitUntil: (p) => ctx.waitUntil(p),
        md5,
      });
    }
    return env.ASSETS.fetch(req);
  },
};
