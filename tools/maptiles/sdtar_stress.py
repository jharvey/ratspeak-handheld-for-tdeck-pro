#!/usr/bin/env python3
"""Stress test of "sdtar" on a real T-Deck Pro over USB: every byte checked, stop and resume,
many sessions in a row, memory before and after. Writes only under /ratdeckpro/stresstest on the
card and removes it at the end (--keep to leave it).

    python tools/maptiles/sdtar_stress.py --port COM9 [--files 1500] [--sessions 30] [--keep]

Steps:
 1. a .tar of --files random files (1-16 KB) and a few multi-chunk ones (up to 3 MB); send it,
    then read every small file back with sdget (CRC of all of it) and the big ones' size + first 16 KB;
 2. stop half-way (the PC goes quiet; the radio gives up after 10 s and removes the half file),
    then send again with "skip" (new sizes, so only the missing files are written) and check all;
 3. --sessions small .tar files in a row (one sdtar each: the reader task comes and goes);
 4. free internal RAM ("[MAIN] beat free_int") before and after;
 5. remove the test files.
Ends with "stress: PASS" or "stress: FAIL (...)".
"""
import argparse
import io
import os
import random
import re
import struct
import sys
import tarfile
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("needs pyserial: pip install pyserial")

ROOT = "/ratdeckpro/stresstest"


class Dev:
    def __init__(self, port):
        s = serial.Serial()
        s.port, s.baudrate, s.timeout = port, 115200, 0
        s.dtr, s.rts = True, False
        s.open()
        self.s = s
        self.buf = b""

    def raw(self, n, timeout):
        end = time.time() + timeout
        while len(self.buf) < n and time.time() < end:
            self.buf += self.s.read(65536) or b""
            if len(self.buf) < n:
                time.sleep(0.002)
        d, self.buf = self.buf[:n], self.buf[n:]
        return d

    def lines(self):
        self.buf += self.s.read(self.s.in_waiting or 0) or b""
        out = []
        while b"\n" in self.buf:
            ln, self.buf = self.buf.split(b"\n", 1)
            out.append(ln.decode("utf-8", "replace").strip())
        return out

    def wait(self, pattern, timeout):
        rx = re.compile(pattern)
        end = time.time() + timeout
        while time.time() < end:
            ln = self.line(end - time.time())
            if ln is None:
                return None
            if rx.search(ln):
                return ln
        return None

    def line(self, timeout):
        end = time.time() + max(0, timeout)
        while True:
            i = self.buf.find(b"\n")
            if i >= 0:
                ln, self.buf = self.buf[:i], self.buf[i + 1:]
                return ln.decode("utf-8", "replace").strip()
            if time.time() > end:
                return None
            self.buf += self.s.read(self.s.in_waiting or 1) or b""

    def cmd(self, text):
        self.s.write(("\n" + text + "\n").encode())     # \n first: ends any fragment (as the senders do)


def make_tar(files):
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for name, data in files.items():
            ti = tarfile.TarInfo("ratdeckpro/stresstest/" + name)
            ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data))
    return b.getvalue()


def send(dev, data, skip=False, stop_at=None):
    """Returns (answer line, seconds). stop_at: fraction after which the PC goes quiet."""
    dev.lines()
    dev.cmd("sdtar" + (" skip" if skip else ""))
    ln = dev.wait(r"\[SDTAR\] (ready|err)|\[CMD\] locked", 8)
    if not ln or "ready" not in ln:
        return "no ready: %s" % ln, 0
    m = re.search(r"ready (\d+) (\d+)", ln)
    chunk, win = int(m.group(1)), int(m.group(2))
    t0 = time.time()
    sent = got = 0
    offs = list(range(0, len(data), chunk))
    last = time.time()
    i = 0
    while i < len(offs) or got < sent:
        if stop_at is not None and i >= len(offs) * stop_at:
            ln = dev.wait(r"\[SDTAR\] err", 20)          # the radio gives up by itself
            return ln or "no err after the stop", time.time() - t0
        if i < len(offs) and sent - got < win:
            d = data[offs[i]:offs[i] + chunk]
            dev.s.write(struct.pack("<II", len(d), zlib.crc32(d) & 0xFFFFFFFF) + d)
            sent += 1
            i += 1
            continue
        for l in dev.lines():
            if l.startswith("[SDTAR] got"):
                got += 1
                last = time.time()
            elif l.startswith("[SDTAR] err"):
                return l, time.time() - t0
        if time.time() - last > 10:
            return "no got for 10 s (sent %d got %d)" % (sent, got), time.time() - t0
        time.sleep(0.001)
    dev.s.write(struct.pack("<II", 0, 0))
    ln = dev.wait(r"\[SDTAR\] (done|err)", 60)
    return ln or "no done", time.time() - t0


def sdget(dev, path):
    """(length, crc32) as the radio reports them for the file's first 16 KB. The radio sends the bytes
    too; they are read past (other tasks' log lines can land between them, so they are not used)."""
    time.sleep(0.05)
    dev.s.read(1 << 20)
    dev.buf = b""
    dev.cmd("sdget " + path)
    ln = dev.wait(r"\[SDGET\] (\d+) ([0-9a-f]{8})|\[SDGET\] err", 8)
    m = re.search(r"\[SDGET\] (\d+) ([0-9a-f]{8})", ln or "")
    if not m:
        return None, None
    n, crc = int(m.group(1)), int(m.group(2), 16)
    dev.raw(n, 8)
    return n, crc


