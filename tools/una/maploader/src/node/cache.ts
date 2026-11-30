// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// A tile cache on disk for the command line, keyed by the versioned URL:
// <dir>/<host>/<path>, decompressed; an empty file is an empty tile.

import { mkdir, readFile, rename, writeFile } from 'node:fs/promises';
import { dirname, join } from 'node:path';

import type { TileCache } from '../tiles.js';

export function diskTileCache(dir: string): TileCache {
  const path = (url: string) => {
    const u = new URL(url);
    const safe = (u.host + u.pathname).split('/').filter((s) => s && s !== '..' && s !== '.');
    return join(dir, ...safe);
  };
  return {
    async get(url) {
      try {
        return new Uint8Array(await readFile(path(url)));
      } catch {
        return undefined;
      }
    },
    async put(url, data) {
      const p = path(url);
      await mkdir(dirname(p), { recursive: true });
      const tmp = `${p}.${process.pid}.tmp`;
      await writeFile(tmp, data);
      await rename(tmp, p);
    },
  };
}
