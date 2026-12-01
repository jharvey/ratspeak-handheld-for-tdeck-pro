#!/usr/bin/env python3
"""Make the world map built into the firmware (src/boards/tdeck_Pro/BuiltinWorld.inc): the whole
globe at zoom 1 to 6 as layered packs (RMP3, one layer "base", context-coded), for radios with no
card.

    python tools/maptiles/render_world.py --ne <natural earth folder> --zoom 1-6 --out <dir>
    python tools/maptiles/make_builtin_world.py <dir> [--zoom 6]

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


def level(folder, z, pool):
    """(prior, [(bx, by, index bytes)], blob): index offsets count from the start of the blob."""
    tiles = {}
    for x in range(1 << z):
        for y in range(1 << z):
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
    a = ap.parse_args()
    src = os.path.join(a.src, "ratdeckpro", "maps")
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    out = os.path.join(root, "src", "boards", "tdeck_Pro", "BuiltinWorld.inc")
    total = 0
    with multiprocessing.Pool(max(1, (os.cpu_count() or 3) - 2)) as pool, open(out, "w", newline="\n") as f:
        f.write("// Made by tools/maptiles/make_builtin_world.py: do not edit.\n")
        rows = []
        for z in range(1, a.zoom + 1):
            prior, packs, blob = level(src, z, pool)
            array(f, "kWorldPrior%d" % z, prior)
            array(f, "kWorldIndex%d" % z, b"".join(p[2] for p in packs))      # by, bx order
            array(f, "kWorldTiles%d" % z, blob)
            rows.append("{%d, kWorldPrior%d, kWorldIndex%d, kWorldTiles%d, sizeof(kWorldTiles%d)}"
                        % (max(1, (1 << z) // N), z, z, z, z))
            n = len(prior) + len(blob) + sum(len(p[2]) for p in packs)
            total += n
            print("z%d: %d bytes, %d packs" % (z, n, len(packs)), flush=True)
        f.write("constexpr int kWorldZooms = %d;\n" % a.zoom)
        f.write("struct WorldLevel { int side; const uint8_t *prior, *index, *tiles; size_t tilesLen; };\n")
        f.write("const WorldLevel kWorld[kWorldZooms] = {%s};\n" % ",\n    ".join(rows))
    print("total %d KB" % (total >> 10))


if __name__ == "__main__":
    main()
