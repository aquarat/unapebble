// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// Test helpers: a small MVT encoder and a simulated watch.

import { ByteReader } from '../src/bytes.js';
import { crc32 } from '../src/crc32.js';
import {
  encodeInfo,
  Frame,
  FrameReader,
  frame,
  Kind,
  Status,
  type RawFrame,
  type Transport,
} from '../src/protocol.js';

/** The Unix time a UEPO file holds until, from its header. */
export function epoEnd(b: Uint8Array): number {
  const v = new DataView(b.buffer, b.byteOffset);
  return (v.getUint32(16, true) + v.getUint16(20, true) * 6) * 3600 + 315964800 - 18;
}

// ---- MVT encoding -----------------------------------------------------------

class Pb {
  b: number[] = [];
  varint(v: number): this {
    while (v >= 0x80) {
      this.b.push((v % 128) | 0x80);
      v = Math.floor(v / 128);
    }
    this.b.push(v);
    return this;
  }
  tag(field: number, wire: number): this {
    return this.varint(field * 8 + wire);
  }
  bytes(field: number, data: number[] | Uint8Array): this {
    this.tag(field, 2).varint(data.length);
    for (const x of data) this.b.push(x);
    return this;
  }
  str(field: number, s: string): this {
    return this.bytes(field, new TextEncoder().encode(s));
  }
}

const zz = (n: number) => (n < 0 ? -2 * n - 1 : 2 * n);

/** Geometry commands: parts as in MvtFeature; rings get a ClosePath. */
export function geomCmds(type: number, parts: [number, number][][]): number[] {
  const out: number[] = [];
  let x = 0;
  let y = 0;
  const mv = (p: [number, number]) => {
    out.push(zz(p[0] - x), zz(p[1] - y));
    x = p[0];
    y = p[1];
  };
  if (type === 1) {
    out.push((parts.length << 3) | 1);
    for (const p of parts) mv(p[0]!);
    return out;
  }
  for (const part of parts) {
    out.push((1 << 3) | 1);
    mv(part[0]!);
    out.push(((part.length - 1) << 3) | 2);
    for (const p of part.slice(1)) mv(p);
    if (type === 3) out.push((1 << 3) | 7);
  }
  return out;
}

export interface TestFeature {
  type: number;
  props: Record<string, string | number | boolean>;
  parts: [number, number][][];
  id?: number;
}

export function encodeMvt(layers: { name: string; extent?: number; features: TestFeature[] }[]): Uint8Array {
  const tile = new Pb();
  for (const l of layers) {
    const keys: string[] = [];
    const vals: (string | number | boolean)[] = [];
    const idx = <T>(arr: T[], v: T) => {
      let i = arr.indexOf(v);
      if (i < 0) i = arr.push(v) - 1;
      return i;
    };
    const layer = new Pb();
    layer.tag(15, 0).varint(2);
    layer.str(1, l.name);
    for (const f of l.features) {
      const fe = new Pb();
      if (f.id !== undefined) fe.tag(1, 0).varint(f.id);
      const tags: number[] = [];
      for (const [k, v] of Object.entries(f.props)) tags.push(idx(keys, k), idx(vals, v));
      const tp = new Pb();
      for (const t of tags) tp.varint(t);
      fe.bytes(2, tp.b);
      fe.tag(3, 0).varint(f.type);
      const gp = new Pb();
      for (const c of geomCmds(f.type, f.parts)) gp.varint(c);
      fe.bytes(4, gp.b);
      layer.bytes(2, fe.b);
    }
    for (const k of keys) layer.str(3, k);
    for (const v of vals) {
      const vp = new Pb();
      if (typeof v === 'string') vp.str(1, v);
      else if (typeof v === 'boolean') vp.tag(7, 0).varint(v ? 1 : 0);
      else if (Number.isInteger(v) && v >= 0) vp.tag(5, 0).varint(v);
      else if (Number.isInteger(v)) vp.tag(6, 0).varint(zz(v));
      else {
        vp.tag(3, 1);
        const d = new DataView(new ArrayBuffer(8));
        d.setFloat64(0, v, true);
        for (let i = 0; i < 8; i++) vp.b.push(d.getUint8(i));
      }
      layer.bytes(4, vp.b);
    }
    layer.tag(5, 0).varint(l.extent ?? 4096);
    tile.bytes(3, layer.b);
  }
  return new Uint8Array(tile.b);
}

// ---- A simulated watch --------------------------------------------------------

export interface SimOptions {
  maxData?: number;
  window?: number;
  allowed?: boolean;
  largestMap?: number;
  /** A watch whose firmware takes no orbit files: an INFO of 32 bytes. */
  oldFirmware?: boolean;
  free?: number;
  /** Drop the DATA frame at this offset, once. */
  dropAt?: number;
  /** Close the link once this many bytes are stored, once. */
  disconnectAt?: number;
  /** Never ACK (to test timeouts). */
  silent?: boolean;
}

interface Partial {
  kind: number;
  size: number;
  crc: number;
  data: Uint8Array;
  have: number;
}

/** A watch speaking UMTX; keeps its store across connections, as the real one keeps it in flash. */
export class SimWatch {
  stored = new Map<number, Uint8Array>();
  partial: Partial | null = null;
  received: string[] = [];
  connections = 0;
  dataFrames = 0;
  private dropped = false;
  private disconnected = false;
  private sinceAck = 0;

  constructor(public opts: SimOptions = {}) {}

  get window(): number {
    return this.opts.window ?? 1024;
  }

