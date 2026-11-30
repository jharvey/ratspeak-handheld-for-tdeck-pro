#!/usr/bin/env python3
"""Make the world map built into the firmware (src/boards/tdeck_Pro/BuiltinWorld.inc): the whole
globe at zoom 1 to 3 as layered packs (RMP1, one layer "base", RLE), for radios with no card.

    python tools/maptiles/render_world.py --ne <natural earth folder> --zoom 1-3 --out <dir>
    python tools/maptiles/make_builtin_world.py <dir>

Natural Earth is public domain. Sizes: zoom 1 17 KB, zoom 2 45 KB, zoom 3 131 KB (zoom 4 would add 382 KB).
"""
import os
import struct
import sys

N = 16


def rle(d):
    out, i, n = bytearray(), 0, len(d)
    while i < n:
        j = i
        while j < n and d[j] == d[i] and j - i < 32768:
            j += 1
        if j - i >= 3:
            r = j - i - 1
            out += bytes([0x80 | (r >> 8), r & 255, d[i]])
            i = j
            continue
        k = i
        while k < n and k - i < 128 and not (k + 2 < n and d[k] == d[k + 1] == d[k + 2]):
            k += 1
        out += bytes([k - i - 1]) + d[i:k]
        i = k
    return bytes(out)


def pack(folder, z):
    head = b"RMP1" + struct.pack("<BBBBII", z, N, 1, 0, 0, 0) + b"base".ljust(8, b"\0")
    index, blob, seen = [(0, 0)] * (N * N), bytearray(), {}
    base = len(head) + 8 * len(index)
    for y in range(1 << z):
        for x in range(1 << z):
            d = open(os.path.join(folder, str(z), str(x), "%d.rmt" % y), "rb").read()[-8192:]
            if d not in seen:
                r = rle(d)
                seen[d] = (base + len(blob), len(r))
                blob += r
            index[y * N + x] = seen[d]
    return head + b"".join(struct.pack("<II", *i) for i in index) + bytes(blob)


def main():
    src = os.path.join(sys.argv[1], "ratdeckpro", "maps")
    root = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
    out = os.path.join(root, "src", "boards", "tdeck_Pro", "BuiltinWorld.inc")
    with open(out, "w", newline="\n") as f:
        f.write("// Made by tools/maptiles/make_builtin_world.py: do not edit.\n")
        for z in (1, 2, 3):
            d = pack(src, z)
            f.write("const uint8_t kWorldZ%d[] = {\n" % z)
            for i in range(0, len(d), 32):
                f.write(",".join(str(b) for b in d[i:i + 32]) + ",\n")
            f.write("};\n")
            print("z%d: %d bytes" % (z, len(d)))


if __name__ == "__main__":
    main()
