<!-- SPDX-FileCopyrightText: 2026 The unapebble authors -->
<!-- SPDX-License-Identifier: Apache-2.0 -->

# Map loader

A static web page (and a command line) that makes offline maps and routes for
the UNA Watch running unapebble and loads them onto it. It is served at
<https://unapebble.aquarat.co.uk>.

- Pick an area on a map (MapLibre GL JS, OpenFreeMap's Liberty style), name
  it, optionally with buildings.
- It downloads the area's vector tiles (OpenMapTiles schema) from
  [OpenFreeMap](https://openfreemap.org) at zoom 14 and 12, converts them in
  the browser to the watch's map format (UMAP), and a GPX track or route to
  its route format (URTE).
- It sends them over Web Bluetooth or WebUSB, resuming after a dropped link.
- It sends satellite data for the watch's GNSS too: MediaTek's predicted GPS
  orbits (EPO), fetched through the site's Worker at `/epo/EPO.DAT`, the days
  chosen wrapped in the watch's orbit format (UEPO).

The formats and the protocol are in
[`docs/boards/unawatch/maps-format.md`](../../../docs/boards/unawatch/maps-format.md)
(and `include/pbl/services/maps.h`).

Map data © OpenStreetMap contributors, © OpenMapTiles; tiles by OpenFreeMap.

## Layout

| Path | What |
| --- | --- |
| `src/mvt.ts` | Mapbox Vector Tile decoder (hand-written protobuf) |
| `src/classes.ts` | the format's feature classes, mapped from OpenMapTiles |
| `src/geom.ts` | clipping (Sutherland-Hodgman, Liang-Barsky), Douglas-Peucker, quantising |
| `src/convert.ts` | vector tile → map tile; levels; the whole map |
| `src/umap.ts`, `src/route.ts` | map and route files, GPX |
| `src/epo.ts` | EPO files checked, the watch's orbit file (UEPO) |
| `src/worker/` | the site's Worker: `/epo/EPO.DAT`, fetched from MediaTek, checked and cached |
| `src/tiles.ts` | fetching tiles within OpenFreeMap's terms, caching |
| `src/protocol.ts` | the transfer protocol: frames and the client |
| `src/web/` | the page, Web Bluetooth and WebUSB transports |
| `src/node/` | the command line's disk cache and console transport |
| `src/cli.ts` | the command line |
| `src/fixtures.ts` | writes `tests/fixtures/maps` for the firmware's tests |
| `test/` | vitest tests, with a simulated watch |

## Build and test

Everything runs in the Node container (`node:24-bookworm`, pinned by digest in
`docker.sh`); nothing is installed on the host. From the repository root:

```sh
tools/una/maploader/docker.sh npm ci
tools/una/maploader/docker.sh npm run typecheck
tools/una/maploader/docker.sh npm test
tools/una/maploader/docker.sh npm run build      # dist/ (the site) and cli-dist/ (the command line)
tools/una/maploader/docker.sh npx wrangler deploy --dry-run
```

`npm run fixtures` regenerates `tests/fixtures/maps` (a test checks they are
current).

## Run the page locally

Web Bluetooth and WebUSB need a secure context: HTTPS, or `localhost`.

```sh
MAPLOADER_PORTS="-p 127.0.0.1:4173:4173" tools/una/maploader/docker.sh \
  npx vite preview --host 0.0.0.0 --port 4173
```

then open <http://localhost:4173> in Chrome or Edge. (`npm run dev` serves the
sources with reloading, the same way, on port 5173.)

### Using it

1. On the watch: **Maps** in the launcher, then **Load maps**. Keep that
   screen open; the watch takes maps only while it shows.
2. Draw an area (or use the view), build, then connect and send.

- **Bluetooth**: Chrome on Android with the watch bonded to that phone, or a
  desktop Chrome or Edge that is the watch's bonded device (the watch takes
  maps only over an encrypted link from its bonded device). Web Bluetooth does
  not tell the page the link's MTU: the loader uses the watch's DATA size from
  INFO, and 180 bytes if a write of that size fails.
- **USB**: desktop Chrome and Edge, and Chrome on Android with an OTG cable.
  Windows needs no driver (Microsoft OS 2.0 descriptors). Linux needs a udev
  rule giving the logged-in user the device, e.g.
  `/etc/udev/rules.d/70-una-watch.rules`:

  ```text
  SUBSYSTEM=="usb", ATTR{idVendor}=="1209", ATTR{idProduct}=="0002", TAG+="uaccess"
  ```

  then `sudo udevadm control --reload` and replug the watch.

## OpenFreeMap's terms

<https://openfreemap.org/tos/>: offline downloads only when the user starts
each one, at most 3,000 tiles and 50 MB a download, at most 4 requests at a
time, and a User-Agent naming the app. The loader:

- downloads only when the user presses Build (or runs `convert`);
- refuses areas over 3,000 tiles (both levels together) and stops at 50 MB;
- fetches 3 tiles at a time, retrying 429 and 5xx with exponential backoff
  (honouring `Retry-After`);
