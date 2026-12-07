#!/usr/bin/env python3
"""Make the world map built into the firmware (src/boards/tdeck_Pro/BuiltinWorld.inc): the whole
globe at zoom 1 to 6 as layered packs (RMP3, one layer "base", context-coded), for radios with no
card.

    python tools/maptiles/render_world.py --ne <natural earth folder> --zoom 1-6 --out <dir>
    python tools/maptiles/make_builtin_world.py <dir> [--zoom 6] [--region 7:72,-52,7.2,-170]

--region z:<north>,<east>,<south>,<west> adds one more level only for that box (sparse: just the
packs that touch it; elsewhere the map stays at the level below). Zoom 7 for North America,
Panama to 72 N: 1548 tiles in 9 packs, about 240 KB.

Natural Earth is public domain. Sizes with all levels up to zoom: 3 = 66 KB, 4 = 160 KB, 5 = 393 KB,
6 = 959 KB. The starting probabilities of a zoom level are shared by its packs (written once; the
reader in StandaloneApp.cpp, builtinMapRead, puts each pack together). Takes ~8 minutes.
"""
import argparse
import multiprocessing
import os
import struct
import sys

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import rmcodec  # noqa: E402

N = 16


def code(a):
    return rmcodec.encode(*a)


def tile_xy(lat, lon, z):
    import math
    n = 1 << z
    x = (lon + 180.0) / 360.0 * n
    y = (1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * n
    return min(n - 1, max(0, int(x))), min(n - 1, max(0, int(y)))


def level(folder, z, pool, box=None):
    """(prior, [(bx, by, index bytes)], blob): index offsets count from the start of the blob.
    box (north, east, south, west): only the tiles in it, only the packs that touch it."""
    tiles = {}
    xs, ys = range(1 << z), range(1 << z)
    if box:
        x0, y0 = tile_xy(box[0], box[3], z)
        x1, y1 = tile_xy(box[2], box[1], z)
        xs, ys = range(x0, x1 + 1), range(y0, y1 + 1)
    for x in xs:
        for y in ys:
            tiles[x, y] = open(os.path.join(folder, str(z), str(x), "%d.rmt" % y), "rb").read()[-8192:]
    distinct = sorted(set(tiles.values()))
    sample = distinct if len(distinct) < 200 else distinct[::len(distinct) // 200]
    probs = rmcodec.train(sample)
    coded = pool.map(code, [(t, probs) for t in distinct], chunksize=4)
    assert rmcodec.decode(coded[0], probs) == distinct[0]
    at, blob = {}, bytearray()
    for t, c in zip(distinct, coded):
        at[t] = (len(blob), len(c) | 0x80000000)
        blob += c
    packs = []
    side = max(1, (1 << z) // N)
    for by in range(side):
        for bx in range(side):
            if box and not any((bx * N + x, by * N + y) in tiles for x in range(N) for y in range(N)):
                continue
            idx = bytearray()
            for y in range(N):
                for x in range(N):
                    t = tiles.get((bx * N + x, by * N + y))
                    idx += struct.pack("<II", *(at[t] if t is not None else (0, 0)))
            packs.append((bx, by, bytes(idx)))
    return struct.pack("<%dH" % rmcodec.NCTX, *probs), packs, bytes(blob)


def array(f, name, d):
    f.write("const uint8_t %s[] = {\n" % name)
    for i in range(0, len(d), 64):
        f.write(",".join(str(b) for b in d[i:i + 64]) + ",\n")
    f.write("};\n")


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("src")
    ap.add_argument("--zoom", type=int, default=6, help="highest level")
    ap.add_argument("--region", help="one more level for a box only: z:north,east,south,west")
    a = ap.parse_args()
    extra = None
    if a.region:
        zs, b = a.region.split(":")
        extra = (int(zs), tuple(float(v) for v in b.split(",")))
        assert extra[0] == a.zoom + 1, "--region is the level right above --zoom"
    src = os.path.join(a.src, "ratdeckpro", "maps")
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    out = os.path.join(root, "src", "boards", "tdeck_Pro", "BuiltinWorld.inc")
    total = 0
    with multiprocessing.Pool(max(1, (os.cpu_count() or 3) - 2)) as pool, open(out, "w", newline="\n") as f:
        f.write("// Made by tools/maptiles/make_builtin_world.py: do not edit.\n")
        rows = []
        top = a.zoom + (1 if extra else 0)
        for z in range(1, top + 1):
            box = extra[1] if extra and z == extra[0] else None
            prior, packs, blob = level(src, z, pool, box)
            side = max(1, (1 << z) // N)
            array(f, "kWorldPrior%d" % z, prior)
            array(f, "kWorldIndex%d" % z, b"".join(p[2] for p in packs))      # by, bx order
            array(f, "kWorldTiles%d" % z, blob)
            slot = "nullptr"
            if box:                                  # pack number by (by, bx), -1 = none here
                at = {(p[0], p[1]): i for i, p in enumerate(packs)}
                f.write("const int8_t kWorldSlot%d[] = {%s};\n" % (
                    z, ",".join(str(at.get((bx, by), -1)) for by in range(side) for bx in range(side))))
                slot = "kWorldSlot%d" % z
            rows.append("{%d, kWorldPrior%d, kWorldIndex%d, kWorldTiles%d, sizeof(kWorldTiles%d), %s}"
                        % (side, z, z, z, z, slot))
            n = len(prior) + len(blob) + sum(len(p[2]) for p in packs)
            total += n
            print("z%d: %d bytes, %d packs%s" % (z, n, len(packs), " (region)" if box else ""), flush=True)
        f.write("constexpr int kWorldZooms = %d;\n" % top)
        f.write("struct WorldLevel { int side; const uint8_t *prior, *index, *tiles; size_t tilesLen; const int8_t* slot; };\n")
        f.write("const WorldLevel kWorld[kWorldZooms] = {%s};\n" % ",\n    ".join(rows))
    print("total %d KB" % (total >> 10))


if __name__ == "__main__":
    main()
