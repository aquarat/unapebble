// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { createServer, type AddressInfo, type Server } from 'node:net';

import { afterEach, describe, expect, it } from 'vitest';

import { fromBase64, toBase64 } from '../src/bytes.js';
import { connectConsole, lineFrameBytes } from '../src/node/console.js';
import { FrameReader, Kind, MapsClient, uploadWithResume } from '../src/protocol.js';
import { SimWatch, type SimTransport } from './helpers.js';

/** A TCP "serial console": echoes what it is sent, chats, and runs `maps rx` lines through a simulated watch. */
function fakeConsole(watch: SimWatch, lineMax = 128): Promise<{ server: Server; port: number; tooLong: string[] }> {
  const tooLong: string[] = [];
  const server = createServer((sock) => {
    let buf = '';
    sock.write('\r\nunapebble> ');
    const link = {
      deliver: (b: Uint8Array) => sock.write(`[12.345] some log line\r\nmaps tx ${toBase64(b)}\r\n\x1b[0munapebble> `),
      drop: () => sock.destroy(),
    } as unknown as SimTransport;
    sock.on('data', (d) => {
      buf += d.toString('latin1');
      let nl: number;
      while ((nl = buf.indexOf('\n')) >= 0) {
        const line = buf.slice(0, nl).replace(/\r$/, '');
        buf = buf.slice(nl + 1);
        sock.write(`${line}\r\n`); // echo
        if (line.length > lineMax - 1) {
          tooLong.push(line);
          continue;
        }
        const m = /^maps rx (\S+)$/.exec(line);
        if (!m) continue;
        for (const f of new FrameReader().push(fromBase64(m[1]!))) watch.handle(f, link);
      }
    });
  });
  return new Promise((res) => server.listen(0, '127.0.0.1', () => res({ server, port: (server.address() as AddressInfo).port, tooLong })));
}

let server: Server | null = null;
afterEach(() => {
  server?.close();
  server = null;
});

describe('console transport', () => {
  it('fits frames in a shell line', () => {
    expect(lineFrameBytes(128)).toBe(87);
    // "maps rx " plus base64 of 87 bytes is 124 characters, under the 127 a 128-byte buffer takes.
    expect(8 + 4 * Math.ceil(87 / 3)).toBeLessThanOrEqual(127);
  });

  it('sends a file over a TCP console, ignoring other output', async () => {
    const watch = new SimWatch({ maxData: 240, window: 512 });
    const c = await fakeConsole(watch);
    server = c.server;
    const f = new Uint8Array(1000).map((_, i) => (i * 7) & 0xff);
    const t = await connectConsole(`127.0.0.1:${c.port}`, { paceMs: 0 });
    expect(t.maxData).toBe(80);
    const client = new MapsClient(t);
    expect((await client.hello()).maxData).toBe(240);
    await client.upload(Kind.Route, f);
    expect(watch.stored.get(Kind.Route)).toEqual(f);
    expect(c.tooLong).toEqual([]);
    await t.close();
  });

  it('resumes after the console connection drops', async () => {
    const watch = new SimWatch({ maxData: 240, window: 400, disconnectAt: 480 });
    const c = await fakeConsole(watch);
    server = c.server;
    const f = new Uint8Array(1200).map((_, i) => (i * 13) & 0xff);
    await uploadWithResume(() => connectConsole(`127.0.0.1:${c.port}`, { paceMs: 0 }), Kind.Map, f, { sleep: async () => {} });
    expect(watch.stored.get(Kind.Map)).toEqual(f);
    expect(watch.connections).toBe(0); // the fake console, not SimWatch.connect, made the links
  });
});
