// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

import { describe, expect, it } from 'vitest';

import { crc32 } from '../src/crc32.js';
import {
  begin,
  BLE_FALLBACK_DATA,
  Cancelled,
  data,
  describeFrame,
  Frame,
  FrameReader,
  hello,
  Kind,
  LinkLost,
  MapsClient,
  splitFrames,
  Status,
  uploadWithResume,
  WatchError,
  type RawFrame,
  type Transport,
} from '../src/protocol.js';
import { smallEpo } from '../src/fixtures.js';
import { SimWatch } from './helpers.js';

function file(n: number, seed = 1): Uint8Array {
  const b = new Uint8Array(n);
  let s = seed;
  for (let i = 0; i < n; i++) {
    s = (s * 1103515245 + 12345) >>> 0;
    b[i] = s >>> 24;
  }
  return b;
}

const noSleep = async () => {};

describe('frames', () => {
  it('encodes frames as u16 length, type, payload', () => {
    expect([...hello()]).toEqual([2, 0, 1, 1]);
    expect([...begin(2, 0x1234, 0xdeadbeef)]).toEqual([11, 0, 2, 2, 0, 0x34, 0x12, 0, 0, 0xef, 0xbe, 0xad, 0xde]);
    expect([...data(5, new Uint8Array([9, 8]))]).toEqual([7, 0, 3, 5, 0, 0, 0, 9, 8]);
  });

  it('reassembles frames from a stream, byte by byte', () => {
    const stream = new Uint8Array([...hello(), ...data(1, new Uint8Array([1, 2, 3])), ...begin(1, 2, 3)]);
    const r = new FrameReader();
    const got: RawFrame[] = [];
    for (const b of stream) got.push(...r.push(new Uint8Array([b])));
    expect(got.map((f) => f.type)).toEqual([Frame.Hello, Frame.Data, Frame.Begin]);
    expect(splitFrames(stream).length).toBe(3);
    expect(describeFrame(got[1]!)).toBe(`DATA offset=1 len=3 crc=0x${crc32(new Uint8Array([1, 2, 3])).toString(16).padStart(8, '0')}`);
  });
});

