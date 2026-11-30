// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The transfer over WebUSB: the watch's vendor interface (class 0xff,
// subclass 0x4d, protocol 0x01) carries frames as a byte stream on a bulk OUT
// and a bulk IN endpoint.

import { FrameReader, type RawFrame, type Transport } from '../protocol.js';

export const USB_VENDOR = 0x1209;
export const USB_PRODUCT = 0x0002;
export const USB_CLASS = 0xff;
export const USB_SUBCLASS = 0x4d;
export const USB_PROTOCOL = 0x01;

export function usbAvailable(): boolean {
  return typeof navigator !== 'undefined' && !!navigator.usb;
}

export async function requestUsbWatch(): Promise<USBDevice> {
  if (!navigator.usb) throw new Error('This browser has no WebUSB (use Chrome or Edge)');
  return navigator.usb.requestDevice({ filters: [{ vendorId: USB_VENDOR, productId: USB_PRODUCT }] });
}

interface Found {
  config: number;
  iface: number;
  alt: number;
  epIn: number;
  epOut: number;
  packet: number;
}

function findInterface(dev: USBDevice): Found | null {
  for (const cfg of dev.configurations) {
    for (const iface of cfg.interfaces) {
      for (const alt of iface.alternates) {
        if (alt.interfaceClass !== USB_CLASS || alt.interfaceSubclass !== USB_SUBCLASS || alt.interfaceProtocol !== USB_PROTOCOL) continue;
        const epIn = alt.endpoints.find((e) => e.direction === 'in' && e.type === 'bulk');
        const epOut = alt.endpoints.find((e) => e.direction === 'out' && e.type === 'bulk');
        if (!epIn || !epOut) continue;
        return {
          config: cfg.configurationValue,
          iface: iface.interfaceNumber,
          alt: alt.alternateSetting,
          epIn: epIn.endpointNumber,
          epOut: epOut.endpointNumber,
          packet: epIn.packetSize || 64,
        };
      }
    }
  }
  return null;
}

class UsbTransport implements Transport {
  onFrame: ((f: RawFrame) => void) | null = null;
  onClose: ((reason: string) => void) | null = null;
  private reader = new FrameReader();
  private closed = false;

  constructor(
    private readonly dev: USBDevice,
    private readonly f: Found,
  ) {
    navigator.usb?.addEventListener('disconnect', this.onUnplug);
    void this.readLoop();
  }

  private onUnplug = (ev: Event) => {
    if ((ev as USBConnectionEvent).device === this.dev) this.lost('USB unplugged');
  };

  private lost(reason: string): void {
    if (this.closed) return;
    this.closed = true;
    navigator.usb?.removeEventListener('disconnect', this.onUnplug);
    this.onClose?.(reason);
  }

  private async readLoop(): Promise<void> {
    while (!this.closed) {
      try {
        const r = await this.dev.transferIn(this.f.epIn, Math.max(512, this.f.packet));
        if (r.status === 'stall') {
          await this.dev.clearHalt('in', this.f.epIn);
          continue;
        }
        if (r.data && r.data.byteLength) {
          const b = new Uint8Array(r.data.buffer.slice(r.data.byteOffset, r.data.byteOffset + r.data.byteLength));
          for (const fr of this.reader.push(b)) this.onFrame?.(fr);
        }
      } catch (e) {
        this.lost(`USB: ${String(e)}`);
        return;
      }
    }
  }

  private async out(frame: Uint8Array): Promise<void> {
    const r = await this.dev.transferOut(this.f.epOut, frame as BufferSource);
    if (r.status !== 'ok' || r.bytesWritten !== frame.length) throw new Error(`USB write: ${r.status}`);
  }

  isOpen(): boolean {
    return !this.closed;
  }

  sendControl(frame: Uint8Array): Promise<void> {
    return this.out(frame);
  }

  sendData(frame: Uint8Array): Promise<void> {
    return this.out(frame);
  }

  async close(): Promise<void> {
    this.closed = true;
    navigator.usb?.removeEventListener('disconnect', this.onUnplug);
    try {
      await this.dev.releaseInterface(this.f.iface);
    } catch {
      // gone already
    }
    try {
      await this.dev.close();
    } catch {
      // gone already
    }
  }
}

/** Opens a watch's maps interface. After an unplug, finds the watch again among the permitted devices. */
export async function connectUsb(dev: USBDevice): Promise<Transport> {
  let d = dev;
  if (navigator.usb) {
    const known = await navigator.usb.getDevices();
    const same = known.find((k) => k === dev) ??
      known.find((k) => k.vendorId === dev.vendorId && k.productId === dev.productId && (!dev.serialNumber || k.serialNumber === dev.serialNumber));
    if (same) d = same;
  }
  if (!d.opened) await d.open();
  const f = findInterface(d);
  if (!f) throw new Error('the watch has no maps interface (is the firmware recent?)');
  if (!d.configuration || d.configuration.configurationValue !== f.config) await d.selectConfiguration(f.config);
  await d.claimInterface(f.iface);
  if (f.alt) await d.selectAlternateInterface(f.iface, f.alt);
  return new UsbTransport(d, f);
}
