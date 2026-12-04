#!/usr/bin/env python3
"""Map packs for archive.org, by continent, zoom and Maidenhead grid locator (owner, 2026-12-03).

    python3 ia_layout.py plan  --maproot /mnt/maps/ratspeak-maps --out plan_dir
    python3 ia_layout.py index --plan plan_dir                  (the place index files only)

One archive.org item per pack format and continent: ratspeak-maps-rmp3-north-america, ... In each,
files by zoom and by a latitude / longitude box, named z<zoom>_<south-west corner>_<size> (the
corner as SRTM / Copernicus name their tiles; owner, 2026-12-03):
  z03-09_world.tar                         zoom 3-9, the whole world (small; in every item)
  z10_N40W070_10x10.tar ... z14_N40W070_10x10.tar   zoom 10-14, one 10 x 10 degree box (40-50 N, 60-70 W)
  z15_N43W070_1x1.tar                      zoom 15, one 1 x 1 degree box (43-44 N, 69-70 W)
  README.txt                               this scheme, for people and other projects
  places.txt / boxes.json  which 1-degree boxes a state, province or country covers, and back
A position's file: round the latitude and longitude down (to 10 for zoom 10-14, to 1 for zoom 15).
Every tar holds ratdeckpro/packs3/<z>/<X>/<Y>.rmp: unpack it at the root of the SD card (the radio
reads packs by zoom / x / y; the boxes are only how they are bundled). A pack belongs to the box
of its centre, so every pack is in exactly one file: a picker that takes Maine, then New Hampshire,
or "100 miles around here", gets each box once.

Sources: built/card/ratdeckpro/packs3 (US, USGS) and built/world/ratdeckpro/packs3 (the world
set); where both have the same pack, the US one is used. Continents and places: Natural Earth
(public domain) in work/naturalearth. A field belongs to the continent most of its land is in.
Pure Python, no third-party packages. The plan (plan_dir/files.tsv: item, file, zoom, bytes, members)
is what the uploader reads.
"""
import argparse
import collections
import json
import math
import os
import sys

PACK = 16                                   # tiles per pack side (packs3)
FORMAT = "rmp3"                             # the packs' magic, lower case: part of every item name
CONT_SLUG = {"North America": "north-america", "South America": "south-america", "Europe": "europe",
             "Africa": "africa", "Asia": "asia", "Oceania": "oceania", "Antarctica": "antarctica",
             "Seven seas (open ocean)": None}


def pack_center(z, X, Y):
    span = min(PACK, 2 ** z)
    n = 2 ** z
    tx, ty = X * span + span / 2.0, Y * span + span / 2.0
    lon = tx / n * 360.0 - 180.0
    lat = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * ty / n))))
    return lon, lat


