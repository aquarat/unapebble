# UNA Watch: maps and routes

The Run, Walk and Bike apps have a map screen: the track so far, a planned
route with the distance to go and an alert when off it, and an OpenStreetMap
map underneath, all on the watch, with no phone needed once loaded. The map
and the route are loaded from a web page, the **UNA Watch map loader**, over
Bluetooth or USB. The file formats and the protocol are in
{doc}`maps-format`; the decisions from 261130-143000-01.

```{thumbnail} images/maps-city.webp
:title: Zurich at 4 m a pixel: the route, the track so far, the distance to go. (QEMU, with the GNSS simulator's loop; the emulator shows miles.)
```

## The map screen

During a workout, **Up** and **Down** go through the data screens and the
map, the last of them as it comes (5/5 on Run); the menu's **Data screens**
moves it or switches it off ({doc}`workouts`). The map is north up and
centred on you:

- your track so far, in the sport's colour, a dot where you are;
- the route, in magenta, with the distance to go along it at the top;
- the map: water, woods and parks, roads from paths and tracks to
  motorways, railways, towns and villages, and buildings close up if the map
  has them;
- a scale bar, and the map's credits at the bottom.

To zoom, **hold Up** for the menu and select **Zoom the map**: the map
shows, the top says **ZOOM** and the scale, and **Up** zooms in and **Down**
out, through 1, 2, 4, 8, 16, 32 or 64 m a pixel, until **Back**. The scale
is kept for the next workout of the sport; 4 m a pixel at first. From 16 m a
pixel the overview is drawn, with the main roads only. Select pauses there as
on every screen; Back closes a lap once the zoom is done.

```{thumbnail} images/workout-menu-active.webp
:title: Zoom the map, in the menu during a workout.
```

```{thumbnail} images/maps-zoom.webp
:title: Zooming (the track alone, QEMU; the emulator shows miles).
```

```{thumbnail} images/maps-overview.webp
:title: Zoomed out to 8 m a pixel, the whole loop in view.
```

```{thumbnail} images/maps-breadcrumb.webp
:title: The track alone, without a map or a route.
```

Without a map or a route the screen shows the track alone. The track is kept
in a fixed amount of memory: on a long workout it is drawn a little
simplified, within about 25 m after 100 km. A workout resumed after a restart
gets its track back from what was recorded.

### Following a route

With a route loaded, the top of the map says how far there is to go along it.
More than 50 m from the route for 5 seconds, the watch buzzes three times and
says **OFF COURSE** and how far; back within 25 m for 3 seconds, it buzzes
once. A shortcut is picked up once you are back near the route.

The menu (hold Up) has **Route shown** or **Route hidden**, to set the route
aside without deleting it (no line, no distance to go, no alerts), and
**Clear the route**, which deletes it from the watch after a second Select.

```{thumbnail} images/maps-off-course.webp
:title: Off course.
```

## Loading a map and a route

1. On the watch, open **Maps** in the launcher, then **Load maps**. The
   watch waits for the browser, over Bluetooth and USB, while this screen is
   open, and only then: nobody can send it anything otherwise. The screen
   closes itself after 10 minutes without a transfer; Back leaves it and
   cancels a transfer.
2. On a phone or a computer, open the map loader in Chrome or Edge:
   <https://unapebble.aquarat.co.uk>.
3. Move the map to the area you want and **Use this view**, or **Draw area**.
   The page shows the number of tiles and the size the map will take. Name
   it. Buildings are off by default: they double the size of a city.
4. Optionally, add a route from a GPX file (a track or a route from Strava,
   Komoot, Garmin Connect, gpx.studio...).
5. **Download tiles and build**: the page fetches the area's tiles from
   [OpenFreeMap](https://openfreemap.org) and converts them, in the browser.
6. **Connect over Bluetooth** or **Connect over USB** and pick the watch, then
   **Send map** and **Send route**. The watch shows the progress; the page
   too, with the speed. A transfer cut short carries on where it stopped when
   sent again. **Cancel** stops it, the watch's old map kept.

**Download .umap** and **Download .urte** save the files instead, for a
look or for later.

### Bluetooth

Chrome on Android, with the watch paired to that phone, as for Gadgetbridge
({doc}`phone`): the page's chooser lists the watch while the Load maps screen
is open. The transfer goes over the same encrypted connection Gadgetbridge
uses, which stays connected. The watch takes maps over Bluetooth only from a
device it is paired with.

Desktop Chrome works too: while the Load maps screen is open the watch is
pairable, and Chrome pairs when it first connects, the code confirmed on the
watch as for a phone; the phone stays paired. USB needs no pairing.

### USB

Chrome or Edge on a computer, with the watch plugged in: the watch appears
as **UNA Watch** in the page's chooser. Windows needs no driver; on Linux,
Chrome needs access to the device, which a udev rule gives:

```text
# /etc/udev/rules.d/70-una-watch.rules
SUBSYSTEM=="usb", ATTR{idVendor}=="1209", ATTR{idProduct}=="0002", TAG+="uaccess"
```

Android Chrome has WebUSB too, with a USB-C OTG cable or adapter.

### How long it takes

Over USB a few seconds. Over Bluetooth an estimated 20 to 40 kB/s, so a
city's 3 MB in 1.5 to 2.5 minutes (not measured on the watch yet).

### Storage

The map takes up to 4 MB of the watch's 16 MB filesystem, which it shares
with the workouts; the route at most 16 KB. A new map replaces the old one
only once it has arrived whole and checked out, so a failed transfer leaves
the old one; while it arrives both are stored. **Maps** in the launcher shows
what is stored and how much room there is, and deletes the map or the route.

```{thumbnail} images/maps-app.webp
:title: The Maps app.
```

```{thumbnail} images/maps-app-map.webp
:title: The map stored.
```

### Sizes

Zurich and its surroundings, 30 × 28 km (8.35° to 8.75° E, 47.25° to 47.50° N),
from 348 tiles (about 18 MB of OpenFreeMap tiles, fetched in 6 s):

| | Size | Zoom 14 | Zoom 12 | Largest tile |
| --- | --- | --- | --- | --- |
| Without buildings | 2.8 MB | 323 tiles, 2.61 MB | 25 tiles, 200 KB | 33 KB |
| With buildings | 5.4 MB | 5.16 MB | 200 KB | 76 KB |

Paths take the most (0.9 MB), then parks and grass, service roads, tracks,
minor roads, woods and streams. A map with buildings is larger than the
4 MB the watch takes for a city of this size: pick a smaller area for them.

## Credits

The maps are made from [OpenStreetMap](https://www.openstreetmap.org/copyright)
data, © OpenStreetMap contributors, available under the Open Database
License, through [OpenMapTiles](https://openmaptiles.org) vector tiles
(© OpenMapTiles) served by [OpenFreeMap](https://openfreemap.org). The watch
credits them on the map screen; the loader does on its page.
