// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The map transfer protocol (UMTX): frames, and a client over any transport
// (Bluetooth, USB, the console). docs/boards/unawatch/maps-format.md.

import { ByteReader, ByteWriter } from './bytes.js';
import { crc32 } from './crc32.js';

export const PROTO_VERSION = 1;
export const FRAME_HDR = 3;

export const Frame = {
  Hello: 0x01,
  Begin: 0x02,
  Data: 0x03,
  End: 0x04,
  Cancel: 0x05,
  Delete: 0x06,
  Info: 0x81,
  Ready: 0x82,
  Ack: 0x83,
  Done: 0x84,
  Error: 0x85,
} as const;

export const FRAME_NAMES: Record<number, string> = Object.fromEntries(
  Object.entries(Frame).map(([k, v]) => [v, k.toUpperCase()]),
);

export const Kind = { Map: 1, Route: 2, Epo: 3 } as const;
export type KindT = (typeof Kind)[keyof typeof Kind];

export const Status = {
  Ok: 0,
  Busy: 1,
  NoSpace: 2,
  Invalid: 3,
  Crc: 4,
  NotAllowed: 5,
  Io: 6,
  NoTransfer: 7,
  Offset: 8,
  TooBig: 9,
  Format: 10,
} as const;

export const STATUS_TEXT: Record<number, string> = {
  0: 'ok',
  1: 'busy',
  2: 'no space on the watch',
  3: 'invalid request',
  4: 'CRC mismatch',
  5: 'not allowed now (open Maps > Load maps on the watch)',
  6: 'I/O error on the watch',
  7: 'no transfer in progress',
  8: 'wrong offset',
  9: 'larger than the watch takes',
  10: 'not a file of a kind and version the watch reads',
};

export const INFO_F_ALLOWED = 0x01;

/** A DATA frame's header: the frame header and the u32 offset. */
export const DATA_OVERHEAD = FRAME_HDR + 4;
/** DATA bytes a frame when a Bluetooth write of the INFO's size fails (a 190-byte write, ATT MTU 193). */
export const BLE_FALLBACK_DATA = 180;

export function frame(type: number, payload: Uint8Array = new Uint8Array(0)): Uint8Array {
  const w = new ByteWriter(FRAME_HDR + payload.length);
  w.u16(1 + payload.length).u8(type).bytes(payload);
  return w.finish();
}

export const hello = () => frame(Frame.Hello, new Uint8Array([PROTO_VERSION]));
export const begin = (kind: number, size: number, crc: number) =>
  frame(Frame.Begin, new ByteWriter(10).u8(kind).u8(0).u32(size).u32(crc).finish());
export const data = (offset: number, bytes: Uint8Array) =>
  frame(Frame.Data, new ByteWriter(4 + bytes.length).u32(offset).bytes(bytes).finish());
export const end = () => frame(Frame.End);
export const cancel = () => frame(Frame.Cancel);
export const del = (kind: number) => frame(Frame.Delete, new Uint8Array([kind]));

export interface RawFrame {
  type: number;
  payload: Uint8Array;
}

/** Reassembles frames from a byte stream (USB, the console). */
export class FrameReader {
  private buf = new Uint8Array(0);

  push(chunk: Uint8Array): RawFrame[] {
    const b = new Uint8Array(this.buf.length + chunk.length);
    b.set(this.buf);
    b.set(chunk, this.buf.length);
    const out: RawFrame[] = [];
    let at = 0;
    while (b.length - at >= 2) {
      const len = b[at]! | (b[at + 1]! << 8);
      if (len < 1) {
        // Not a frame: skip a byte to resynchronise.
        at++;
        continue;
      }
      if (b.length - at < 2 + len) break;
      out.push({ type: b[at + 2]!, payload: b.slice(at + 3, at + 2 + len) });
      at += 2 + len;
    }
    this.buf = b.slice(at);
    return out;
  }
}

/** Splits a buffer holding whole frames (a notification, a console line). */
export function splitFrames(b: Uint8Array): RawFrame[] {
  const r = new FrameReader();
  return r.push(b);
}

export interface Info {
  version: number;
  allowed: boolean;
  maxData: number;
  window: number;
  largestMap: number;
  free: number;
  mapSize: number;
  mapCrc: number;
  routeSize: number;
  routeCrc: number;
  /**
   * Satellite orbit predictions: null when the watch's firmware takes none (an INFO of 32 bytes),
   * else their size (0 for none), CRC and the Unix time they hold until.
   */
  epo: { size: number; crc: number; end: number } | null;
}