def field_of(lon, lat):
    lon = min(max(lon, -180), 179.999999)
    lat = min(max(lat, -90), 89.999999)
    return chr(65 + int((lon + 180) // 20)) + chr(65 + int((lat + 90) // 10))


def square_of(lon, lat):
    lon = min(max(lon, -180), 179.999999)
    lat = min(max(lat, -90), 89.999999)
    return field_of(lon, lat) + str(int(((lon + 180) % 20) // 2)) + str(int((lat + 90) % 10))


def latlon_name(lon0, lat0):
    """N43W070: the south-west corner of a box (latitude 2 digits, longitude 3)."""
    return "%s%02d%s%03d" % ("N" if lat0 >= 0 else "S", abs(lat0), "E" if lon0 >= 0 else "W", abs(lon0))


def box_name(lon, lat, size):
    """The box of a point: south-west corner rounded down to size degrees, as N43W070."""
    return latlon_name(int(math.floor(lon / size) * size), int(math.floor(lat / size) * size))


def field_name(f):        # Maidenhead field FN -> N40W080 (20 x 10 degrees)
    return latlon_name((ord(f[0]) - 65) * 20 - 180, (ord(f[1]) - 65) * 10 - 90)


def square_name(sq):      # Maidenhead square FN43 -> N43W070 (2 x 1 degrees)
    x0, y0, _, _ = square_box(sq)
    return latlon_name(x0, y0)


def square_box(sq):
    lon0 = (ord(sq[0]) - 65) * 20 - 180 + int(sq[2]) * 2
    lat0 = (ord(sq[1]) - 65) * 10 - 90 + int(sq[3])
    return lon0, lat0, lon0 + 2, lat0 + 1


# ---- polygons (GeoJSON Polygon / MultiPolygon), ray casting -----------------------------------
class Shape:
    def __init__(self, geom, props):
        self.props = props
        polys = geom["coordinates"] if geom["type"] == "MultiPolygon" else [geom["coordinates"]]
        self.polys = []
        xs, ys = [], []
        for p in polys:
            rings = [[(float(a), float(b)) for a, b in r[:]] for r in p]
            self.polys.append(rings)
            for a, b in rings[0]:
                xs.append(a); ys.append(b)
        self.box = (min(xs), min(ys), max(xs), max(ys)) if xs else (0, 0, 0, 0)

    @staticmethod
    def _in_ring(x, y, ring):
        inside = False
        j = len(ring) - 1
        for i in range(len(ring)):
            xi, yi = ring[i]; xj, yj = ring[j]
            if (yi > y) != (yj > y) and x < (xj - xi) * (y - yi) / (yj - yi) + xi:
                inside = not inside
            j = i
        return inside

    def contains(self, x, y):
        b = self.box
        if x < b[0] or x > b[2] or y < b[1] or y > b[3]:
            return False
        for rings in self.polys:
            if self._in_ring(x, y, rings[0]) and not any(self._in_ring(x, y, h) for h in rings[1:]):
                return True
        return False


def load_shapes(path):
    with open(path, encoding="utf-8") as f:
        g = json.load(f)
    return [Shape(ft["geometry"], ft["properties"]) for ft in g["features"] if ft.get("geometry")]


class Grid:
    """Point lookups against a list of shapes, bucketed by 10-degree cells."""
    def __init__(self, shapes):
        self.cells = collections.defaultdict(list)
        for s in shapes:
            b = s.box
            for cx in range(int(b[0] // 10), int(b[2] // 10) + 1):
                for cy in range(int(b[1] // 10), int(b[3] // 10) + 1):
                    self.cells[(cx, cy)].append(s)

    def at(self, x, y):
        return [s for s in self.cells.get((int(x // 10), int(y // 10)), ()) if s.contains(x, y)]


# ---- plan --------------------------------------------------------------------------------------
def scan(root):
    """{(z, X, Y): (path relative to the card root, bytes)} for one set."""
    out = {}
    base = os.path.join(root, "ratdeckpro", "packs3")
    if not os.path.isdir(base):
        return out
    for zn in os.listdir(base):
        if not zn.isdigit():
            continue
        z = int(zn)
        for xn in os.listdir(os.path.join(base, zn)):
            if not xn.isdigit():
                continue
            for e in os.scandir(os.path.join(base, zn, xn)):
                if e.name.endswith(".rmp") and e.name[:-4].isdigit():
                    out[(z, int(xn), int(e.name[:-4]))] = (root, e.stat().st_size)
    return out


def field_continents(countries):
    """Field -> continent, by land samples every 0.5 degrees."""
    grid = Grid(countries)
    out = {}
    for fx in range(18):
        for fy in range(18):
            votes = collections.Counter()
            lon0, lat0 = fx * 20 - 180, fy * 10 - 90
            for i in range(40):
                for j in range(20):
                    x, y = lon0 + 0.25 + i * 0.5, lat0 + 0.25 + j * 0.5
                    for s in grid.at(x, y):
                        votes[s.props.get("CONTINENT")] += 1
                        break
            if votes:
                c = votes.most_common(1)[0][0]
                if CONT_SLUG.get(c):
                    out[chr(65 + fx) + chr(65 + fy)] = CONT_SLUG[c]
    return out


def nearest_continent(field, fc):
    """An ocean field (no land): the continent of the nearest field that has one."""
    fx, fy = ord(field[0]) - 65, ord(field[1]) - 65
    best = None
    for f, c in fc.items():
        d = min(abs(ord(f[0]) - 65 - fx), 18 - abs(ord(f[0]) - 65 - fx)) + abs(ord(f[1]) - 65 - fy)
        if best is None or d < best[0]:
            best = (d, c)
    return best[1] if best else "north-america"


def cmd_plan(a):
    mr = a.maproot
    card = os.path.join(mr, "built", "card")
    world = os.path.join(mr, "built", "world")
    ne = os.path.join(mr, "work", "naturalearth")
    print("scanning packs ...", flush=True)
    packs = scan(world)
    nw = len(packs)
    us = scan(card)
    packs.update(us)                                   # the US one wins
    print("  world %d, us %d, merged %d" % (nw, len(us), len(packs)), flush=True)
    countries = load_shapes(os.path.join(ne, "ne_50m_admin_0_countries.geojson"))
    fc = field_continents(countries)
    print("  %d fields have a continent" % len(fc), flush=True)

    files = collections.defaultdict(lambda: [0, []])    # (item, file) -> [bytes, members]
    zoom_of = {}
    squares = collections.defaultdict(lambda: collections.defaultdict(str))   # sq -> z -> file
    conts = sorted(set(fc.values()))
    for (z, X, Y), (root, size) in packs.items():
        if z > a.maxzoom:
            continue                                   # (US zoom 16 is still being built)
        rel ="ratdeckpro/packs3/%d/%d/%d.rmp" % (z, X, Y)
        src = "us" if root == card else "world"
        if z <= 9:
            targets = [("ratspeak-maps-%s-%s" % (FORMAT, c), "z03-09_world.tar") for c in conts]
        else:
            lon, lat = pack_center(z, X, Y)
            f = field_of(lon, lat)
            c = fc.get(f) or nearest_continent(f, fc)
            item = "ratspeak-maps-%s-%s" % (FORMAT, c)
            lon = min(max(lon, -180), 179.999999)
            lat = min(max(lat, -89.999999), 89.999999)
            size = 1 if z >= 15 else 10
            name = "z%02d_%s_%dx%d.tar" % (z, box_name(lon, lat, size), size, size)
            if z >= 13:
                squares[box_name(lon, lat, 1)][z] = item + "/" + name
            targets = [(item, name)]
        for t in targets:
            files[t][0] += size
            files[t][1].append(src + ":" + rel)
            zoom_of[t] = z if z >= 10 else 3
    os.makedirs(a.out, exist_ok=True)
    with open(os.path.join(a.out, "files.tsv"), "w") as f:
        for (item, name) in sorted(files):
            b, mem = files[(item, name)]
            f.write("%s\t%s\t%d\t%d\t%s\n" % (item, name, zoom_of[(item, name)], b, " ".join(sorted(mem))))
    with open(os.path.join(a.out, "squares_files.json"), "w") as f:
        json.dump({s: dict(v) for s, v in squares.items()}, f, sort_keys=True)
    tot = collections.Counter()
    cnt = collections.Counter()
    for (item, name), (b, mem) in files.items():
        tot[item] += b; cnt[item] += 1
    for item in sorted(tot):
        print("%-32s %4d files %7.2f GB" % (item, cnt[item], tot[item] / 1e9))
    cmd_index(a, countries)


# ---- place index -------------------------------------------------------------------------------
def cmd_index(a, countries=None):
    mr = a.maproot
    ne = os.path.join(mr, "work", "naturalearth")
    plan = a.out
    sqf = json.load(open(os.path.join(plan, "squares_files.json")))     # 1-degree box -> {zoom: file}
    if countries is None:
        countries = load_shapes(os.path.join(ne, "ne_50m_admin_0_countries.geojson"))
    states = load_shapes(os.path.join(ne, "ne_50m_admin_1_states_provinces.geojson"))
    gc, gs = Grid(countries), Grid(states)
    places = collections.defaultdict(set)              # name -> squares
    sq_places = {}
    def box1(b):                                       # N43W070 -> (-70, 43, -69, 44)
        lat0 = int(b[1:3]) * (1 if b[0] == "N" else -1)
        lon0 = int(b[4:7]) * (1 if b[3] == "E" else -1)
        return lon0, lat0, lon0 + 1, lat0 + 1

    for sq in sorted(sqf):
        x0, y0, x1, y1 = box1(sq)
        names = set()
        for i in range(8):
            for j in range(8):
                x, y = x0 + (i + 0.5) * (x1 - x0) / 8, y0 + (j + 0.5) * (y1 - y0) / 8
                for s in gc.at(x, y):
                    names.add(s.props.get("NAME") or s.props.get("ADMIN"))
                for s in gs.at(x, y):
                    cc = s.props.get("iso_a2") or s.props.get("admin") or ""
                    names.add("%s (%s)" % (s.props.get("name"), cc))
        names.discard(None)
        sq_places[sq] = sorted(names)
        for n in names:
            places[n].add(sq)
    out = {"boxes": {b: {"south": box1(b)[1], "west": box1(b)[0],
                         "maidenhead": square_of(box1(b)[0] + 0.5, box1(b)[1] + 0.5),
                         "files": sqf[b], "places": sq_places[b]} for b in sqf},
           "places": {n: sorted(v) for n, v in sorted(places.items())}}
    with open(os.path.join(plan, "boxes.json"), "w") as f:
        json.dump(out, f, sort_keys=True, separators=(",", ":"))
    with open(os.path.join(plan, "places.txt"), "w") as f:
        f.write("# RatSpeak map packs: the 1 x 1 degree boxes each place covers, named by their south-west\n"
                "# corner: N43W070 = 43-44 N, 69-70 W. Files for that box:\n"
                "#   z15_N43W070_1x1.tar                       zoom 15, this box\n"
                "#   z10_N40W070_10x10.tar ... z14_N40W070_10x10.tar  zoom 10-14, the 10 x 10 degree box it is in\n"
                "#   (round the latitude and longitude down to 10: 40-50 N, 60-70 W)\n"
                "# A box on a border is listed under both places; it is one file, get it once.\n"
                "# Places: Natural Earth (public domain). boxes.json has the same (and the Maidenhead\n"
                "# square of each box), for programs.\n\n")
        for n, v in sorted(places.items()):
            f.write("%s: %s\n" % (n, " ".join(sorted(v))))
    print("index: %d squares, %d places" % (len(sqf), len(places)))


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("cmd", choices=["plan", "index"])
    ap.add_argument("--maproot", default="/mnt/maps/ratspeak-maps")
    ap.add_argument("--out", "--plan", dest="out", required=True)
    ap.add_argument("--maxzoom", type=int, default=15)
    a = ap.parse_args()
    if a.cmd == "plan":
        cmd_plan(a)
    else:
        cmd_index(a)


if __name__ == "__main__":
    sys.exit(main())
