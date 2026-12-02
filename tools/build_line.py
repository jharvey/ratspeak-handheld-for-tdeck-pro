#!/usr/bin/env python3
"""Read the build out of the bottom edge of a RatSpeak screen.

Every screen's lowest two pixel rows carry the 7 hex digits of the firmware's source commit:
a 6 px bar (start), 28 marks of 8 px each (long = 1, short = 0, most significant first), an
8 px bar (end). StandaloneApp.cpp, stampBuildLine().

    python tools/build_line.py <screenshot.png> [...]     a simulator or mirror screenshot
    python tools/build_line.py --draw 9b63b0e             what a commit looks like, as text

A screenshot is 240 x 320 or a whole multiple of it (the mirror saves 480 x 640). For a photo:
crop it to the screen and straighten it first, or read it by eye: four marks are one hex digit
(short short short long = 1, long short short short = 8 ...).
Needs Pillow for screenshots.
"""
import sys


def marks(bits):
    return "".join("-" if (bits >> (27 - i)) & 1 else "." for i in range(28))


def decode(path):
    from PIL import Image
    im = Image.open(path).convert("L")
    w, h = im.size
    scale = w / 240.0
    y = h - 1 - int(scale / 2)                       # the middle of the last panel row
    row = [im.getpixel((min(w - 1, int((x + 0.5) * scale)), y)) for x in range(240)]
    lo, hi = min(row), max(row)
    if hi - lo < 60:
        return None, "no marks in the bottom row"
    ink = [v < (lo + hi) / 2 for v in row]
    if sum(ink) > 160:                               # dark theme: light marks on black
        ink = [not v for v in ink]
    if not all(ink[0:6]) or any(ink[6:8]) or not all(ink[232:240]):
        return None, "start / end bars not found"
    bits = 0
    for i in range(28):
        cell = ink[8 + 8 * i:16 + 8 * i]
        n = sum(cell)
        if n not in (2, 6) or not all(cell[:n]) or any(cell[n:]):
            return None, "mark %d is neither long nor short" % (i + 1)
        bits = bits << 1 | (1 if n == 6 else 0)
    return bits, ""


def main():
    a = sys.argv[1:]
    if not a:
        sys.exit(__doc__)
    if a[0] == "--draw":
        v = int(a[1], 16) & 0x0FFFFFFF
        m = marks(v)
        print("%07x  %s" % (v, " ".join(m[i:i + 4] for i in range(0, 28, 4))))
        return
    bad = 0
    for p in a:
        bits, why = decode(p)
        if bits is None:
            print("%s: %s" % (p, why))
            bad = 1
        else:
            m = marks(bits)
            print("%s: %07x%s  %s" % (p, bits, "  (no commit: simulator or local build)" if not bits else "",
                                      " ".join(m[i:i + 4] for i in range(0, 28, 4))))
    sys.exit(bad)


if __name__ == "__main__":
    main()
