#!/usr/bin/env python3
"""A map of one area into a radio's own storage, for radios without an SD card.

The radio draws the built-in world map (zoom 1 to 6) without a card. This adds layered packs
(RMP3, as on a card) for a box you choose at the zoom levels you choose; the radio keeps them in
its flash (console "intmap", at most 2 MB together) and draws them where the card has nothing.
The area is your own: nothing of it goes into the firmware or into this repository.

1. Cut the box out of a pack tree (the map build's .../ratdeckpro/packs3):

    area_send.py cut --src <.../ratdeckpro/packs3> --out <folder> \
        --box 7-8:<north>,<east>,<south>,<west> [--box 9:<n>,<e>,<s>,<w> ...] [--layers base,contours]
        [--dense 10:<n>,<e>,<s>,<w>:<KB>]     towns only: the busiest tiles of that box, up to KB

   Only the tiles inside a box are kept, so the files are small. Prints the size per zoom.

2. Send the folder to a radio through the remote-console relay (run on the relay's machine):

    area_send.py send <folder> <unit> [--chunk 192]
    area_send.py list <unit>        what the radio has        area_send.py remove <unit>

   Each file is checked by the radio (size and CRC-32) before it replaces an older one.
"""
import argparse, math, os, socket, struct, sys, time, zlib

N = 16


def tile_xy(lat, lon, z):
    n = 2 ** z
    x = (lon + 180.0) / 360.0 * n
    y = (1 - math.asinh(math.tan(math.radians(lat))) / math.pi) / 2 * n
    return min(n - 1, max(0, int(x))), min(n - 1, max(0, int(y)))


def cut_pack(data, keep, layers):
    """data: an RMP3 pack. keep(x, y) -> bool. Returns the smaller pack, or None if nothing is kept."""
    if data[:4] != b"RMP3" or data[5] != N:
        raise ValueError("not an RMP3 pack with 16x16 tiles")
    L, mask = data[6], data[7]
    x0, y0 = struct.unpack_from("<II", data, 8)
    names = [data[16 + 8 * i:24 + 8 * i].rstrip(b"\0").decode("ascii", "replace") for i in range(L)]
    idx_at = 16 + 8 * L + 2048 * bin(mask).count("1")
    tiles_at = idx_at + N * N * L * 8
    head = bytearray(data[:idx_at])
    index = bytearray(N * N * L * 8)
    body = bytearray()
    kept = 0
    for ty in range(N):
        for tx in range(N):
            if not keep(x0 + tx, y0 + ty):
                continue
            base_off, base_len = struct.unpack_from("<II", data, idx_at + ((ty * N + tx) * L) * 8)
            if not base_len:
                continue
            kept += 1
            for l in range(L):
                e = idx_at + ((ty * N + tx) * L + l) * 8
                off, ln = struct.unpack_from("<II", data, e)
                n = ln & 0x7FFFFFFF
                if not n or (layers and names[l] not in layers):
                    continue
                if off + n > len(data):
                    raise ValueError("pack index points past the end")
                struct.pack_into("<II", index, ((ty * N + tx) * L + l) * 8, tiles_at + len(body), ln)
                body += data[off:off + n]
    return bytes(head + index + body) if kept else None, kept


def pack_sizes(data):
    """(x, y, base bytes, bytes per layer name, head bytes) for every tile of an RMP3 pack that has a base."""
    L, mask = data[6], data[7]
    x0, y0 = struct.unpack_from("<II", data, 8)
    names = [data[16 + 8 * i:24 + 8 * i].rstrip(b"\0").decode("ascii", "replace") for i in range(L)]
    idx_at = 16 + 8 * L + 2048 * bin(mask).count("1")
    for i in range(N * N):
        per = [struct.unpack_from("<I", data, idx_at + (i * L + l) * 8 + 4)[0] & 0x7FFFFFFF for l in range(L)]
        if per[0]:
            yield x0 + i % N, y0 + i // N, per[0], dict(zip(names, per)), idx_at + N * N * L * 8


