# Maps and routes from a browser app, over Web Bluetooth and WebUSB

- Status: Accepted
- Date: 2026-11-30 14:30 UTC
- Decided by: maintainer (OpenStreetMap maps in the Sport apps, loaded from a browser app; Web
  Bluetooth as the link, then WebUSB beside it; the app at `https://unapebble.aquarat.co.uk`);
  agent (how, in the records that follow)

## Context
The Run, Walk and Bike apps record a track but show none, and there is no way to follow a planned
route (decision 261128-092921-01). Phones get maps from their own apps; the watch has no phone app
of its own, and Gadgetbridge speaks the Pebble protocol only. A browser is on every phone and
computer, can fetch OpenStreetMap vector tiles and talk to the watch over Web Bluetooth (Chrome on
Android and desktop) and WebUSB (Chrome and Edge on desktop, Android Chrome with an OTG cable).

## Decision
- A breadcrumb screen in the Sport apps first, then a planned route under it, then an
  OpenStreetMap map under both (261130-143000-03 to -05).
- A static TypeScript web app, `tools/una/maploader`, picks an area, fetches OpenFreeMap's vector
  tiles (OpenMapTiles schema), converts them to the watch's format in the browser, takes a GPX
  route, and sends both to the watch over Web Bluetooth or WebUSB; it also saves the files.
- One transfer protocol over both links and, for development, the console (261130-143000-06).
- Hosted as a Cloudflare Workers Static Assets site at `https://unapebble.aquarat.co.uk`
  (261130-143000-09).

## Consequences
The watch gains a GATT service, a USB vendor interface and a "Maps" app to allow transfers. Map
data is ODbL: every screen that shows it credits OpenStreetMap's contributors, and OpenMapTiles
and OpenFreeMap are credited where their terms ask.