export function parseInfo(p: Uint8Array): Info {
  const r = new ByteReader(p);
  const version = r.u8();
  const flags = r.u8();
  const maxData = r.u16();
  const window = r.u16();
  r.u16();
  return {
    version,
    allowed: (flags & INFO_F_ALLOWED) !== 0,
    maxData,
    window,
    largestMap: r.u32(),
    free: r.u32(),
    mapSize: r.u32(),
    mapCrc: r.u32(),
    routeSize: r.u32(),
    routeCrc: r.u32(),
    epo: r.left >= 12 ? { size: r.u32(), crc: r.u32(), end: r.u32() } : null,
  };
}

export function encodeInfo(i: Info): Uint8Array {
  const w = new ByteWriter(44)
    .u8(i.version)
    .u8(i.allowed ? INFO_F_ALLOWED : 0)
    .u16(i.maxData)
    .u16(i.window)
    .u16(0)
    .u32(i.largestMap)
    .u32(i.free)
    .u32(i.mapSize)
    .u32(i.mapCrc)
    .u32(i.routeSize)
    .u32(i.routeCrc);
  if (i.epo) w.u32(i.epo.size).u32(i.epo.crc).u32(i.epo.end);
  return frame(Frame.Info, w.finish());
}

/** A one-line description of a frame, for logs and the session fixture. */
export function describeFrame(f: RawFrame): string {
  const name = FRAME_NAMES[f.type] ?? `0x${f.type.toString(16)}`;
  const r = new ByteReader(f.payload);
  const hex = (v: number) => `0x${v.toString(16).padStart(8, '0')}`;
  try {
    switch (f.type) {
      case Frame.Hello:
        return `${name} version=${r.u8()}`;
      case Frame.Begin: {
        const kind = r.u8();
        r.u8();
        return `${name} kind=${kind} size=${r.u32()} crc=${hex(r.u32())}`;
      }
      case Frame.Data: {
        const off = r.u32();
        return `${name} offset=${off} len=${r.left} crc=${hex(crc32(r.bytes(r.left)))}`;
      }
      case Frame.Delete:
        return `${name} kind=${r.u8()}`;
      case Frame.Info: {
        const i = parseInfo(f.payload);
        return `${name} version=${i.version} allowed=${i.allowed ? 1 : 0} max_data=${i.maxData} window=${i.window} largest_map=${i.largestMap} free=${i.free} map=${i.mapSize}/${hex(i.mapCrc)} route=${i.routeSize}/${hex(i.routeCrc)}`;
      }
      case Frame.Ready:
        return `${name} status=${r.u8()} offset=${r.u32()}`;
      case Frame.Ack:
        return `${name} offset=${r.u32()}`;
      case Frame.Done:
        return `${name} status=${r.u8()}`;
      case Frame.Error:
        return `${name} status=${r.u8()} offset=${r.u32()}`;
      default:
        return f.payload.length ? `${name} len=${f.payload.length}` : name;
    }
  } catch {
    return `${name} (short payload, ${f.payload.length} bytes)`;
  }
}

/**
 * What the client needs of a link. Control frames (HELLO, BEGIN, END, CANCEL,
 * DELETE) and DATA frames may take different paths (two characteristics over
 * Bluetooth); on a byte stream they are the same.
 */
export interface Transport {
  sendControl(frame: Uint8Array): Promise<void>;
  sendData(frame: Uint8Array): Promise<void>;
  /** Most DATA bytes a frame this link carries, if it knows. */
  readonly maxData?: number;
  /** Whether a failed DATA write may mean "too long" (Bluetooth: retry at BLE_FALLBACK_DATA). */
  readonly shrinkOnWriteError?: boolean;
  /** Frames from the watch, and the link going away. Set by the client. */
  onFrame: ((f: RawFrame) => void) | null;
  onClose: ((reason: string) => void) | null;
  /** Whether the link is still up (so that it can be used again). */
  isOpen?(): boolean;
  close(): Promise<void>;
}

export class WatchError extends Error {
  constructor(
    readonly status: number,
    what: string,
  ) {
    super(`${what}: ${STATUS_TEXT[status] ?? `status ${status}`}`);
  }
}

export class LinkLost extends Error {}
export class Timeout extends Error {}
export class Cancelled extends Error {
  constructor() {
    super('cancelled');
  }
}

export interface Progress {
  kind: number;
  total: number;
  /** Bytes the watch has stored. */
  acked: number;
  /** Bytes sent (may run ahead of acked by up to the window). */
  sent: number;
  /** Where this attempt started (a resumed transfer's offset). */
  resumedFrom: number;
  /** Bytes a second stored in this attempt. */
  rate: number;
  attempt: number;
  frameData: number;
}

