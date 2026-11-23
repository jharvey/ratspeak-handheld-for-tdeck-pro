# Offline map tiles for the T-Deck Pro

The map screen (**M → Map**, or **L** on any list screen) draws 256×256 Web-Mercator tiles from the
SD card. The e-ink panel is 1-bit, so tiles are converted on the PC to a raw 1-bit format;
the device needs no image decoder.

```
<SD card>/ratdeckpro/maps/<z>/<x>/<y>.rmt
```

Each `.rmt` file is `RMT1`, then width and height as uint16 little-endian (256, 256), then
8192 bytes: row-major, most significant bit first, bit 1 = black. About 8 KB per tile.

## Pack files (compressed; preferred)

Loose tiles waste space (each takes a whole 8 KB cluster, 32 KB on a stock card) and copy
slowly (one FAT write per tile). `make_packs.py` codes the tiles into one file per 64×64
tiles of a zoom level:

```
<SD card>/ratdeckpro/maps/packs/<z>/<bx>_<by>.rmp        bx = x >> 6, by = y >> 6
python make_packs.py --out M:/ratspeak-maps/packed  M:/ratspeak-maps/mapsd  M:/ratspeak-maps/world
```

Sources are folders of loose tiles, the preferred first (detailed maps before the world
base map). Re-running rebuilds only packs older than their tiles (`--all` rebuilds all).

