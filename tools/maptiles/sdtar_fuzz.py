#!/usr/bin/env python3
"""Fuzz and edge-case test of the firmware's "sdtar" command, against the simulator.

    ratspeak-sim --name fz --data <dir> --fast --serial-tcp 5577     (then)
    python tools/maptiles/sdtar_fuzz.py --port socket://127.0.0.1:5577 --sd <dir>/sd [--rounds 300]

Each case sends something to sdtar, then checks: the console still answers "id", nothing was
written outside <sd>/ratdeckpro, no file name holds "..", and the expected answer came (done or
err). Ends with "fuzz: N cases, M failed". Random cases use --seed (printed) so a failure repeats.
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


class Dev:
    def __init__(self, port):
        self.s = serial.serial_for_url(port, timeout=0) if "://" in port else serial.Serial(port, 115200, timeout=0)
        self.buf = b""
        self.pending = []
        self.log = []

    def lines(self):
        self.buf += self.s.read(65536) or b""
        out = []
        while b"\n" in self.buf:
            ln, self.buf = self.buf.split(b"\n", 1)
            out.append(ln.decode("utf-8", "replace").strip())
        self.log += out
        return out

    def wait(self, pattern, timeout):
        """The first line matching; lines after it stay for the next wait (none are lost)."""
        rx = re.compile(pattern)
        end = time.time() + timeout
        seen = []
        while time.time() < end:
            self.pending += self.lines()
            while self.pending:
                ln = self.pending.pop(0)
                seen.append(ln)
                if rx.search(ln):
                    return ln, seen
            time.sleep(0.005)
        return None, seen

    def cmd(self, text):
        self.pending = []
        self.lines()
        self.s.write(("\n" + text + "\n").encode())     # \n first: ends any fragment (as the senders do)


def frame(data, crc=None):
    return struct.pack("<II", len(data), (zlib.crc32(data) if crc is None else crc) & 0xFFFFFFFF) + data


def tar_bytes(members):
    """members: list of (name, bytes) or raw TarInfo tweaks; returns GNU tar bytes."""
    b = io.BytesIO()
    with tarfile.open(fileobj=b, mode="w", format=tarfile.GNU_FORMAT) as tf:
        for name, data in members:
            ti = tarfile.TarInfo(name)
            ti.size = len(data)
            tf.addfile(ti, io.BytesIO(data))
    return b.getvalue()


def send_stream(dev, data, chunk=16384, skip=False, end=True, frames=None, extra=""):
    """sdtar, then the data in frames (or the given raw frames); returns the final answer line."""
    dev.cmd("sdtar" + (" skip" if skip else "") + extra)
    ln, seen = dev.wait(r"\[SDTAR\] (ready|err)", 5)
    if not ln or "ready" not in ln:
        return "no ready: %s" % (ln or seen[-3:])
    if frames is None:
        frames = [frame(data[i:i + chunk]) for i in range(0, len(data), chunk)]
        if end:
            frames.append(frame(b""))
    # One at a time, waiting for "got". After an "err" the frames still go out on purpose: a real
    # sender has frames under way when the radio stops, and they must not reach the command line.
    final = None
    for fr in frames:
        dev.s.write(fr)
        if final:
            continue                              # after the error: the rest goes out at once
        ln, seen = dev.wait(r"\[SDTAR\] (got|err|done)", 8)
        if ln and ("err" in ln or "done" in ln):
            final = final or ln
        if not ln and final is None:
            return "no answer"
        if not ln:
            break
    if final:
        return final
    ln, seen = dev.wait(r"\[SDTAR\] (err|done)", 15)
    return ln or "no end answer"


def console_ok(dev):
    time.sleep(1.8)                           # the radio drains for 1.5 s after an error
    dev.cmd("id")
    ln, _ = dev.wait(r"\[ID\] dest=", 5)
    return bool(ln)


def tree_ok(sd):
    bad = []
    for dp, dns, fns in os.walk(sd):
        for n in dns + fns:
            full = os.path.join(dp, n)
            rel = os.path.relpath(full, sd).replace(os.sep, "/")
            if ".." in n or not (rel == "ratdeckpro" or rel.startswith("ratdeckpro/") or rel in KNOWN_TOP):
                bad.append(rel)
    return bad


KNOWN_TOP = set()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--sd", required=True, help="the simulator's SD folder (<data>/sd)")
    ap.add_argument("--rounds", type=int, default=200)
    ap.add_argument("--seed", type=int, default=None)
    a = ap.parse_args()
    seed = a.seed if a.seed is not None else int(time.time())
    rnd = random.Random(seed)
    print("seed", seed)
    for n in os.listdir(a.sd):                # whatever the simulator made itself at boot
        KNOWN_TOP.add(n)
    dev = Dev(a.port)
    results = []

    def case(name, answer_rx, fn):
        at = len(dev.log)
        try:
            ans = fn()
        except Exception as e:                # noqa: BLE001
            ans = "exception %r" % e
        ok_ans = re.search(answer_rx, ans or "") is not None
        ok_con = console_ok(dev)
        bad = tree_ok(a.sd)
        ran = [l for l in dev.log[at:] if l.startswith("[CMD]")]      # data taken for a command
        ok = ok_ans and ok_con and not bad and not ran
        results.append(ok)
        if not ok:
            print("FAIL %-34s answer=%r console=%s outside=%s commands=%s" % (name, ans, ok_con, bad[:3], ran[:2]))
        return ok

    good = tar_bytes([("ratdeckpro/fz/a.bin", os.urandom(40000)), ("ratdeckpro/fz/b.bin", b"x" * 513)])
    case("good tar", r"done 2 0", lambda: send_stream(dev, good))
    case("good tar again, skip", r"done 0 2", lambda: send_stream(dev, good, skip=True))

    # A card write error mid-file: the radio reopens the file and rewrites the piece; the file must
    # come out byte for byte (fail=N: the N-th write comes up short, as after errno 5 on 0A03).
    for at in (1, 2, 3, 4):
        big = os.urandom(70000)
        def failed_write(big=big, at=at):
            ans = send_stream(dev, tar_bytes([("ratdeckpro/fz/w.bin", big), ("ratdeckpro/fz/w2.bin", b"k" * 3000)]),
                              extra=" fail=%d" % at)
            with open(os.path.join(a.sd, "ratdeckpro", "fz", "w.bin"), "rb") as f:
                same = f.read() == big
            with open(os.path.join(a.sd, "ratdeckpro", "fz", "w2.bin"), "rb") as f:
                same2 = f.read() == b"k" * 3000
            return "%s content=%s" % (ans, same and same2)
        case("write fails at write %d" % at, r"done 2 0 .*content=True", failed_write)
    case("empty (end frame only)", r"done 0 0", lambda: send_stream(dev, b""))
    case("dotdot names", r"done 0 0", lambda: send_stream(dev, tar_bytes([
        ("ratdeckpro/../evil1", b"e"), ("../../evil2", b"e"), ("/abs/evil3", b"e"), ("ratdeckpro/x/../../evil4", b"e")])))
    case("odd characters", r"done 0 0", lambda: send_stream(dev, tar_bytes([
        ("ratdeckpro/a b.bin", b"o"), ("ratdeckpro/été.bin", b"o"), ("ratdeckpro/xy", b"o"),
        ("ratdeckpro/a:b", b"o"), ("ratdeckpro//dbl", b"o"), ("ratdeckpro/q?.bin", b"o")])))
    case("outside ratdeckpro", r"done 0 0", lambda: send_stream(dev, tar_bytes([("other/f", b"o"), ("ratdeckprox/f", b"o")])))
    case("long name (GNU L)", r"done", lambda: send_stream(dev, tar_bytes([("ratdeckpro/" + "d" * 150 + "/f", b"z")])))
    case("name 90 chars", r"done 1 0", lambda: send_stream(dev, tar_bytes([("ratdeckpro/" + "n" * 79, b"z")])))
    case("name 91 chars", r"done 0 0", lambda: send_stream(dev, tar_bytes([("ratdeckpro/" + "n" * 80, b"z")])))
    case("1-byte frames", r"done 2 0", lambda: send_stream(dev, good[:3000] + good[3000:], chunk=1)
         if False else send_stream(dev, tar_bytes([("ratdeckpro/fz/c.bin", b"q" * 700), ("ratdeckpro/fz/d.bin", b"")]), chunk=1))
    case("bad crc", r"err crc", lambda: send_stream(dev, b"", frames=[frame(good[:16384], crc=1234), frame(good[16384:32768])]))
    case("frame too big", r"err bad frame", lambda: send_stream(dev, b"", frames=[struct.pack("<II", 16385, 0) + b"\0" * 16385]))
    case("ended early", r"err the .tar ended early", lambda: send_stream(dev, good[:20000]))

    def huge_size():
        h = bytearray(tar_bytes([("ratdeckpro/fz/huge.bin", b"")])[:512])
        h[124:136] = b"77777777777\0"
        chk = sum(h[:148]) + 32 * 8 + sum(h[156:512])
        h[148:156] = b"%06o\0 " % chk
        return send_stream(dev, bytes(h) + b"\0" * 2048)
    case("huge size field", r"err the .tar ended early", huge_size)

    def no_answer():                           # stop sending mid-frame: the radio gives up after 10 s
        dev.cmd("sdtar")
        dev.wait(r"\[SDTAR\] ready", 5)
        dev.s.write(struct.pack("<II", 1000, 0) + b"\0" * 10)
        ln, _ = dev.wait(r"\[SDTAR\] err", 14)
        return ln or "no err"
    case("timeout", r"err timeout", no_answer)

    for r in range(a.rounds):                  # random garbage, random tars with damage
        kind = rnd.randrange(4)
        if kind == 0:                            # pure random bytes, valid crc
            data = bytes(rnd.getrandbits(8) for _ in range(rnd.randrange(1, 4000)))
            case("random bytes #%d" % r, r"done|err", lambda: send_stream(dev, data, chunk=rnd.choice([1, 7, 512, 16384])))
        elif kind == 1:                          # a real tar with random bytes flipped (crc still right)
            t = bytearray(tar_bytes([("ratdeckpro/fz/r%d_%d.bin" % (r, i), os.urandom(rnd.randrange(0, 3000)))
                                     for i in range(rnd.randrange(1, 6))]))
            for _ in range(rnd.randrange(1, 20)):
                t[rnd.randrange(len(t))] = rnd.getrandbits(8)
            case("damaged tar #%d" % r, r"done|err", lambda: send_stream(dev, bytes(t), chunk=rnd.choice([100, 4096, 16384])))
        elif kind == 2:                          # cut at a random place
            t = tar_bytes([("ratdeckpro/fz/c%d.bin" % r, os.urandom(rnd.randrange(1, 9000)))])
            cut = rnd.randrange(1, len(t))
            case("cut tar #%d" % r, r"done|err", lambda: send_stream(dev, t[:cut]))
        else:                                    # random frame headers
            frs = []
            for _ in range(rnd.randrange(1, 4)):
                ln_ = rnd.choice([0, 1, 16384, 16385, 0xFFFFFFFF, rnd.randrange(0, 20000)])
                body = os.urandom(min(ln_, 20000))
                frs.append(struct.pack("<II", ln_ & 0xFFFFFFFF, rnd.getrandbits(32)) + body)
            case("random frames #%d" % r, r"done|err|no answer|no end answer", lambda: send_stream(dev, b"", frames=frs))
    failed = results.count(False)
    print("fuzz: %d cases, %d failed (seed %d)" % (len(results), failed, seed))
    sys.exit(1 if failed else 0)


if __name__ == "__main__":
    main()
