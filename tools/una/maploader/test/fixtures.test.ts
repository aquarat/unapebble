// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The committed fixtures (tests/fixtures/maps) are what the generator writes:
// regenerate them with `npm run fixtures` after changing the format.

import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import { describe, expect, it } from 'vitest';

import { dumpUmap, dumpUrte } from '../src/dump.js';
import { session, sessionText, smallEpo, smallMap, smallRoute } from '../src/fixtures.js';
import { decodeUmap } from '../src/umap.js';

const DIR = join(import.meta.dirname, '../../../../tests/fixtures/maps');
const read = (n: string) => new Uint8Array(readFileSync(join(DIR, n)));
const text = (n: string) => readFileSync(join(DIR, n), 'utf8');

describe('fixtures', () => {
  it('are up to date', () => {
    const umap = smallMap();
    const urte = smallRoute();
    expect(read('small.umap')).toEqual(umap);
    expect(text('small.umap.txt')).toBe(dumpUmap(umap));
    expect(read('small.urte')).toEqual(urte);
    expect(text('small.urte.txt')).toBe(dumpUrte(urte));
    expect(read('session.bin')).toEqual(session(urte));
    expect(text('session.txt')).toBe(sessionText(session(urte)));
    expect(read('small.uepo')).toEqual(smallEpo());
  });

  it('cover what the firmware tests need', () => {
    const umap = smallMap();
    const m = decodeUmap(umap);
    expect(m.levels.length).toBe(2);
    expect(m.levels[0]!.tiles.some((t) => t.length === 0)).toBe(true);
    const dump = dumpUmap(umap);
    expect(dump).toMatch(/^poly \d+ rings=2$/m);
    expect(dump).toMatch(/^line .*-\d+/m);
    expect(dump).toMatch(/^point .* name=Zürich$/m);
    expect(umap.length).toBeLessThan(4096);
  });
});
