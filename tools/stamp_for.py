#!/usr/bin/env python3
"""Find a radio's Reticulum 1.6 announce stamp on a PC and give it to the radio.

A radio finds its own stamp a little at a time (src/core/protocol/AnnounceStamp.h), which can
take an hour on battery. A PC does it in seconds, as upstream RatSpeak's web flasher does:

    python3 tools/stamp_for.py <unit> [<unit> ...]      on the relay machine (rscon.py there)
    python3 tools/stamp_for.py --material <180 hex>     just print a stamp for that material

The radio says what the stamp is for ("stamp material": destination hash, public key, name hash),
this finds 14 bytes whose SHA-256 together with it starts with 24 zero bits, and the radio
checks it before it keeps it ("stamp set"). Nothing secret leaves the radio.
"""
import argparse, hashlib, multiprocessing, os, re, subprocess, sys

RSCON = os.path.expanduser("~/rscon/rscon.py")


def work(args):
    material, start, count = args
    h0 = hashlib.sha256(material[:64])
    tail = material[64:]
    for n in range(start, start + count):
        st = n.to_bytes(14, "big")
        h = h0.copy()
        h.update(tail + st)
        d = h.digest()
        if d[0] == 0 and d[1] == 0 and d[2] == 0:
            return st
    return None


def find(material):
    base = int.from_bytes(os.urandom(8), "big") << 40
    chunk = 1 << 20
    with multiprocessing.Pool() as pool:
        k = 0
        while True:
            jobs = [(material, base + (k + i) * chunk, chunk) for i in range(os.cpu_count() or 2)]
            k += len(jobs)
            for r in pool.imap_unordered(work, jobs):
                if r:
                    pool.terminate()
                    return r


def run(unit, cmd, secs=8):
    return subprocess.run([sys.executable, RSCON, "run", unit, str(secs), cmd], capture_output=True, text=True).stdout


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("units", nargs="*")
    ap.add_argument("--material")
    a = ap.parse_args()
    if a.material:
        print(find(bytes.fromhex(a.material)).hex())
        return
    for u in a.units:
        m = re.search(r"\[STAMP\] material ([0-9a-f]{180})", run(u, "stamp material"))
        if not m:
            print("%s: no material (is it connected? has it announced?)" % u)
            continue
        st = find(bytes.fromhex(m.group(1)))
        out = run(u, "stamp set " + st.hex())
        print("%s: %s" % (u, (re.search(r"\[STAMP\] set: [^\n]*", out) or re.search(r".*", "no answer")).group(0)))


if __name__ == "__main__":
    main()
