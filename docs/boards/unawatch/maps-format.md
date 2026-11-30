# UNA Watch: map, route and orbit files, and their transfer

The files the Sport apps draw their map and planned route from, the orbit
predictions that speed up the GNSS receiver's first fix, and the
protocol that loads them from a browser over Bluetooth, USB or, for
development, the console. `include/pbl/services/maps.h` has the same
definitions for the firmware; `tools/una/maploader` writes the files and
speaks the protocol. Everything is little-endian. {doc}`maps` is the user's
guide.

## Coordinates

Positions are Web Mercator, as OpenStreetMap's tiles: the world is a square
of 2^28 units a side, x from 180° W eastwards and y from 85.0511° N
southwards:

```text
x = (lon + 180) / 360 * 2^28
y = (1 - ln(tan(lat) + 1 / cos(lat)) / pi) / 2 * 2^28
```

A tile of zoom `z` is 2^(28 - z) units a side, numbered as in the slippy map
scheme (`x / 2^(28 - z)`, `y / 2^(28 - z)`). Inside a tile of a level with
`extent_bits` e, a coordinate (px, py) is the world position
`(tile_x << (28 - z)) + (px << (28 - z - e))`, likewise for y. Coordinates
may lie a little outside [0, 2^e) for lines, which run on past the tile's
edge so that their joins do not show.

## Map file (UMAP)

A header, a level table, one tile index per level, then the tiles.

### Header (64 bytes)