The default coder (`rmcodec.py`, pack type RMP2) is made for 1-bit line art: each pixel is
coded with an adaptive binary range coder whose probability depends on the 10 pixels above
and to the left, starting from a table trained on that pack. A USGS topo tile (8 KB raw)
becomes ~1.2 KB, half of what deflate gets (~2.3 KB), so a card holds ~6.5× the map it holds
as raw tiles. Coding is slow (~0.4 s per tile per CPU; all CPUs are used); the unit decodes
a tile in a few ms and keeps 160 decoded tiles in PSRAM. `--codec deflate` makes RMP1
packs instead (decoded by the ESP32-S3's ROM inflater). Where a pack has no tile the unit
still reads the loose `.rmt`, so packs and loose tiles can share a card. Cluster size no
longer matters much: the only waste is the end of each pack file.

Copy packs to a unit over USB with `../sdcard/push_files.py`:

```
python ../sdcard/push_files.py --port COM5 --root M:/ratspeak-maps/packed/ratdeckpro maps/packs/9 maps/packs/10
```

Format: `RMP2` (or `RMP1`), u8 z, u8 6, u16 0, u32 bx, u32 by; RMP2 then has 1024 × u16
starting probabilities; then 4096 × (u32 offset, u32 length) indexed by
`(y & 63) * 64 + (x & 63)` (length 0 = no tile), then the tiles: coded, or the 8192 bitmap
bytes as they are when the length is 8192.

## Make tiles

```
pip install pillow          # only for real map images; --test needs nothing
python make_tiles.py --mbtiles city.mbtiles --center 43.6532,-79.3832 --radius-km 5 --zoom 12-16 --out sdcard
```

Copy `sdcard/ratdeckpro` to the root of a FAT32 microSD card, or send it over USB with
the card left in the unit (no card reader; the unit must be unlocked):

```
pip install pyserial
python push_tiles.py --port COM9 --src sdcard            # resumes; lowest zoom first
python push_tiles.py --port COM9 --src sdcard --zoom 13  # just one level
```

Card to card, both units on USB, nothing kept on the PC (about 4-5 tiles/s):

```
python copy_tiles.py --from COM9 --to COM6 --zoom 13
```

About 7 tiles/s (a 6,000-tile set takes 15 min).

**Card format.** Stock 32 GB cards come FAT32 with 32 KB clusters: every 8 KB tile then
takes 32 KB. `push_tiles.py` / `copy_tiles.py` send tiles without their 8-byte header
(exactly 8192 bytes; firmware from 2026-11-12 reads both), and the console command
`sdformat 8192 ERASE-ALL` reformats the card in the unit with 8 KB clusters (one tile =
one cluster; ~3.5 million tiles on a 29.5 GB card). It erases the card and restarts the
unit; back up anything else first (`sdls`, `sdget`). `sdinfo` shows the cluster size. Progress is kept per unit in
`sdcard/pushed_<dest>.txt`; it stops when the card has less than 200 MB free. On a
32 KB-cluster FAT32 card each 8 KB tile takes 32 KB. Console `sdls /ratdeckpro/maps`
lists what is on the card.

| Option | Meaning |
|---|---|
| `--mbtiles FILE` | Raster MBTiles (PNG/JPEG), e.g. exported from QGIS or MOBAC |
| `--url TEMPLATE` | `https://…/{z}/{x}/{y}.png` from a server whose terms allow bulk/offline use; needs `--user-agent`; `--delay` seconds between requests (default 1) |
| `--test` | Synthetic grid tiles labelled z/x/y, to try the screen without map data |
| `--bbox` / `--center` + `--radius-km` | Area |
| `--zoom 12-16` | Zoom range (inclusive) |
| `--threshold N` | Plain black/white at grey level N instead of dithering (cleaner for line maps) |
| `--invert` | Swap black and white |
| `--max-tiles` | Safety cap (default 5000 ≈ 40 MB) |

| `--home LAT,LON,ZOOM` | Start view when the device has no GPS fix or saved position (`maps/home.txt`). Without it the first run writes its area's centre at its lowest zoom; later runs keep it. `--home-only` writes just that file |

Note: write a negative bbox as `--bbox=-90.3,34.98,-81.6,36.68` (with `=`), or the
argument parser reads it as an option.

### Canada (NRCan, Open Government Licence - Canada)

USGS topo stops at the border. Natural Resources Canada's Canada Base Map - Transportation
(roads first) is free to reuse with credit ("Contains information licensed under the Open
Government Licence - Canada"). Roads and labels are two layers; `--overlay-url` draws the
labels on top, and `--threshold 200` keeps its light-grey roads:

```
set N=https://maps-cartes.services.geo.ca/server2_serveur2/rest/services/BaseMaps
python make_tiles.py --url %N%/CBMT_CBCT_GEOM_3857/MapServer/tile/{z}/{y}/{x} --overlay-url %N%/CBMT_TXT_3857/MapServer/tile/{z}/{y}/{x} --threshold 200 --user-agent RatSpeak-maptiles/1.0 --delay 0.2 --bbox=-83.5,41.7,-59.5,50.5 --zoom 9-12 --out sdcard
```

### World overview (Natural Earth, rendered here)

`render_world.py` draws zoom 0-7 itself from Natural Earth GeoJSON (public domain:
coastlines, lakes, country borders 2 px, state / province borders dotted, names with a
white halo, big cities). 21,845 tiles (175 MB; ~700 MB on a 32 KB-cluster card).

```
python render_world.py --ne <folder with the ne_*.geojson files> --zoom 0-7 --out world --home 29.42,-98.49,9
python push_tiles.py --port COM9 --src world
```

### Example: one state + the lower 48 (USGS topo, public domain)

USGS National Map basemaps are U.S. public domain (credit: U.S. Geological Survey).
Plain black/white at 150 reads better on e-ink than dithering:

```
set U=https://basemap.nationalmap.gov/arcgis/rest/services/USGSTopo/MapServer/tile/{z}/{y}/{x}
python make_tiles.py --url %U% --user-agent RatSpeak-maptiles/1.0 --delay 0.2 --threshold 150 --bbox=-125,24.4,-66.9,49.4 --zoom 3-8 --out sdcard
python make_tiles.py --url %U% --user-agent RatSpeak-maptiles/1.0 --delay 0.2 --threshold 150 --bbox=-90.3,34.98,-81.6,36.68 --zoom 9-12 --max-tiles 6000 --out sdcard
python make_tiles.py --test --home=35.8,-86.4,6 --home-only --center 35.8,-86.4 --out sdcard
```

About 1,400 + 4,800 tiles (50 MB). one state at zoom 13 adds 14,000 tiles (115 MB); for street
detail, add a small `--center <town> --radius-km 15 --zoom 13-15` area instead.

The public OpenStreetMap tile server (`tile.openstreetmap.org`) forbids bulk downloading,
so the tool refuses it. Use an MBTiles export, your own tile server, or a provider whose
terms allow offline use.

Rough sizes: a 5 km radius at zoom 12–16 is about 1,200 tiles (10 MB); zoom 17 roughly
quadruples the last level.

## On the device

| Key | Action |
|---|---|
| M → Map, or L | Open the map (centred on the GPS fix, else the saved position, else the card's `home.txt`; zooms out to the deepest level with a tile there) |
| W A S D | Pan half a screen |
| Z / X | Zoom in / out |
| C or Enter | Back to your position (follow mode) |
| Shift (^) | Close |

The header shows zoom, centre and the scale-bar length; `*` means the view is not
following your position. Missing tiles show a dotted grid. Console: `map`,
`map <lat> <lon> [zoom]`, `map close`.

## Radio coverage overlay (`rf_coverage.py`)

Where a site (a repeater, a base camp radio) has line of sight, from the USGS 1 arc-second
elevation on the NAS (`M:atspeak-maps\dem`). Writes dot-pattern tiles to
`<out>/maps/coverage/<z>/<x>/<y>.rmt`; copy `maps/coverage` into `ratdeckpro/maps/` on the SD
card and turn on Atlas **O**, row 7. Line of sight with 4/3 earth curvature only (no
Longley-Rice, Fresnel zone or foliage).

```
MAPROOT=/mnt/maps/ratspeak-maps ~/mapvenv/bin/python3 rf_coverage.py     --site 35.28330,-86.37000 --height 10 --radius 8 --zooms 11-14 --out /mnt/maps/ratspeak-video/cov_tn
```

(Needs numpy and tifffile: on VM100 the map venv has both.) Example: 8 km around Cave Spring
Hollow, antenna 10 m up: 12 % of the circle covered, 33 tiles at zoom 11-14.

