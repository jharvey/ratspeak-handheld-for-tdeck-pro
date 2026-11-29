#!/usr/bin/env python3
"""Which firmware each radio runs, and which ones need the latest image.

  python tools/fw_versions.py            # radios on the relay (WiFi) + radios on USB
  python tools/fw_versions.py --no-usb   # relay only (does not touch the COM ports)

Latest = the build id in firmware/tdeck_pro_standalone.txt (tools/vm_build.py writes it; the
radio reports the same id: console "ver", and in its greeting to the relay). A radio flashed
before build ids existed (2026-11-28) shows "old (no build id)".
USB: each port is opened without resetting the radio; a port in use (the COM8 listener) is
skipped - that radio is usually on the relay list as well.
"""
import argparse
import os
import subprocess
import sys
import time

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))


def latest():
    try:
        for line in open(os.path.join(ROOT, "firmware", "tdeck_pro_standalone.txt"), encoding="utf-8"):
            if line.startswith("build "):
                return line.split()[1]
    except OSError:
        pass
    return None


def relay_units(host):
    r = subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", host,
                        "python3 rscon/rscon.py list"], capture_output=True, text=True)
    units = {}
    for line in r.stdout.splitlines():
        p = line.split()
        if len(p) >= 8 and len(p[1]) == 32:
            units[p[1]] = {"name": p[0], "where": "WiFi " + p[2], "build": p[-1] if p[-1] != "KB" else "?"}
    return units, r.returncode == 0


def usb_units():
    try:
        import serial
        from serial.tools import list_ports
    except ImportError:
        return {}
    units = {}
    for port in sorted(p.device for p in list_ports.comports()):
        try:
            s = serial.Serial()
            s.port, s.baudrate, s.timeout = port, 115200, 0.2
            s.dtr = s.rts = False                   # no reset
            s.open()
        except Exception:
            units["?" + port] = {"name": "(port in use)", "where": "USB " + port, "build": "-"}
            continue
        try:
            time.sleep(0.2)
            s.reset_input_buffer()
            s.write(b"id\r\nver\r\n")
            buf, t0 = b"", time.time()
            while time.time() - t0 < 2.5:
                buf += s.read(4096)
            txt = buf.decode("utf-8", "replace")
        finally:
            s.close()
        dest = name = build = None
        for line in txt.splitlines():
            if line.startswith("[ID] dest="):
                kv = dict(x.split("=", 1) for x in line[5:].split() if "=" in x)
                dest, name = kv.get("dest"), kv.get("name")
            elif line.startswith("[VER] "):
                p = line.split()
                if "build" in p:
                    build = p[p.index("build") + 1]
        if not dest:
            continue                                # not a RatSpeak radio (or not answering)
        units[dest] = {"name": name, "where": "USB " + port, "build": build or "old(no-build-id)"}
    return units


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--host", default="debian-build")
    ap.add_argument("--no-usb", action="store_true")
    a = ap.parse_args()
    want = latest()
    rel, ok = relay_units(a.host)
    usb = {} if a.no_usb else usb_units()
    rows = {}
    for d, u in rel.items():
        rows[d] = dict(u)
    for d, u in usb.items():
        if d in rows:
            rows[d]["where"] += ", " + u["where"]
            if rows[d]["build"].startswith("old") and not u["build"].startswith("old"):
                rows[d]["build"] = u["build"]
        else:
            rows[d] = dict(u)
    print("latest image: %s%s" % (want or "unknown (no build line in firmware/tdeck_pro_standalone.txt)",
                                  "" if ok else "   (relay not reachable)"))
    need = 0
    for d, u in sorted(rows.items(), key=lambda kv: kv[1]["name"]):
        b = u["build"]
        if b == "-":
            state = ""
        elif b.startswith("old"):
            state, b = "UPDATE", "old (no build id)"
        elif want and b == want:
            state = "latest"
        else:
            state = "UPDATE"
        need += state == "UPDATE"
        print("  %-14s %-26s %-28s %s" % (u["name"], b, u["where"], state))
    print("%d radio(s) to update (over WiFi: python tools/fw_update.py; over USB: python tools/flash_app.py COMx)" % need)


if __name__ == "__main__":
    sys.exit(main())
