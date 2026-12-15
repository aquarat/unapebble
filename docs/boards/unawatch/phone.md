# Connecting the watch to an Android phone with Gadgetbridge

PebbleOS on the UNA Watch talks to a phone over Bluetooth Low Energy with the
Pebble protocol, like any Pebble. [Gadgetbridge](https://gadgetbridge.org), a
free Android app that supports Pebbles, works with it today. This page was
written with Gadgetbridge 2026.11.1 from F-Droid on a Pixel 6a running
Android 17; the screenshots are from that test.

## What works, and what does not yet

| | |
| --- | --- |
| Pairing | Yes: numeric comparison, confirmed on the phone and on the watch; the bond survives restarts of both |
| Reconnecting | Yes: after a restart of the watch, within a few seconds; after the phone's Bluetooth was turned off and on, once Gadgetbridge is opened (see Troubleshooting) |
| Time | Yes: the watch takes the phone's time and time zone when it connects |
| Notifications | Yes: the phone's notifications, as Gadgetbridge forwards them |
| Incoming calls | Yes: the caller is shown, with accept and decline |
| Battery level | Yes: shown in Gadgetbridge |
| Screenshots of the watch | Yes: Gadgetbridge's *Take Screenshot* (66 kB in about 5 s) |
| Gadgetbridge's app manager | Opens, but lists only what Gadgetbridge installed itself |
| Installing apps and watchfaces | Not tried yet |
| App messages (PebbleKit) | Not tried yet: no installed watchapp uses them |
| The Core Devices Pebble app | [Experimental setup](#trying-the-core-devices-pebble-app); notifications and installs unconfirmed |
| Weather | [Setup steps](#weather); not yet tested on a UNA Watch |
| iPhone (ANCS, AMS) | Not tried yet |

The watch has Bluetooth while PebbleOS's Bluetooth is on (*Settings >
Bluetooth*), on the radio of its BLE module (see [](#unawatch-bluetooth)).

## Install Gadgetbridge

Install Gadgetbridge from [F-Droid](https://f-droid.org/packages/nodomain.freeyourgadget.gadgetbridge/).
On its first start it walks through its permissions: it needs at least
*Bluetooth scan*, *Bluetooth connect*, *Notifications* and, for forwarding
the phone's notifications, *Notification access*.

## Pair

1. Make the watch pairable: a watch without a paired phone is, and
   advertises its name. The watch keeps one phone: to pair another, forget
   the old one first on the watch (*Settings > Bluetooth*, select the phone,
   *Forget*).
2. In Gadgetbridge, tap **+** (*Connect new device*). The watch shows up as
   *Pebble* followed by the last four digits of its address, e.g.
   *Pebble 45CE*. Tap it.

   ```{thumbnail} images/phone-discovery.webp
   :title: Gadgetbridge finds the watch.
   ```

3. Android asks whether to pair, then shows a six-digit code. The watch
   asks *Pair?*, with the phone's name and the same code.

   ```{thumbnail} images/phone-pairing-code.webp
   :title: The pairing code on the phone.
   ```

   ```{thumbnail} images/watch-pairing.webp
   :title: The same code on the watch.
   ```

4. If the codes match, tap **Pair** on the phone and press **Up** (the upper
   button on the left) on the watch: it is the tick at the top of the
   watch's action bar. **Down** declines.
5. Gadgetbridge shows the watch as *Connected*, with its battery level.

   ```{thumbnail} images/phone-connected.webp
   :title: The watch in Gadgetbridge.
   ```

From then on the phone and the watch reconnect by themselves.

## Notifications

Gadgetbridge forwards the notifications Android shows. By default it forwards
none while the phone's screen is on: turn on *Settings > Notifications >
…also when screen is on* in Gadgetbridge to have them on the watch at once.

```{thumbnail} images/watch-notification.webp
:title: A notification on the watch.
```

```{thumbnail} images/watch-call.webp
:title: An incoming call (Gadgetbridge's test call).
```

```{thumbnail} images/watch-face-via-gadgetbridge.webp
:title: The watchface, taken with Gadgetbridge's Take Screenshot.
```

## Trying the Core Devices Pebble app

The phone can find the watch but still choose apps for the wrong screen.
The UNA Watch runs apps for the Pebble Round 2 (*GABBRO*). The Pebble app
defaults to *EMERY* for watches it doesn't recognise.

1. In the Pebble app, open **Settings > Phone > Debug** and turn on
   **Show debug options**.
2. Set **Watch type for unknown devices** to **GABBRO**. This setting
   applies to all unrecognised watches. Note the old value to undo the test.
3. Close and reopen the app. Once connected, try a Round 2 watchface.
4. Separately, allow Pebble **Notification access** in Android settings.
   Lock the phone and have someone send a text.

This is a test for [the connection report](https://github.com/aquarat/unapebble/issues/3).
Please say which of the two tests worked, and include the phone and Pebble
app versions. Keep using the [UNA installation steps](install.md) for firmware.

## Weather

The clock and the forecast come from the phone separately. Check the date
and time on the watch first. If they're wrong, reconnect the phone. If
they're right, follow the steps for the app you use:

- **Gadgetbridge:** in the watch's **App Manager > Apps**, select
  **Weather (System)** and **Activate System Weather app**. This enables
  Weather but doesn't supply a forecast. Set up a
  [weather provider](https://gadgetbridge.org/basics/integrations/weather/).
  For example, add a city in Breezy Weather, then open **Settings >
  External modules > Send Gadgetbridge data** and enable Gadgetbridge.
- **Pebble app:** add a city in the phone app's Weather settings.

Refresh the forecast on the phone while connected, then reopen Weather
on the watch. If it still doesn't work, please include the exact message
or a photo in [the Weather report](https://github.com/aquarat/unapebble/issues/4).

## Troubleshooting

- **The watch is not found.** It advertises its name only while it is
  pairable, that is without a paired phone; paired, it advertises without
  it, for its phone to reconnect. Forget the old phone on the watch
  (*Settings > Bluetooth*). For development, `bt pairable SECONDS` on the
  console makes it pairable for a while, the bond kept.
- **A watch paired before 28 November 2026 is not found, or does not
  connect.** Earlier builds read the module's address wrongly: the watch was
  `C1:CE:E6:EC:45:CE` and is now `CD:CE:E6:EC:45:CE` (decision
  261128-100132-02; the last two bytes are this watch's, yours differ). Delete
  the old device in Gadgetbridge (*⋮ > Delete Device*) and in Android's
  Bluetooth settings, and pair again.
- **Pairing fails at once.** The watch keeps the bond of the last phone;
  delete the watch on the phone's side too before pairing again.
- **No notifications.** Gadgetbridge needs *Notification access* (Android's
  *Settings > Notifications > Device & app notifications*), and forwards
  nothing while the screen is on unless asked (above).
- **Gadgetbridge does not reconnect after Bluetooth was turned off and on.**
  Open Gadgetbridge, or accept its offer to pair the watch as a companion
  device, which lets it reconnect in the background.

The screenshots of the watch on this page were taken with Gadgetbridge or,
for the pairing prompt, which shows before Gadgetbridge is connected, read
from the watch's framebuffer over the tether (`tools/una/ble/watchshot.py`).
The phone's name on it is blanked out.
