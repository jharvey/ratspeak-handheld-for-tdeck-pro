#!/usr/bin/env python3
"""Copy files to a unit's SD card through the remote console relay. Runs on the relay's
machine (tools/sdcard/push_wifi.py copies the files there and starts it).

  sdpush.py <unit> <dest folder under /ratdeckpro> <file> [<file> ...]

Uses the firmware's "sdb" command: one base64 piece per console line, each checked by
CRC-32 and by the file length on the card, so a lost line is sent again.
"""
import base64
import os
import re
import socket
import sys
import zlib

LINE_MAX = 178                      # the unit's console line buffer holds 179 characters


def run(unit, cmd, secs=6):
    """Sends one console line; returns the unit's "[SDB] ..." or "[CMD] locked" answer."""
    s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
    s.connect(os.path.expanduser("~/rscon/ctl.sock"))
    s.sendall(("run %s %d %s\n" % (unit, secs, cmd)).encode())
    try:
        for raw in s.makefile("rb"):
            line = raw.decode("utf-8", "replace").strip()
            if line.startswith(("[SDB] ", "[CMD] locked", "ERR ", "### unit disconnected")):
                return line
    finally:
        s.close()
    return ""


def push(unit, path, dest):
    name = os.path.basename(path.replace("\\", "/")).replace(" ", "_")
    rel = dest.rstrip("/") + "/" + name
    data = open(path, "rb").read() or b"\n"
    off = 0
    fails = 0
    while off < len(data):
        head = "sdb %d %08x %s " % (off, 0, rel)
        n = (LINE_MAX - len(head)) // 4 * 3
        if n < 3:
            print("  FAILED %s: the name is too long" % name, flush=True)
            return False
        piece = data[off:off + n]
        cmd = "sdb %d %08x %s %s" % (off, zlib.crc32(piece) & 0xFFFFFFFF, rel, base64.b64encode(piece).decode())
        ans = run(unit, cmd)
        m = re.match(r"\[SDB\] ok (\d+)", ans)
        if m and int(m.group(1)) == off + len(piece):
            off += len(piece)
            fails = 0
            continue
        m = re.match(r"\[SDB\] err offset \(file is (\d+)\)", ans)
        if m and int(m.group(1)) == off + len(piece):      # it arrived; only the answer was lost
            off += len(piece)
            continue
        if ans.startswith("[CMD] locked"):
            sys.exit("the unit is locked: unlock it first")
        if ans.startswith("ERR "):
            sys.exit(ans)
        if "no SD card" in ans:
            sys.exit("%s has no SD card" % unit)
        fails += 1
        if m:                                              # the file has another length: start it again
            off = 0
        if fails > 8:
            print("  FAILED %s at %d: %s" % (name, off, ans or "no answer"), flush=True)
            return False
    print("  %s -> %s (%d bytes)" % (name, rel, len(data)), flush=True)
    return True


def main():
    if len(sys.argv) < 4:
        sys.exit(__doc__)
    unit, dest = sys.argv[1], sys.argv[2]
    dest = dest if dest.startswith("/") else "/" + dest
    bad = sum(0 if push(unit, f, dest) else 1 for f in sys.argv[3:])
    print("%s: %d files, %d failed" % (unit, len(sys.argv) - 3, bad), flush=True)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
