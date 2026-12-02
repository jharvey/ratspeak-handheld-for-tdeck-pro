#!/usr/bin/env python3
"""Update radios over WiFi through the remote console relay (no USB cable).

  python tools/fw_update.py                 # every radio on the relay that is not on the latest build
  python tools/fw_update.py TDP-0E34 ...    # just these (name or address prefix), even if current
  python tools/fw_update.py --list          # what would be updated, nothing sent

The image is firmware/tdeck_pro_standalone.bin (tools/vm_build.py puts it there, with its build
id in firmware/tdeck_pro_standalone.txt). It is copied to the relay (~/rscon/fw/image.bin), then
each radio gets the console command "fwnet": it downloads the image over its own authenticated
connection, checks it (app header, RatSpeak marker, SHA-256), writes it to its spare app slot and
restarts. If the new firmware crashes within 10 s of booting, the radio goes back to the old one.
Radios are done one at a time; each must come back on the relay with the new build id.
A radio under 10 % battery refuses unless USB is supplying power (a port that lets the
battery drain does not count: use a charger); a radio whose battery gauge
was never calibrated (first flash: one full cycle, manual 2.4) may show a wrong %.
Needs firmware with "fwnet" (builds from 2026-11-29 on); older ones need USB once
(python tools/flash_app.py COMx).
"""
import argparse
import os
import subprocess
import sys
import time

sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
from fw_versions import ROOT, latest, relay_units  # noqa: E402


def ssh(host, cmd, **kw):
    return subprocess.run(["ssh", "-o", "BatchMode=yes", "-o", "ConnectTimeout=8", host, cmd], **kw)


def stage(host, image):
    r = subprocess.run(["scp", "-q", "-o", "BatchMode=yes", image, "%s:rscon/fw/image.bin.new" % host])
    if r.returncode:
        return False
    return ssh(host, "mv rscon/fw/image.bin.new rscon/fw/image.bin").returncode == 0


def update_one(host, name, want):
    print("== %s: sending fwnet" % name, flush=True)
    # A broken download is taken up again by the unit itself (up to 10 times), so this can take
    # a while over a poor link; the unit's console connection may break and come back meanwhile.
    p = subprocess.Popen(["ssh", "-o", "BatchMode=yes", host, "python3 rscon/rscon.py run %s 900 fwnet" % name],
                         stdout=subprocess.PIPE, text=True, errors="replace")
    result = None
    installed = False
    for line in p.stdout:
        line = line.rstrip()
        if "[FWNET]" in line or "[OTA]" in line:
            print("   " + line, flush=True)
        if "[FWNET] refused" in line:
            result = line.split("refused:", 1)[-1].strip()
        elif "[FWNET] installed" in line or "### unit disconnected" in line:
            installed = installed or "[FWNET] installed" in line
            result = result or "restarting"
        elif "[FWNET]" in line and "installed" not in line and "%" not in line and "downloading" not in line \
                and "SHA-256 ok" not in line and "compressed:" not in line and "trying again" not in line \
                and "taken up again" not in line:
            result = line.split("[FWNET]", 1)[-1].strip()         # a failure reason
        if result:
            p.terminate()
            break
    p.wait()
    if result != "restarting":
        if result is None:
            result = "no answer (firmware without fwnet? update it over USB once)"
        print("   FAILED: %s" % result, flush=True)
        return False
    t0 = time.time()
    # (the console connection broke before "installed" was seen: the download may still be going)
    while time.time() - t0 < (180 if installed else 900):   # back on the relay with the new build?
        time.sleep(5)
        units, _ = relay_units(host)
        for u in units.values():
            if u["name"] == name and u["build"] == want:
                print("   ok: back on %s after %.0f s" % (want, time.time() - t0), flush=True)
                return True
    print("   not back on the relay with %s within 3 min (check it: python tools/fw_versions.py)" % want, flush=True)
    return False


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("units", nargs="*")
    ap.add_argument("--host", default="debian-build")
    ap.add_argument("--list", action="store_true")
    a = ap.parse_args()
    want = latest()
    image = os.path.join(ROOT, "firmware", "tdeck_pro_standalone.bin")
    if not want or not os.path.exists(image):
        sys.exit("no image with a build id in firmware/ (run tools/vm_build.py)")
    units, ok = relay_units(a.host)
    if not ok:
        sys.exit("relay not reachable")
    if a.units:
        pick = []
        for w in a.units:
            hit = [u for d, u in units.items() if u["name"].lower() == w.lower() or d.startswith(w.lower())]
            if not hit:
                print("%s: not on the relay" % w)
            pick += hit
    else:
        pick = [u for u in units.values() if u["build"] != want]
    print("latest image: %s" % want)
    for u in pick:
        print("  %-14s %s" % (u["name"], u["build"]))
    if not pick:
        print("nothing to update")
        return 0
    if a.list:
        return 0
    if not stage(a.host, image):
        sys.exit("could not copy the image to the relay")
    done = sum(update_one(a.host, u["name"], want) for u in sorted(pick, key=lambda u: u["name"]))
    print("%d of %d updated" % (done, len(pick)))
    return 0 if done == len(pick) else 1


if __name__ == "__main__":
    sys.exit(main())