| Offset | Type | Field |
| --- | --- | --- |
| 0 | char[4] | `UMAP` |
| 4 | u16 | version, 1 |
| 6 | u16 | header size, 64 |
| 8 | u32 | file size |
| 12 | u32 | CRC-32/ISO-HDLC (zlib's `crc32`) of bytes 16 to the end |
| 16 | u8 | number of levels, 1 to 4 |
| 17 | u8 | flags: bit 0, features carry names |
| 18 | u16 | 0 |
| 20 | i32 × 4 | bounding box: min lat, min lon, max lat, max lon, in 1e-7 degrees |
| 36 | u32 | created, Unix time |
| 40 | char[24] | name, UTF-8, NUL padded |

### Level table (16 bytes a level, after the header)

Most detailed level first.

| Offset | Type | Field |
| --- | --- | --- |
| 0 | u8 | zoom `z` |
| 1 | u8 | `extent_bits`: 2^e coordinates per tile side |
| 2 | u16 | 0 |
| 4 | u16 | x0, the first tile column |
| 6 | u16 | y0, the first tile row |
| 8 | u16 | columns |
| 10 | u16 | rows |
| 12 | u32 | offset of the level's index from the start of the file |

The index is `columns × rows + 1` u32 offsets from the start of the file:
tile (c, r) is index entry `i = r × columns + c` and takes the bytes
`[off[i], off[i + 1])`; an empty tile has two equal offsets.

The loader writes two levels: zoom 14 with `extent_bits` 10 (about 1.6 m a
unit at 47° N), for scales up to 8 m a pixel, and zoom 12 with
`extent_bits` 10, an overview with the main roads, water, woods and towns,
for the scales above.

### Tile

```text
tile     := varint polygon_bytes, varint line_bytes,
            polygons (polygon_bytes), lines (line_bytes), points (the rest)
section  := varint count, feature × count
feature  := u8 head, geometry, [name]
head     := class (bits 0-4) | geometry (bits 5-6: 0 point, 1 line, 2 polygon)
            | has name (bit 7)
point    := dx, dy
line     := varint n (≥ 2), (dx, dy) × n
polygon  := varint rings, ring × rings
ring     := varint n (≥ 3), (dx, dy) × n     first ring outer, others holes;
                                             closed implicitly
name     := varint length (≤ 63), UTF-8 bytes
```

`varint` is LEB128, unsigned; `dx` and `dy` are LEB128 of the zigzag
encoding (`(v << 1) ^ (v >> 31)`) of the step from a cursor, which starts at
(0, 0) at the start of each section and moves to every point read, across
features. A renderer that wants only lines skips the polygons with
`polygon_bytes`. Polygons are clipped to the tile's square; lines are
clipped to it widened by 1/32 of a side.

Features come in the order they are drawn: by class, ascending, within each
section. The watch draws polygons of every tile in view, then lines, then
points, so that no tile's areas cover another's roads.

### Classes

| Class | Value | Geometry | From OpenMapTiles |
| --- | --- | --- | --- |
| Water | 1 | polygon | `water` (all classes) |
| Wood | 2 | polygon | `landcover` class `wood`, `park` classes containing `forest` |
| Green | 3 | polygon | `landcover` class `grass` (subclasses park, garden, grass, meadow, recreation_ground…), `park` class `park` (not nature reserves or protected areas, which cover lakes and woods), `landuse` class `cemetery`, `pitch`, `playground` |
| Ice | 4 | polygon | `landcover` class `ice` |
| Building | 5 | polygon | `building` (optional) |
| Waterway | 8 | line | `waterway` class `river`, `canal`, `stream` (not `ditch`, `drain`); not `brunnel=tunnel` |
| Rail | 9 | line | `transportation` class `rail` (not `service` subclasses), `transit` |
| Path | 10 | line | `transportation` class `path` (footway, cycleway, path, steps, bridleway, pedestrian) |
| Track | 11 | line | class `track` |
| Service | 12 | line | class `service` |
| Minor | 13 | line | class `minor` |
| Tertiary | 14 | line | class `tertiary` |
| Secondary | 15 | line | class `secondary` |
| Primary | 16 | line | class `primary` |
| Trunk | 17 | line | class `trunk` |
| Motorway | 18 | line | class `motorway` |
| Ferry | 19 | line | class `ferry` |
| City | 24 | point | `place` class `city`, `town` |
| Village | 25 | point | `place` class `village` |
| Suburb | 26 | point | `place` class `suburb`, `quarter`, `neighbourhood`, `hamlet` |
| Peak | 27 | point | `mountain_peak` |

Classes not listed are left out; `_link` roads take their road's class.
Points carry names (`name:latin`, else `name`); other features do not in
this version.

## Route file (URTE)

| Offset | Type | Field |
| --- | --- | --- |
| 0 | char[4] | `URTE` |
| 4 | u16 | version, 1 |
| 6 | u16 | header size, 48 |
| 8 | u32 | file size |
| 12 | u32 | CRC-32/ISO-HDLC of bytes 16 to the end |
| 16 | u32 | number of points, 2 to 2048 |
| 20 | u32 | length along the points, decimetres |
| 24 | char[24] | name, UTF-8, NUL padded |
| 48 | (i32, i32) × n | latitude, longitude, 1e-7 degrees |

The loader simplifies a GPX track or route (Douglas-Peucker, from 2 m, more
until it fits) to at most 2048 points.

## Orbit file (UEPO)

Airoha's EPO records for the AG3335 receiver (decision 261130-173626-01), as
the receiver takes them with PAIR471, after a header. A record is 72 bytes: the
GPS hour its six hours start at (u24, hours since 1980-01-06, GPS time), the
satellite (1 to 32 GPS, 33 to 39 QZSS, 65 to 88 GLONASS, 101 to 136 Galileo, 190
to 198 and 201 to 254 BeiDou, 0 for none), then the prediction. The records of a
set, one a satellite, come together; sets follow each other six hours apart.

| Offset | Type | Field |
| --- | --- | --- |
| 0 | char[4] | `UEPO` |
| 4 | u16 | version, 1 |
| 6 | u16 | header size, 64 |
| 8 | u32 | file size: 64 + sets × records a set × 72 |
| 12 | u32 | CRC-32/ISO-HDLC of bytes 16 to the end |
| 16 | u32 | the first set's GPS hour, a multiple of 6 |
| 20 | u16 | sets, at least 1 |
| 22 | u16 | records a set, 1 to 128 |
| 24 | u8 | constellations: bit 0 GPS, 1 GLONASS, 2 Galileo, 3 BeiDou, 4 QZSS |
| 25 | u8 | flags, 0 |
| 26 | u16 | 0 |
| 28 | u32 | when the source published the predictions, Unix time, 0 if unknown |
| 32 | u8[8] | 0 |
| 40 | char[24] | name, UTF-8, NUL padded |
| 64 | u8[72] × n | the records |

At most 225,856 bytes (14 days of GPS and GLONASS). The loader takes the days
asked for, from the set holding the present, out of MediaTek's GPS file
(`EPO.DAT`, 30 days, sets of 32): 7 days are 64,576 bytes. When the receiver
asks for a constellation's orbits for a time, the watch gives the records of
that constellation in the set holding it whose own hour is the set's.
Galileo and BeiDou would need the header record Airoha's files have before
their sets, which this version does not carry.

## Transfer protocol

A conversation of frames between the host (the browser) and the watch:

```text
frame := u16 length (of type and payload), u8 type, payload
```

| Type | Name | Direction | Payload |
| --- | --- | --- | --- |
| 0x01 | HELLO | host → watch | u8 protocol version, 1 |
| 0x02 | BEGIN | host → watch | u8 kind (1 map, 2 route, 3 orbits), u8 0, u32 size, u32 CRC-32 of the whole file |
| 0x03 | DATA | host → watch | u32 offset, bytes |
| 0x04 | END | host → watch | none |
| 0x05 | CANCEL | host → watch | none |
| 0x06 | DELETE | host → watch | u8 kind |
| 0x81 | INFO | watch → host | u8 version, u8 flags (bit 0: transfers allowed now), u16 most DATA bytes a frame, u16 window, u16 0, u32 largest map, u32 bytes free for a file, u32 map size, u32 map CRC, u32 route size, u32 route CRC, then u32 orbit file size, u32 its CRC, u32 the Unix time it holds until (sizes and time 0 for none; a firmware without orbit files sends the first 32 bytes only) |
| 0x82 | READY | watch → host | u8 status, u32 offset to send from |
| 0x83 | ACK | watch → host | u32 offset: everything before it is stored |
| 0x84 | DONE | watch → host | u8 status |
| 0x85 | ERROR | watch → host | u8 status, u32 offset the watch expects |

Statuses: 0 ok, 1 busy, 2 no space, 3 invalid, 4 CRC mismatch, 5 not
allowed, 6 I/O error, 7 no transfer, 8 wrong offset, 9 larger than the
watch takes, 10 not a file of a kind and version the watch reads.

1. The host sends HELLO; the watch answers INFO. Transfers are allowed only
   while the watch shows its **Load maps** screen, and over Bluetooth only on
   an encrypted link with a bonded device.
2. BEGIN; the watch answers READY. If the watch holds the beginning of the
   same file (kind, size and CRC) from an interrupted transfer, the offset
   says where to carry on; otherwise it is 0. A status other than 0 refuses.
3. DATA in order from that offset, each at most the INFO's DATA size, with
   no more than `window` bytes past the last ACK. The watch sends ACK as it
   stores the data, at least every half window, and ERROR with status 8 and
   the offset it expects for a frame out of order, which the host sends
   again from there.
4. END once every byte is ACKed: the watch reads the file back, checks its
   CRC and its header, makes it the current map or route at once (the old one
   stays readable to whoever has it open), and answers DONE. CANCEL drops the
   transfer and its data at any point; DONE answers it.
5. DELETE removes the stored map, route or orbit file; DONE answers it.

A file the watch has no room for while keeping the current one is refused
with status 2. A map larger than its limit (INFO) is refused with status 9.

### Over Bluetooth

A primary service `1d6a0001-8f2b-4c49-a1b5-6f6e6d617073` with:

- `1d6a0002-8f2b-4c49-a1b5-6f6e6d617073`, control: write with response and
  notify (also readable, as 35 zero bytes: a value the chip keeps room for,
  sized to INFO, saves its scarce attribute memory). The host writes HELLO, BEGIN, END, CANCEL and DELETE here and
  subscribes to the watch's frames, one a notification.
- `1d6a0003-8f2b-4c49-a1b5-6f6e6d617073`, data: write without response, a
  DATA frame a write.

Both need an encrypted link; the watch also checks the peer is bonded. A
write is one frame, at most the ATT MTU less 3 bytes. While the **Load maps**
screen is open the watch advertises the service's UUID, connectable, so that
the browser's device chooser finds it, and asks for the shortest connection
interval while a transfer runs.

### Over USB

A vendor-class interface (class 0xff, subclass 0x4d, protocol 0x01) of the
watch's device, named "UNA Watch maps", with a bulk OUT and a bulk IN
endpoint carrying frames as a byte stream each way. The device has the
WebUSB platform capability, landing page `https://unapebble.aquarat.co.uk`,
and Microsoft OS 2.0 descriptors giving the interface the WinUSB device
interface GUID `{8b4f6c2a-1d6a-4e57-9a3c-6d6170730001}`, so Windows needs no
driver. The interface answers only while the **Load maps** screen is open.

### Over the console

For development: `maps rx BASE64` takes bytes of the frame stream (frames may
span lines; a line holds up to 762 bytes) and prints the watch's answers as
`maps tx BASE64` lines; `maps rx` alone prints answers queued since, such as a
late ACK. `maps allow on|off` stands in for the Load maps screen. The shell
drops input while a command runs: send a line, wait for the prompt.
`tools/una/maploader` has a command line client for it (`send --tcp`).