- caches tiles by their versioned URL (the browser's Cache API; a directory for
  the command line), so building the same area again fetches nothing;
- sends `User-Agent: unapebble-maploader/0.1 (+https://unapebble.aquarat.co.uk)`
  from the command line. **Browsers do not let a page set User-Agent**: the
  page's requests carry the browser's own, with `Origin` and `Referer` naming
  `https://unapebble.aquarat.co.uk`.

## Command line

After `npm run build` (or `npm run build:cli`):

```sh
D=tools/una/maploader/docker.sh
# A map, and a route from a GPX file; tiles cached on disk:
$D node cli-dist/cli.js convert --bbox 8.35,47.25,8.75,47.50 --name Zurich \
  -o ../../../build-maps/zurich.umap --cache ../../../build-maps/tilecache \
  [--buildings] [--gpx in.gpx -o-route out.urte]
$D node cli-dist/cli.js route --gpx in.gpx -o out.urte [--name NAME]
# An orbit file of 7 days from now, from a downloaded EPO.DAT:
$D node cli-dist/cli.js epo --epo EPO.DAT -o out.uepo [--days 7]
# Per-level tiles, bytes per class (approximate), largest tiles:
$D node cli-dist/cli.js stats ../../../build-maps/zurich.umap
# The canonical text dump (as in tests/fixtures/maps):
$D node cli-dist/cli.js dump FILE.umap|FILE.urte|FILE.uepo
# Over the watch's console on a raw TCP serial bridge (development):
$D node cli-dist/cli.js info   --tcp HOST:PORT
$D node cli-dist/cli.js send   --tcp HOST:PORT zurich.umap simloop.urte [--verbose]
$D node cli-dist/cli.js delete --tcp HOST:PORT map|route|epo
```

Paths are inside the container, relative to `tools/una/maploader`; the
repository is mounted at `/work`. The container reaches the network through
Docker's default bridge (for `convert`); for `--tcp` to a bridge on the host's
LAN that also works, and `localhost` needs `--network host` in `docker.sh`.

The console transport writes `maps rx <base64 of frames>` lines and reads
`maps tx <base64>` lines, ignoring other output. A shell line holds at most
`CONFIG_SHELL_CMD_BUFF_SIZE` bytes (128 by default: `--line-max`), so DATA
frames carry at most 80 bytes there; `--pace-ms` (20) spaces the lines out so
that the shell's receive buffer keeps up.

## Sizes (Zurich, 2026-11-30)

`convert --bbox 8.35,47.25,8.75,47.50`: 323 tiles at z14 and 25 at z12,
fetched in 5.5 s (18 MB), converted in about 1 s.

| | file | z14 tiles | z12 tiles | largest tile |
| --- | --- | --- | --- | --- |
| without buildings | 2.81 MB | 2.61 MB | 200 KB | 32.6 KB |
| with buildings | 5.36 MB | 5.16 MB | 200 KB | 75.8 KB |

Paths (0.89 MB), green (0.47 MB), service roads (0.36 MB) and tracks (0.32 MB)
are most of it; buildings add 2.9 MB. The page's size estimate (8 KB a z14
tile, 16 KB with buildings, 8 KB a z12 tile) comes from this city, so it is on
the high side for the countryside.

## Satellite data (`/epo/EPO.DAT`)

MediaTek publishes `https://epodownload.mediatek.com/EPO.DAT` (GPS, 30 days,
276,480 bytes, renewed daily) with `EPO.MD5`, without credentials and without
CORS headers, so the page cannot fetch it itself. The Worker
(`src/worker/`, `run_worker_first` for `/epo/*` in `wrangler.jsonc`) answers
`GET`/`HEAD /epo/EPO.DAT` and nothing else: it fetches that one URL and its MD5
file, checks the size (at most 512 KiB), the MD5 and the records, keeps it 6
hours in the edge cache (browsers 1 hour, the upstream's `Last-Modified` in
`X-EPO-Last-Modified`), and answers 502, uncached, if anything fails. Nothing
of the request reaches the upstream. `npx wrangler dev` serves it locally.
Decision 261130-173626-02 has the source and its terms.

## Deploy

`.forgejo/workflows/maploader.yml` runs the checks and `wrangler deploy
--dry-run` on every push and pull request touching this directory. On `main`
(push or manual run), when the repository variable `DEPLOY_ENABLED` is `true`,
it runs `wrangler deploy` with the secret `CLOUDFLARE_API_TOKEN` and the
variable `CLOUDFLARE_ACCOUNT_ID` (the account ID is not in `wrangler.jsonc`,
as the repository is public), then checks that
`https://unapebble.aquarat.co.uk/` serves the new `index.html`, resolving the
name through 1.1.1.1.

By hand: `CLOUDFLARE_API_TOKEN=... CLOUDFLARE_ACCOUNT_ID=... npx wrangler
deploy` from this directory after `npm run build`. The site is a Workers
project named `unapebble`, static assets and the `/epo/*` Worker, on the custom domain
`unapebble.aquarat.co.uk`; `public/_headers` sets its CSP, caching and
`no-transform` (which keeps Cloudflare from injecting its analytics script).