describe('client against a simulated watch', () => {
  it('says hello and reads INFO', async () => {
    const w = new SimWatch({ maxData: 200, window: 800 });
    w.stored.set(Kind.Route, file(100));
    const c = new MapsClient(w.connect());
    const info = await c.hello();
    expect(info).toMatchObject({ version: 1, allowed: true, maxData: 200, window: 800, routeSize: 100, routeCrc: crc32(file(100)), mapSize: 0 });
  });

  it('reads the orbit file in INFO, and none from a firmware that takes none', async () => {
    const epo = smallEpo();
    const w = new SimWatch();
    w.stored.set(Kind.Epo, epo);
    expect((await new MapsClient(w.connect()).hello()).epo).toEqual({
      size: epo.length,
      crc: crc32(epo),
      end: 1795996800 - 18 + 12 * 3600,
    });
    expect((await new MapsClient(new SimWatch().connect()).hello()).epo).toEqual({ size: 0, crc: 0, end: 0 });
    expect((await new MapsClient(new SimWatch({ oldFirmware: true }).connect()).hello()).epo).toBeNull();
  });

  it('sends an orbit file as its own kind', async () => {
    const epo = smallEpo();
    const w = new SimWatch();
    await uploadWithResume(async () => w.connect(), Kind.Epo, epo, {});
    expect(w.stored.get(Kind.Epo)).toEqual(epo);
    expect(w.stored.has(Kind.Map)).toBe(false);
  });

  it('sends a file in a window of DATA frames', async () => {
    const w = new SimWatch({ maxData: 100, window: 400 });
    const t = w.connect();
    const c = new MapsClient(t);
    const f = file(2345);
    const progress: number[] = [];
    let maxAhead = 0;
    await c.upload(Kind.Map, f, {
      onProgress: (p) => {
        progress.push(p.acked);
        maxAhead = Math.max(maxAhead, p.sent - p.acked);
      },
    });
    expect(w.stored.get(Kind.Map)).toEqual(f);
    expect(w.dataFrames).toBe(24);
    expect(maxAhead).toBeLessThanOrEqual(400);
    expect(progress[progress.length - 1]).toBe(2345);
    expect(t.sent[t.sent.length - 1]).toBe(Frame.End);
  });

  it('keeps DATA within the transport’s limit', async () => {
    const w = new SimWatch({ maxData: 240, window: 1000 });
    const t = w.connect();
    Object.defineProperty(t, 'maxData', { value: 50 });
    const c = new MapsClient(t);
    const sizes: number[] = [];
    await c.upload(Kind.Route, file(500), { onProgress: (p) => sizes.push(p.frameData) });
    expect(sizes.every((s) => s === 50)).toBe(true);
    expect(w.dataFrames).toBe(10);
  });

  it('resumes from where the watch says', async () => {
    const w = new SimWatch({ maxData: 100, window: 300 });
    const f = file(1000);
    w.partial = { kind: Kind.Map, size: 1000, crc: crc32(f), data: f.slice(), have: 600 };
    w.partial.data.fill(0, 600);
    const c = new MapsClient(w.connect());
    let from = -1;
    await c.upload(Kind.Map, f, { onProgress: (p) => (from = p.resumedFrom) });
    expect(from).toBe(600);
    expect(w.dataFrames).toBe(4);
    expect(w.stored.get(Kind.Map)).toEqual(f);
  });

  it('starts again when the partial file is a different one', async () => {
    const w = new SimWatch({ maxData: 100, window: 300 });
    w.partial = { kind: Kind.Map, size: 1000, crc: 1, data: new Uint8Array(1000), have: 600 };
    const f = file(1000, 2);
    await new MapsClient(w.connect()).upload(Kind.Map, f);
    expect(w.dataFrames).toBe(10);
    expect(w.stored.get(Kind.Map)).toEqual(f);
  });

  it('rewinds on ERROR(wrong offset) after a lost frame, once', async () => {
    const w = new SimWatch({ maxData: 100, window: 500, dropAt: 300 });
    const logs: string[] = [];
    const f = file(1500);
    await new MapsClient(w.connect()).upload(Kind.Map, f, { log: (s) => logs.push(s) });
    expect(w.stored.get(Kind.Map)).toEqual(f);
    expect(logs.filter((l) => l.includes('expects 300')).length).toBe(1);
    // 15 frames, plus the lost one, plus the frames after it that drew ERRORs.
    expect(w.dataFrames).toBeLessThanOrEqual(15 + 1 + 5);
  });

  it('sends again from the last ACK when the watch goes quiet', async () => {
    const w = new SimWatch({ maxData: 100, window: 1000, dropAt: 900 });
    const f = file(1000);
    const logs: string[] = [];
    // The last frame is lost and nothing follows it to draw an ERROR: only a timeout notices.
    await new MapsClient(w.connect()).upload(Kind.Map, f, { ackTimeoutMs: 20, log: (s) => logs.push(s) });
    expect(w.stored.get(Kind.Map)).toEqual(f);
    expect(logs.some((l) => l.includes('no ACK past'))).toBe(true);
  });

  it('gives up when the watch stops answering', async () => {
    const w = new SimWatch({ maxData: 100, window: 200, silent: true });
    await expect(new MapsClient(w.connect()).upload(Kind.Map, file(1000), { ackTimeoutMs: 5, maxStalls: 2 })).rejects.toBeInstanceOf(LinkLost);
  });

  it('reports a refusal', async () => {
    const w = new SimWatch({ allowed: false });
    await expect(new MapsClient(w.connect()).upload(Kind.Map, file(10))).rejects.toMatchObject({ status: Status.NotAllowed });
    const w2 = new SimWatch({ largestMap: 100 });
    const e = await new MapsClient(w2.connect()).upload(Kind.Map, file(1000)).catch((x: unknown) => x);
    expect(e).toBeInstanceOf(WatchError);
    expect((e as WatchError).status).toBe(Status.TooBig);
  });

  it('cancels', async () => {
    const w = new SimWatch({ maxData: 100, window: 200 });
    const ac = new AbortController();
    const c = new MapsClient(w.connect());
    const p = c.upload(Kind.Map, file(5000), {
      signal: ac.signal,
      onProgress: (pr) => {
        if (pr.acked >= 1000) ac.abort();
      },
    });
    await expect(p).rejects.toBeInstanceOf(Cancelled);
    expect(w.partial).toBeNull();
    expect(w.stored.has(Kind.Map)).toBe(false);
  });

  it('deletes', async () => {
    const w = new SimWatch();
    w.stored.set(Kind.Route, file(10));
    const c = new MapsClient(w.connect());
    await c.hello();
    await c.delete(Kind.Route);
    expect(w.stored.has(Kind.Route)).toBe(false);
  });

  it('reconnects after a dropped link and resumes', async () => {
    const w = new SimWatch({ maxData: 100, window: 400, disconnectAt: 1200 });
    const f = file(3000);
    const attempts: number[] = [];
    const resumed: number[] = [];
    await uploadWithResume(async () => w.connect(), Kind.Map, f, {
      sleep: noSleep,
      onProgress: (p) => {
        attempts.push(p.attempt);
        resumed.push(p.resumedFrom);
      },
    });
    expect(w.stored.get(Kind.Map)).toEqual(f);
    expect(w.connections).toBe(2);
    expect(Math.max(...attempts)).toBe(2);
    expect(Math.max(...resumed)).toBe(1200);
    // No byte sent twice beyond the window in flight at the drop.
    expect(w.dataFrames).toBeLessThanOrEqual(30 + 4);
  });

  it('gives up reconnecting after the attempts', async () => {
    let n = 0;
    const connect = async (): Promise<Transport> => {
      n++;
      throw new LinkLost('no watch');
    };
    await expect(uploadWithResume(connect, Kind.Map, file(10), { attempts: 3, sleep: noSleep })).rejects.toBeInstanceOf(LinkLost);
    expect(n).toBe(3);
  });

  it('falls back to 180-byte DATA when a Bluetooth write is too long', async () => {
    const w = new SimWatch({ maxData: 240, window: 2000 });
    const t = w.connect();
    Object.defineProperty(t, 'shrinkOnWriteError', { value: true });
    const send = t.sendData.bind(t);
    t.sendData = async (fr) => {
      if (fr.length > BLE_FALLBACK_DATA + 7) throw new Error('GATT write too long');
      return send(fr);
    };
    const f = file(1000);
    const sizes = new Set<number>();
    await new MapsClient(t).upload(Kind.Map, f, { onProgress: (p) => sizes.add(p.frameData), log: () => {} });
    expect(w.stored.get(Kind.Map)).toEqual(f);
    expect(sizes.has(BLE_FALLBACK_DATA)).toBe(true);
    expect(w.dataFrames).toBe(Math.ceil(1000 / BLE_FALLBACK_DATA));
  });
});