  /** A new connection to the watch. */
  connect(): SimTransport {
    this.connections++;
    return new SimTransport(this);
  }

  handle(f: RawFrame, t: SimTransport): void {
    const r = new ByteReader(f.payload);
    const send = (type: number, payload: number[] | Uint8Array = []) => t.deliver(frame(type, new Uint8Array(payload)));
    const u32 = (v: number) => [v & 0xff, (v >>> 8) & 0xff, (v >>> 16) & 0xff, (v >>> 24) & 0xff];
    this.received.push(`${f.type}`);
    switch (f.type) {
      case Frame.Hello: {
        const map = this.stored.get(Kind.Map);
        const route = this.stored.get(Kind.Route);
        const epo = this.stored.get(Kind.Epo);
        t.deliver(
          encodeInfo({
            version: 1,
            allowed: this.opts.allowed ?? true,
            maxData: this.opts.maxData ?? 240,
            window: this.window,
            largestMap: this.opts.largestMap ?? 1 << 20,
            free: this.opts.free ?? 1 << 20,
            mapSize: map?.length ?? 0,
            mapCrc: map ? crc32(map) : 0,
            routeSize: route?.length ?? 0,
            routeCrc: route ? crc32(route) : 0,
            epo: this.opts.oldFirmware
              ? null
              : { size: epo?.length ?? 0, crc: epo ? crc32(epo) : 0, end: epo ? epoEnd(epo) : 0 },
          }),
        );
        return;
      }
      case Frame.Begin: {
        const kind = r.u8();
        r.u8();
        const size = r.u32();
        const crc = r.u32();
        if (!(this.opts.allowed ?? true)) return send(Frame.Ready, [Status.NotAllowed, ...u32(0)]);
        if (kind === Kind.Map && size > (this.opts.largestMap ?? 1 << 20)) return send(Frame.Ready, [Status.TooBig, ...u32(0)]);
        const p = this.partial;
        if (!p || p.kind !== kind || p.size !== size || p.crc !== crc) {
          this.partial = { kind, size, crc, data: new Uint8Array(size), have: 0 };
        }
        this.sinceAck = 0;
        return send(Frame.Ready, [Status.Ok, ...u32(this.partial!.have)]);
      }
      case Frame.Data: {
        this.dataFrames++;
        const off = r.u32();
        const bytes = r.bytes(r.left);
        const p = this.partial;
        if (!p) return send(Frame.Error, [Status.NoTransfer, ...u32(0)]);
        if (this.opts.dropAt !== undefined && off === this.opts.dropAt && !this.dropped) {
          this.dropped = true;
          return;
        }
        if (bytes.length > (this.opts.maxData ?? 240)) return send(Frame.Error, [Status.Invalid, ...u32(p.have)]);
        if (off !== p.have) return send(Frame.Error, [Status.Offset, ...u32(p.have)]);
        if (off + bytes.length > p.size) return send(Frame.Error, [Status.Invalid, ...u32(p.have)]);
        p.data.set(bytes, off);
        p.have += bytes.length;
        this.sinceAck += bytes.length;
        if (this.opts.disconnectAt !== undefined && p.have >= this.opts.disconnectAt && !this.disconnected) {
          this.disconnected = true;
          t.drop('simulated link loss');
          return;
        }
        if (this.opts.silent) return;
        if (this.sinceAck >= this.window / 2 || p.have === p.size) {
          this.sinceAck = 0;
          send(Frame.Ack, u32(p.have));
        }
        return;
      }
      case Frame.End: {
        const p = this.partial;
        if (!p) return send(Frame.Done, [Status.NoTransfer]);
        if (p.have !== p.size) return send(Frame.Done, [Status.Invalid]);
        if (crc32(p.data) !== p.crc) return send(Frame.Done, [Status.Crc]);
        this.stored.set(p.kind, p.data);
        this.partial = null;
        return send(Frame.Done, [Status.Ok]);
      }
      case Frame.Cancel:
        this.partial = null;
        return send(Frame.Done, [Status.Ok]);
      case Frame.Delete: {
        const kind = r.u8();
        this.stored.delete(kind);
        return send(Frame.Done, [Status.Ok]);
      }
    }
  }
}

export class SimTransport implements Transport {
  onFrame: ((f: RawFrame) => void) | null = null;
  onClose: ((reason: string) => void) | null = null;
  private reader = new FrameReader();
  private open = true;
  sent: number[] = [];

  constructor(private readonly watch: SimWatch) {}

  deliver(bytes: Uint8Array): void {
    if (!this.open) return;
    // As over a stream: the watch's frames arrive asynchronously.
    setTimeout(() => {
      if (!this.open) return;
      for (const f of this.reader.push(bytes)) this.onFrame?.(f);
    }, 0);
  }

  drop(reason: string): void {
    if (!this.open) return;
    this.open = false;
    setTimeout(() => this.onClose?.(reason), 0);
  }

  isOpen(): boolean {
    return this.open;
  }

  private async send(f: Uint8Array): Promise<void> {
    if (!this.open) throw new Error('closed');
    this.sent.push(f[2]!);
    // The watch sees frames in order, after a turn of the event loop.
    await new Promise((r) => setTimeout(r, 0));
    if (!this.open) return;
    const rd = new FrameReader();
    for (const fr of rd.push(f)) this.watch.handle(fr, this);
  }

  sendControl(f: Uint8Array): Promise<void> {
    return this.send(f);
  }

  sendData(f: Uint8Array): Promise<void> {
    return this.send(f);
  }

  async close(): Promise<void> {
    this.open = false;
  }
}
