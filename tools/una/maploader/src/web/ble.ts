// SPDX-FileCopyrightText: 2026 The unapebble authors
// SPDX-License-Identifier: Apache-2.0

// The transfer over Web Bluetooth: control frames written with response on
// the control characteristic, whose notifications carry the watch's frames
// (one a notification); DATA frames written without response on the data
// characteristic.

import { splitFrames, type RawFrame, type Transport } from '../protocol.js';

export const SERVICE_UUID = '1d6a0001-8f2b-4c49-a1b5-6f6e6d617073';
export const CONTROL_UUID = '1d6a0002-8f2b-4c49-a1b5-6f6e6d617073';
export const DATA_UUID = '1d6a0003-8f2b-4c49-a1b5-6f6e6d617073';

export function bluetoothAvailable(): boolean {
  return typeof navigator !== 'undefined' && !!navigator.bluetooth;
}

/** Shows the browser's chooser of watches advertising the maps service. */
export async function requestWatch(): Promise<BluetoothDevice> {
  if (!navigator.bluetooth) throw new Error('This browser has no Web Bluetooth (use Chrome on Android or desktop)');
  return navigator.bluetooth.requestDevice({ filters: [{ services: [SERVICE_UUID] }] });
}

class BleTransport implements Transport {
  onFrame: ((f: RawFrame) => void) | null = null;
  onClose: ((reason: string) => void) | null = null;
  // Web Bluetooth does not expose the ATT MTU: the client takes INFO's DATA
  // size and falls back to 180 bytes if a write of that size fails.
  readonly shrinkOnWriteError = true;
  private closed = false;

  constructor(
    private readonly device: BluetoothDevice,
    private readonly control: BluetoothRemoteGATTCharacteristic,
    private readonly dataChar: BluetoothRemoteGATTCharacteristic,
  ) {
    control.addEventListener('characteristicvaluechanged', this.onNotify);
    device.addEventListener('gattserverdisconnected', this.onDisconnect);
  }

  private onNotify = (ev: Event) => {
    const v = (ev.target as BluetoothRemoteGATTCharacteristic).value;
    if (!v) return;
    for (const f of splitFrames(new Uint8Array(v.buffer.slice(v.byteOffset, v.byteOffset + v.byteLength)))) {
      this.onFrame?.(f);
    }
  };

  private onDisconnect = () => {
    this.detach();
    this.onClose?.('Bluetooth disconnected');
  };

  private detach(): void {
    if (this.closed) return;
    this.closed = true;
    this.control.removeEventListener('characteristicvaluechanged', this.onNotify);
    this.device.removeEventListener('gattserverdisconnected', this.onDisconnect);
  }

  isOpen(): boolean {
    return !this.closed && !!this.device.gatt?.connected;
  }

  async sendControl(frame: Uint8Array): Promise<void> {
    await this.control.writeValueWithResponse(frame as BufferSource);
  }

  async sendData(frame: Uint8Array): Promise<void> {
    await this.dataChar.writeValueWithoutResponse(frame as BufferSource);
  }

  async close(): Promise<void> {
    this.detach();
    try {
      await this.control.stopNotifications();
    } catch {
      // already gone
    }
    this.device.gatt?.disconnect();
  }
}

/** Connects (or reconnects) to a chosen watch. */
export async function connectBle(device: BluetoothDevice): Promise<Transport> {
  if (!device.gatt) throw new Error('no GATT on this device');
  const server = await device.gatt.connect();
  const svc = await server.getPrimaryService(SERVICE_UUID);
  const control = await svc.getCharacteristic(CONTROL_UUID);
  const data = await svc.getCharacteristic(DATA_UUID);
  const t = new BleTransport(device, control, data);
  // Subscribing needs the encrypted link; Chrome pairs here if needed.
  await control.startNotifications();
  return t;
}