def cmd_cut(a):
    layers = set(a.layers.split(",")) if a.layers else None
    total = 0
    for spec in a.dense or []:
        # The busiest tiles of the box (most ink in the base map: towns, road nets), as many as fit.
        zs, box, kb = spec.split(":")
        z = int(zs)
        north, east, south, west = (float(v) for v in box.split(","))
        xa, ya = tile_xy(north, west, z)
        xb, yb = tile_xy(south, east, z)
        cand = []
        heads = {}
        for px in range(xa // N, xb // N + 1):
            for py in range(ya // N, yb // N + 1):
                src = os.path.join(a.src, str(z), str(px), "%d.rmp" % py)
                if not os.path.exists(src):
                    continue
                for x, y, base, per, head in pack_sizes(open(src, "rb").read()):
                    if xa <= x <= xb and ya <= y <= yb:
                        cand.append((base, sum(n for nm, n in per.items() if not layers or nm in layers), x, y, (px, py)))
                        heads[(px, py)] = head
        cand.sort(reverse=True)
        budget = int(float(kb) * 1024)
        keep, used, packs = set(), 0, set()
        for base, size, x, y, pk in cand:
            extra = size + (heads[pk] if pk not in packs else 0)
            if used + extra > budget:
                continue
            used += extra
            packs.add(pk)
            keep.add((x, y))
        zbytes = 0
        for px, py in sorted(packs):
            src = os.path.join(a.src, str(z), str(px), "%d.rmp" % py)
            out, kept = cut_pack(open(src, "rb").read(), lambda x, y: (x, y) in keep, layers)
            dst = os.path.join(a.out, "packs", str(z), str(px), "%d.rmp" % py)
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            open(dst, "wb").write(out)
            zbytes += len(out)
        print("zoom %2d: %4d of %d tiles (the busiest), %7.1f KB" % (z, len(keep), len(cand), zbytes / 1024.0))
        if a.show:
            n = 2 ** z
            for x, y in sorted(keep):
                lon = (x + 0.5) / n * 360 - 180
                lat = math.degrees(math.atan(math.sinh(math.pi * (1 - 2 * (y + 0.5) / n))))
                print("    %.2f, %.2f" % (lat, lon))
        total += zbytes
    for spec in a.box or []:
        zs, _, box = spec.partition(":")
        z0, _, z1 = zs.partition("-")
        north, east, south, west = (float(v) for v in box.split(","))
        for z in range(int(z0), int(z1 or z0) + 1):
            xa, ya = tile_xy(north, west, z)
            xb, yb = tile_xy(south, east, z)
            zbytes = ztiles = 0
            for px in range(xa // N, xb // N + 1):
                for py in range(ya // N, yb // N + 1):
                    src = os.path.join(a.src, str(z), str(px), "%d.rmp" % py)
                    if not os.path.exists(src):
                        continue
                    out, kept = cut_pack(open(src, "rb").read(), lambda x, y: xa <= x <= xb and ya <= y <= yb, layers)
                    if not out:
                        continue
                    dst = os.path.join(a.out, "packs", str(z), str(px), "%d.rmp" % py)
                    os.makedirs(os.path.dirname(dst), exist_ok=True)
                    open(dst, "wb").write(out)
                    zbytes += len(out)
                    ztiles += kept
            print("zoom %2d: %4d tiles, %7.1f KB" % (z, ztiles, zbytes / 1024.0))
            total += zbytes
    print("together %.1f KB (the radio takes at most 6144 KB, and only while 1.5 MB of its flash stays free)" % (total / 1024.0))


# ---- the relay's control socket (tools/netcon/relay.py, as rscon.py uses it) ----
def ctl(sock, line):
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(sock)
    s.sendall((line + "\n").encode())
    return s


class Radio:
    def __init__(self, sock, unit):
        self.sock, self.unit = sock, unit
        self.follow = ctl(sock, "follow " + unit)
        self.follow.settimeout(0.2)
        self.buf = b""

    def send(self, text):
        s = ctl(self.sock, "send %s %s" % (self.unit, text))
        s.settimeout(5)
        try:
            s.recv(64)
        finally:
            s.close()

    def wait(self, secs, want="[INTMAP]"):
        """The next console line holding `want`, or None."""
        end = time.time() + secs
        while True:
            while b"\n" in self.buf:
                line, self.buf = self.buf.split(b"\n", 1)
                text = line.decode("utf-8", "replace").strip()
                if text.startswith("ERR ") or "unit disconnected" in text:
                    sys.exit("relay: " + text)
                if want in text:
                    return text[text.index(want):]
            if time.time() > end:
                return None
            try:
                d = self.follow.recv(65536)
                if not d:
                    sys.exit("relay closed the connection")
                self.buf += d
            except socket.timeout:
                pass

    def ask(self, text, secs=6, tries=4):
        for _ in range(tries):
            self.send(text)
            r = self.wait(secs)
            if r:
                return r
        sys.exit("no answer from %s to: %s" % (self.unit, text[:40]))


def files_of(folder):
    out = []
    for dp, _, fs in os.walk(os.path.join(folder, "packs")):
        for f in fs:
            if f.endswith(".rmp"):
                full = os.path.join(dp, f)
                out.append(("/" + os.path.relpath(full, folder).replace("\\", "/"), full))
    return sorted(out)


def cmd_send(a):
    r = Radio(a.sock, a.unit)
    files = files_of(a.folder)
    if not files:
        sys.exit("no packs in " + a.folder)
    total = sum(os.path.getsize(f) for _, f in files)
    done = 0
    t0 = time.time()
    have = {}                                    # what the radio has already: name -> bytes
    if not a.all:
        r.send("intmap")
        while True:
            line = r.wait(6)
            if not line or "allowed" in line:
                break
            w = line.split()
            if len(w) == 3 and w[1].startswith("/packs/") and w[2].isdigit():
                have[w[1]] = int(w[2])
    for rel, full in files:
        data = open(full, "rb").read()
        if have.get(rel) == len(data):
            done += len(data)
            print("%s  %s  already there" % (a.unit, rel), flush=True)
            continue
        r.send("intmap begin %s %d %08x" % (rel, len(data), zlib.crc32(data) & 0xFFFFFFFF))
        ans = "no answer"
        end = time.time() + 10
        while time.time() < end:                 # late answers to the file before are passed over
            line = r.wait(max(0.1, end - time.time()))
            if not line:
                break
            if "at 0 of" in line or ("err" in line and "err at" not in line):
                ans = line
                break
        if "at 0 of" not in ans:
            sys.exit("%s refused %s: %s" % (a.unit, rel, ans))
        at = 0
        stuck = 0
        while at < len(data):
            # A few pieces at once (the radio's input buffer holds 2 KB), then their answers:
            # "[INTMAP] at <n>" (taken) or "[INTMAP] err at <n>" (where it really is). The last
            # answer says where to carry on, whatever got lost on the way.
            sent = 0
            p = at
            while sent < a.window and p < len(data):
                piece = data[p:p + a.chunk]
                r.send("intmap d %d %s" % (p, piece.hex()))
                p += len(piece)
                sent += 1
            now = None
            for _ in range(sent):
                ans = r.wait(6 if now is None else 1.5)
                if not ans:
                    break
                words = ans.split()
                if "at" not in words or not words[-1].isdigit():
                    sys.exit("%s: %s" % (rel, ans))
                now = int(words[-1])
                if now == p:
                    break
            if now is None:
                stuck += 1
                if stuck > 5:
                    sys.exit("no answer from %s while sending %s" % (a.unit, rel))
                continue
            stuck = 0
            at = now
        ans = None                               # late answers to pieces may still come: only "stored" counts
        for _ in range(3):
            r.send("intmap end")
            ans = r.wait(20, want="stored")
            if ans:
                break
        if not ans or "not stored" in ans:
            sys.exit("%s: %s" % (rel, ans or "no answer to intmap end"))
        done += len(data)
        print("%s  %s  %d bytes  (%d%%, %.0f s)" % (a.unit, rel, len(data), 100 * done // total, time.time() - t0), flush=True)
    print("%s: %d packs, %.1f KB sent in %.0f s" % (a.unit, len(files), total / 1024.0, time.time() - t0))


def cmd_list(a):
    r = Radio(a.sock, a.unit)
    r.send("intmap rm" if a.cmd == "remove" else "intmap")
    while True:
        line = r.wait(6)
        if not line:
            break
        print(line)
        if "allowed" in line or "removed" in line:
            break


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    sub = ap.add_subparsers(dest="cmd", required=True)
    c = sub.add_parser("cut")
    c.add_argument("--src", required=True)
    c.add_argument("--out", required=True)
    c.add_argument("--box", action="append", help="zoom[-zoom]:north,east,south,west (degrees)")
    c.add_argument("--dense", action="append", help="zoom:north,east,south,west:KB  only the busiest tiles of the box, up to KB")
    c.add_argument("--show", action="store_true", help="with --dense: print the centre of every tile kept")
    c.add_argument("--layers", default="", help="only these layers, e.g. base,contours (default: all)")
    s = sub.add_parser("send")
    s.add_argument("folder")
    s.add_argument("unit")
    s.add_argument("--chunk", type=int, default=192)
    s.add_argument("--window", type=int, default=4, help="pieces sent before waiting for the answers")
    s.add_argument("--all", action="store_true", help="send every file, also those the radio has with the same size")
    for name in ("list", "remove"):
        x = sub.add_parser(name)
        x.add_argument("unit")
    for x in sub.choices.values():
        x.add_argument("--sock", default=os.path.expanduser("~/rscon/ctl.sock"))
    a = ap.parse_args()
    {"cut": cmd_cut, "send": cmd_send, "list": cmd_list, "remove": cmd_list}[a.cmd](a)


if __name__ == "__main__":
    main()