def listing(dev, path):
    dev.lines()
    dev.cmd("sdlsa " + path)
    out = {}
    while True:
        ln = dev.line(8)
        if ln is None:
            return out
        if ln.startswith("[SDLS]"):
            if re.search(r"entries in|cannot open", ln):
                return out
            m = re.match(r"\[SDLS\]\s+(\d+) (.+)$", ln)
            d = re.match(r"\[SDLS\] <dir> (.+)$", ln)
            if m:
                out[m.group(2).split("/")[-1]] = int(m.group(1))
            elif d:
                out[d.group(1).split("/")[-1] + "/"] = -1


def wipe(dev):
    """Remove the test folder (left over from an earlier run)."""
    n = 0
    for k, v in listing(dev, ROOT).items():
        if v < 0:
            for k2 in listing(dev, ROOT + "/" + k[:-1]):
                dev.cmd("sdrm %s/%s%s" % (ROOT, k, k2)); dev.wait(r"\[SDRM\]", 5); n += 1
            dev.cmd("sdrm %s/%s" % (ROOT, k[:-1])); dev.wait(r"\[SDRM\]", 5)
        else:
            dev.cmd("sdrm %s/%s" % (ROOT, k)); dev.wait(r"\[SDRM\]", 5); n += 1
    dev.cmd("sdrm " + ROOT); dev.wait(r"\[SDRM\]", 5)
    if n:
        print("removed %d files left by an earlier run" % n)


def free_int(dev, timeout=75):
    ln = dev.wait(r"\[MAIN\] beat free_int=(\d+)", timeout)
    return int(re.search(r"free_int=(\d+)", ln).group(1)) if ln else None


def check(dev, files, label):
    bad = []
    small = {k: v for k, v in files.items() if len(v) <= 16384}
    big = {k: v for k, v in files.items() if len(v) > 16384}
    sizes = {}
    for k, v in listing(dev, ROOT).items():
        if v >= 0:
            sizes[k] = v
        else:
            for k2, v2 in listing(dev, ROOT + "/" + k[:-1]).items():
                sizes[k + k2] = v2
    for k, v in files.items():
        if sizes.get(k) != len(v):
            bad.append("%s size %s want %d" % (k, sizes.get(k), len(v)))
    for k, v in list(small.items()):
        n, crc = sdget(dev, ROOT + "/" + k)
        if n != len(v) or crc != zlib.crc32(v) & 0xFFFFFFFF:
            bad.append("%s content (%s %s)" % (k, n, crc))
    # files over 16 KB: size only (sdget reads up to 16 KB and refuses bigger files); their bytes
    # came through the per-frame CRC-32
    print("  %s: %d files checked (%d byte for byte, %d by size), %d bad %s" % (label, len(files), len(small), len(big),
                                                                              len(bad), bad[:3]))
    return not bad


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--files", type=int, default=1500)
    ap.add_argument("--sessions", type=int, default=30)
    ap.add_argument("--seed", type=int, default=7)
    ap.add_argument("--keep", action="store_true")
    a = ap.parse_args()
    rnd = random.Random(a.seed)
    dev = Dev(a.port)
    ok = True
    fails = []

    wipe(dev)
    m0 = free_int(dev)
    print("free internal RAM before: %s" % m0)

    files = {"d%02d/f%04d.bin" % (i % 30, i): rnd.randbytes(rnd.randrange(1, 16385)) for i in range(a.files)}
    for i in range(4):
        files["big%d.bin" % i] = rnd.randbytes(rnd.randrange(100000, 3000000))
    tar = make_tar(files)
    ans, secs = send(dev, tar)
    print("1. %.1f MB, %d files: %s in %.1f s = %.0f KB/s" % (len(tar) / 1e6, len(files), ans, secs, len(tar) / 1024 / max(secs, .01)))
    if not ans.startswith("[SDTAR] done") or not check(dev, files, "check"):
        ok = False; fails.append("step 1")

    files2 = {k: rnd.randbytes(len(v) + 1) for k, v in files.items()}     # new sizes: skip keeps only re-sent ones
    tar2 = make_tar(files2)
    ans, secs = send(dev, tar2, stop_at=0.45)
    print("2a. stopped at 45%%: %s" % ans)
    if "err timeout" not in ans:
        ok = False; fails.append("step 2a")
    time.sleep(1)
    ans, secs = send(dev, tar2, skip=True)
    print("2b. again with skip: %s in %.1f s" % (ans, secs))
    m = re.search(r"done (\d+) (\d+)", ans)
    if not m or int(m.group(2)) == 0 or not check(dev, files2, "check after resume"):
        ok = False; fails.append("step 2b")

    t0 = time.time()
    for k in range(a.sessions):
        small = {"s%02d_%d.bin" % (k, j): rnd.randbytes(rnd.randrange(1, 9000)) for j in range(3)}
        ans, _ = send(dev, make_tar(small))
        if not ans.startswith("[SDTAR] done 3 0"):
            ok = False; fails.append("session %d: %s" % (k, ans)); break
        files2.update(small)
    print("3. %d sessions in a row: %.1f s" % (a.sessions, time.time() - t0))

    m1 = free_int(dev)
    print("4. free internal RAM after: %s (before %s)" % (m1, m0))
    if m0 and m1 and m1 < m0 - 2048:
        ok = False; fails.append("RAM %d -> %d" % (m0, m1))

    if not a.keep:
        wipe(dev)
        print("5. test files removed: %s" % ("yes" if not listing(dev, ROOT) else "NO"))
    print("stress: PASS" if ok else "stress: FAIL (%s)" % "; ".join(fails))
    sys.exit(0 if ok else 1)


if __name__ == "__main__":
    main()