export interface UploadOptions {
  onProgress?: (p: Progress) => void;
  signal?: AbortSignal;
  /** Without an ACK for this long, send again from the last ACK. */
  ackTimeoutMs?: number;
  /** Give up after this many such stalls in a row. */
  maxStalls?: number;
  /** How long END may take (the watch reads the file back). */
  doneTimeoutMs?: number;
  log?: (s: string) => void;
  /** Used for the progress callback's attempt number. */
  attempt?: number;
}

/** The protocol over one connection. */
export class MapsClient {
  private inbox: RawFrame[] = [];
  private waiter: (() => void) | null = null;
  private closed: string | null = null;
  info: Info | null = null;

  constructor(
    readonly t: Transport,
    private readonly now: () => number = () => Date.now(),
  ) {
    t.onFrame = (f) => {
      this.inbox.push(f);
      this.wake();
    };
    t.onClose = (reason) => {
      this.closed = reason || 'link closed';
      this.wake();
    };
  }

  private wake(): void {
    const w = this.waiter;
    this.waiter = null;
    w?.();
  }

  /** The next frame from the watch; throws on timeout, a closed link or abort. */
  async next(timeoutMs: number, signal?: AbortSignal): Promise<RawFrame> {
    for (;;) {
      const f = this.inbox.shift();
      if (f) return f;
      if (this.closed) throw new LinkLost(this.closed);
      signal?.throwIfAborted();
      let timer: ReturnType<typeof setTimeout> | undefined;
      let timedOut = false;
      const onAbort = () => this.wake();
      await new Promise<void>((res) => {
        this.waiter = res;
        timer = setTimeout(() => {
          timedOut = true;
          this.wake();
        }, timeoutMs);
        signal?.addEventListener('abort', onAbort, { once: true });
      });
      clearTimeout(timer);
      signal?.removeEventListener('abort', onAbort);
      if (timedOut && this.inbox.length === 0 && !this.closed) throw new Timeout(`no answer in ${timeoutMs} ms`);
    }
  }

  /** Waits for a frame of one of the types, dropping others (stray ACKs of an earlier transfer). */
  private async expect(types: number[], timeoutMs: number, signal?: AbortSignal): Promise<RawFrame> {
    const until = this.now() + timeoutMs;
    for (;;) {
      const left = until - this.now();
      if (left <= 0) throw new Timeout(`no ${types.map((t) => FRAME_NAMES[t]).join('/')} in ${timeoutMs} ms`);
      const f = await this.next(left, signal);
      if (types.includes(f.type)) return f;
    }
  }

  async hello(timeoutMs = 5000): Promise<Info> {
    await this.t.sendControl(hello());
    const f = await this.expect([Frame.Info], timeoutMs);
    this.info = parseInfo(f.payload);
    return this.info;
  }

