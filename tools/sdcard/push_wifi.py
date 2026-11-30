#!/usr/bin/env python3
"""Copy files to a T-Deck Pro's SD card over WiFi (no USB cable), through the remote
console relay on the build VM. Meant for small text files such as the Library pages:
about 1 KB a second.

    python tools/sdcard/push_wifi.py TDP-0E34                       # the Library pages
    python tools/sdcard/push_wifi.py all                            # every connected unit
    python tools/sdcard/push_wifi.py TDP-0E34 notes\*.txt            # -> /ratdeckpro/library/
    python tools/sdcard/push_wifi.py TDP-0E34 --dest notes a.txt    (folder under /ratdeckpro)

The unit must be unlocked, have a card, have Remote console on (Settings > WiFi) and run
firmware with the "sdb" console command (2026-11-29 or later). Big files (maps): use
push_files.py over USB.
"""
import argparse
import glob
import os
import subprocess
import sys

HERE = os.path.dirname(os.path.abspath(__file__))
STAGE = "rscon/push"


def ssh(host, cmd, **kw):
    return subprocess.run(["ssh", host, cmd], text=True, **kw)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("unit", help="unit name (TDP-0E34), or all")
    ap.add_argument("files", nargs="*", help="default: tools/sdcard/library/*.txt")
    ap.add_argument("--dest", default="library", help="folder under /ratdeckpro (default library)")
    ap.add_argument("--host", default="debian-build", help="ssh name of the relay machine")
    a = ap.parse_args()
    pats = a.files or [os.path.join(HERE, "library", "*.txt")]
    # Forward slashes: scp from Git Bash takes a backslash path as one long file name.
    files = sorted(p.replace("\\", "/") for pat in pats for p in (glob.glob(pat) or [pat]))
    for f in files:
        if not os.path.isfile(f):
            sys.exit("no such file: " + f)
    dest = a.dest.replace("\\", "/")
    if ":" in dest:                          # Git Bash turns "/library" into a Windows path
        dest = dest.rstrip("/").split("/")[-1]
    if a.unit.lower() == "all":
        out = ssh(a.host, "python3 rscon/rscon.py list", capture_output=True).stdout
        units = [ln.split()[0] for ln in out.splitlines() if ln and not ln.startswith("(")]
        if not units:
            sys.exit("no units connected to the relay")
    else:
        units = [a.unit]
    if ssh(a.host, "rm -rf %s && mkdir -p %s" % (STAGE, STAGE)).returncode:
        sys.exit("cannot reach " + a.host)
    sdpush = os.path.join(os.path.dirname(HERE), "netcon", "sdpush.py")
    if subprocess.run(["scp", "-q", sdpush, "%s:rscon/sdpush.py" % a.host]).returncode or \
       subprocess.run(["scp", "-q"] + files + ["%s:%s/" % (a.host, STAGE)]).returncode:
        sys.exit("copy to %s failed" % a.host)
    bad = 0
    for u in units:
        print("== %s (%d files)" % (u, len(files)), flush=True)
        bad += ssh(a.host, "python3 rscon/sdpush.py '%s' '/%s' %s/*" % (u, dest.strip("/"), STAGE)).returncode != 0
    ssh(a.host, "rm -rf " + STAGE)
    sys.exit(1 if bad else 0)


if __name__ == "__main__":
    main()
