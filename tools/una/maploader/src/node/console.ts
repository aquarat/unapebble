// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The transfer over the watch's console, for development: frames go as
// "maps rx <base64>" lines, answers come back as "maps tx <base64>" lines
// among the console's other output. Here over a raw TCP serial console.

import { connect, type Socket } from 'node:net';

import { fromBase64, toBase64 } from '../bytes.js';
import { DATA_OVERHEAD, FrameReader, type RawFrame, type Transport } from '../protocol.js';

export interface ConsoleOptions {
  /** Longest command line the shell takes (CONFIG_SHELL_CMD_BUFF_SIZE, default 128). */
  lineMax?: number;
  /** Pause after each line, so that the shell's receive buffer keeps up. */
  paceMs?: number;
  log?: (s: string) => void;
}

const PREFIX = 'maps rx ';

/** Most frame bytes a line carries: base64 of n bytes is 4 * ceil(n / 3) characters. */
export function lineFrameBytes(lineMax: number): number {
  const chars = lineMax - PREFIX.length - 1; // the line buffer keeps a terminator
  return Math.floor(chars / 4) * 3;
}

export class ConsoleTransport implements Transport {
  onFrame: ((f: RawFrame) => void) | null = null;
  onClose: ((reason: string) => void) | null = null;
  readonly maxData: number;
  private text = '';
  private reader = new FrameReader();
  private readonly pace: number;

  constructor(
    private readonly sock: Socket,
    private readonly opts: ConsoleOptions = {},
  ) {
    this.maxData = lineFrameBytes(opts.lineMax ?? 128) - DATA_OVERHEAD;
    this.pace = opts.paceMs ?? 20;
    sock.setNoDelay(true);
    sock.on('data', (d: Buffer) => this.onData(d));
    sock.on('close', () => this.onClose?.('console connection closed'));
    sock.on('error', (e) => this.onClose?.(`console: ${e.message}`));
  }

  private onData(d: Buffer): void {
    this.text += d.toString('latin1');
    let nl: number;
    while ((nl = this.text.search(/[\r\n]/)) >= 0) {
      const line = this.text.slice(0, nl);
      this.text = this.text.slice(nl + 1);
      // Strip ANSI escapes the console may add around its output.
      const clean = line.replace(/\x1b\[[0-9;?]*[A-Za-z]/g, '');
      const m = /maps tx ([A-Za-z0-9+/=]+)\s*$/.exec(clean);
      if (!m) continue;
      try {
        for (const f of this.reader.push(fromBase64(m[1]!))) this.onFrame?.(f);
      } catch {
        this.opts.log?.(`bad line: ${clean}`);
      }
    }
    if (this.text.length > 65536) this.text = this.text.slice(-4096);
  }

  private async line(frame: Uint8Array): Promise<void> {
    const s = `${PREFIX}${toBase64(frame)}\r\n`;
    if (s.length - 2 > (this.opts.lineMax ?? 128) - 1) throw new Error(`frame of ${frame.length} bytes is too long for a console line`);
    await new Promise<void>((res, rej) => this.sock.write(s, (e) => (e ? rej(e) : res())));
    if (this.pace) await new Promise((r) => setTimeout(r, this.pace));
  }

  sendControl(frame: Uint8Array): Promise<void> {
    return this.line(frame);
  }

  sendData(frame: Uint8Array): Promise<void> {
    return this.line(frame);
  }

  async close(): Promise<void> {
    this.sock.end();
    this.sock.destroy();
  }
}

export function connectConsole(hostPort: string, opts: ConsoleOptions = {}): Promise<ConsoleTransport> {
  const m = /^(.*):(\d+)$/.exec(hostPort);
  if (!m) throw new Error(`--tcp HOST:PORT, not ${hostPort}`);
  const host = m[1]!.replace(/^\[|\]$/g, '');
  return new Promise((res, rej) => {
    const sock = connect({ host, port: Number(m[2]) }, () => {
      sock.off('error', rej);
      res(new ConsoleTransport(sock, opts));
    });
    sock.once('error', rej);
  });
}