  /** Sends a file; resumes where the watch says if it holds its beginning. */
  async upload(kind: number, file: Uint8Array, opts: UploadOptions = {}): Promise<void> {
    const info = this.info ?? (await this.hello());
    if (!info.allowed) throw new WatchError(Status.NotAllowed, 'transfer');
    const signal = opts.signal;
    const log = opts.log ?? (() => {});
    const size = file.length;
    const crc = crc32(file);

    await this.t.sendControl(begin(kind, size, crc));
    const ready = await this.expect([Frame.Ready, Frame.Error], 10_000, signal);
    const rr = new ByteReader(ready.payload);
    const status = rr.u8();
    const from = rr.u32();
    if (ready.type === Frame.Error || status !== Status.Ok) throw new WatchError(status, 'BEGIN');
    if (from > size) throw new Error(`watch resumes from ${from}, past the end (${size})`);
    if (from) log(`resuming at ${from} of ${size}`);

    const window = Math.max(1, info.window || 1);
    let frameData = Math.min(info.maxData || BLE_FALLBACK_DATA, this.t.maxData ?? Infinity, window);
    if (frameData < 1) throw new Error('no room for DATA');

    let acked = from;
    let next = from;
    let rewoundTo = -1;
    let stalls = 0;
    const t0 = this.now();
    const report = () =>
      opts.onProgress?.({
        kind,
        total: size,
        acked,
        sent: next,
        resumedFrom: from,
        rate: ((acked - from) * 1000) / Math.max(1, this.now() - t0),
        attempt: opts.attempt ?? 1,
        frameData,
      });
    report();

    try {
      while (acked < size) {
        // Fill the window.
        while (next < size) {
          const len = Math.min(frameData, size - next);
          if (next + len - acked > window) break;
          signal?.throwIfAborted();
          if (this.closed) throw new LinkLost(this.closed);
          try {
            await this.t.sendData(data(next, file.subarray(next, next + len)));
          } catch (e) {
            if (this.closed) throw new LinkLost(this.closed);
            if (this.t.shrinkOnWriteError && frameData > BLE_FALLBACK_DATA) {
              log(`a ${len}-byte DATA write failed (${String(e)}); using ${BLE_FALLBACK_DATA}`);
              frameData = BLE_FALLBACK_DATA;
              continue;
            }
            throw new LinkLost(`write failed: ${String(e)}`);
          }
          next += len;
          if (this.inbox.length) break; // look at answers between frames
        }
        report();
        // Answers: ACK moves the window, ERROR rewinds, silence resends.
        let f: RawFrame;
        try {
          f = await this.next(this.inbox.length ? 0 : (opts.ackTimeoutMs ?? 4000), signal);
        } catch (e) {
          if (!(e instanceof Timeout)) throw e;
          if (next < size && next - acked + Math.min(frameData, size - next) <= window) continue;
          if (++stalls > (opts.maxStalls ?? 4)) throw new LinkLost('the watch stopped answering');
          log(`no ACK past ${acked}; sending again from there`);
          next = acked;
          rewoundTo = acked;
          continue;
        }
        const r = new ByteReader(f.payload);
        if (f.type === Frame.Ack) {
          const off = r.u32();
          if (off > acked) {
            acked = Math.min(off, size);
            stalls = 0;
            if (acked > next) next = acked;
            if (acked > rewoundTo) rewoundTo = -1;
          }
        } else if (f.type === Frame.Error) {
          const st = r.u8();
          const off = r.u32();
          if (st !== Status.Offset) throw new WatchError(st, 'DATA');
          if (off > size) throw new Error(`watch expects offset ${off}, past the end`);
          // Frames sent after the one it missed all draw the same ERROR: rewind once.
          if (off === rewoundTo && next > off) continue;
          log(`watch expects ${off}; sending again from there`);
          if (off > acked) acked = off;
          next = off;
          rewoundTo = off;
        } else if (f.type === Frame.Done) {
          throw new WatchError(r.u8() || Status.NoTransfer, 'transfer ended by the watch');
        }
      }
      report();
      await this.t.sendControl(end());
      const done = await this.expect([Frame.Done, Frame.Error], opts.doneTimeoutMs ?? 60_000, signal);
      const st = new ByteReader(done.payload).u8();
      if (done.type === Frame.Error || st !== Status.Ok) throw new WatchError(st, 'END');
    } catch (e) {
      if (signal?.aborted && !(e instanceof LinkLost)) {
        await this.cancel().catch(() => {});
        throw new Cancelled();
      }
      throw e;
    }
  }

  async cancel(timeoutMs = 5000): Promise<void> {
    await this.t.sendControl(cancel());
    const f = await this.expect([Frame.Done], timeoutMs);
    const st = new ByteReader(f.payload).u8();
    if (st !== Status.Ok && st !== Status.NoTransfer) throw new WatchError(st, 'CANCEL');
  }

  async delete(kind: number, timeoutMs = 10_000): Promise<void> {
    await this.t.sendControl(del(kind));
    const f = await this.expect([Frame.Done], timeoutMs);
    const st = new ByteReader(f.payload).u8();
    if (st !== Status.Ok) throw new WatchError(st, 'DELETE');
  }
}

export interface ResumeOptions extends UploadOptions {
  /** Reconnect attempts after a dropped link. */
  attempts?: number;
  /** Wait before reconnecting, in milliseconds (doubles each time). */
  reconnectDelayMs?: number;
  sleep?: (ms: number) => Promise<void>;
}

/**
 * Sends a file, reconnecting after a dropped link: connect, HELLO, BEGIN
 * again, and the watch's READY says where to carry on.
 */
export async function uploadWithResume(
  connect: () => Promise<Transport>,
  kind: number,
  file: Uint8Array,
  opts: ResumeOptions = {},
): Promise<void> {
  const attempts = opts.attempts ?? 5;
  const sleep = opts.sleep ?? ((ms: number) => new Promise<void>((res) => setTimeout(res, ms)));
  let delay = opts.reconnectDelayMs ?? 1000;
  for (let attempt = 1; ; attempt++) {
    opts.signal?.throwIfAborted();
    let t: Transport | null = null;
    try {
      t = await connect();
      const c = new MapsClient(t);
      await c.hello();
      await c.upload(kind, file, { ...opts, attempt });
      return;
    } catch (e) {
      const retry = e instanceof LinkLost || e instanceof Timeout;
      if (!retry || attempt >= attempts || opts.signal?.aborted) throw e;
      opts.log?.(`link lost (${(e as Error).message}); reconnecting (attempt ${attempt + 1} of ${attempts})`);
      await t?.close().catch(() => {});
      await sleep(delay);
      delay = Math.min(delay * 2, 15_000);
    }
  }
}
