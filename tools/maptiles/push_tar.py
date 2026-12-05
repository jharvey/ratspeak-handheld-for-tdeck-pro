#!/usr/bin/env python3
"""Put map .tar files onto a T-Deck Pro's SD card over USB with the firmware's "sdtar" command
(the radio unpacks them; the same as docs/maps/picker.html "Send over the USB cable").

    pip install pyserial
    python tools/maptiles/push_tar.py --port COM9 z12_N40W080_10x10.tar [more.tar ...] [--skip]

--port can be socket://127.0.0.1:5577 for the simulator (--serial-tcp). --skip: files already on
the card with the right size are not written again (after a stop). Prints the speed.

Protocol (StandaloneApp.cpp, namespace sdtar): "sdtar [skip]" -> "[SDTAR] ready <chunk> <window>";
frames <u32 LE length><u32 LE crc32><data>, each answered "[SDTAR] got <n>" once it is in the
radio's memory, at most <window> unanswered (USB Serial/JTAG has no flow control of its own);
a length-0 frame ends: "[SDTAR] done <files> <skipped> <bytes>" once all is on the card.
"""
import argparse
import os
import re
import struct
import sys
import time
import zlib

try:
    import serial
except ImportError:
    sys.exit("needs pyserial: pip install pyserial")


class Dev:
    def __init__(self, port):
        if "://" in port:
            self.s = serial.serial_for_url(port, timeout=0)
        else:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = port, 115200, 0
            s.dtr, s.rts = True, False          # do not reset the ESP32-S3
            s.open()
            self.s = s
        self.buf = b""

    def lines(self):
        """Lines that are in now (no waiting)."""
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
            for ln in self.lines():
                m = rx.search(ln)
                if m:
                    return m, ln
            time.sleep(0.005)
        return None, None


def push(dev, path, skip, max_chunk=0, max_window=0):
    dev.lines()
    dev.s.write(("\nsdtar%s\n" % (" skip" if skip else "")).encode())   # \n first: ends any fragment
    m, ln = dev.wait(r"\[SDTAR\] (ready (\d+) (\d+)|err.*)|\[CMD\] locked", 8)
    if not m:
        sys.exit("no answer to sdtar (old firmware? then use push_tiles.py)")
    if "locked" in ln:
        sys.exit("the unit is locked: unlock it on the screen first")
    if not m.group(1).startswith("ready"):
        sys.exit(ln)
    chunk, window = int(m.group(2)), int(m.group(3))
    if max_chunk: chunk = min(chunk, max_chunk)
    if max_window: window = min(window, max_window)
    size = os.path.getsize(path)
    sent = acked = 0
    done_bytes = 0
    t0 = time.time()
    last_show = 0
    with open(path, "rb") as f:
        while True:
            # answers
            for ln in dev.lines():
                if ln.startswith("[SDTAR] got"):
                    acked += 1
                elif ln.startswith("[SDTAR] err"):
                    sys.exit("%s: %s" % (os.path.basename(path), ln))
            if sent - acked < window:
                data = f.read(chunk)
                dev.s.write(struct.pack("<II", len(data), zlib.crc32(data) & 0xFFFFFFFF) + data)
                sent += 1
                done_bytes += len(data)
                if not data:
                    break
            else:
                time.sleep(0.002)
            if time.time() - last_show > 2:
                last_show = time.time()
                s = time.time() - t0
                print("\r  %s %5.1f%%  %.0f KB/s   " % (os.path.basename(path), 100.0 * done_bytes / max(1, size),
                                                       done_bytes / 1024 / max(s, 0.01)), end="", flush=True)
    m, ln = dev.wait(r"\[SDTAR\] (done.*|err.*)", 60)
    s = time.time() - t0
    print("\r  %s: %s, %.1f MB in %.1f s = %.0f KB/s" % (os.path.basename(path), ln, size / 1e6, s, size / 1024 / s))
    if not m or not m.group(1).startswith("done"):
        sys.exit(1)
    return size, s


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--port", required=True)
    ap.add_argument("--skip", action="store_true")
    ap.add_argument("--chunk", type=int, default=0, help="smaller frames than the radio allows (tests)")
    ap.add_argument("--window", type=int, default=0, help="fewer frames under way than the radio allows (tests)")
    ap.add_argument("tars", nargs="+")
    a = ap.parse_args()
    dev = Dev(a.port)
    tb = ts = 0
    for p in a.tars:
        b, s = push(dev, p, a.skip, a.chunk, a.window)
        tb += b; ts += s
    print("all: %.1f MB in %.1f s = %.0f KB/s" % (tb / 1e6, ts, tb / 1024 / max(ts, 0.01)))


if __name__ == "__main__":
    main()
