#!/usr/bin/env python3
"""Copy some map files to GitHub release assets: a second, often faster source next to
archive.org (owner, 2026-12-04: the world file and zoom 10-12).

    python tools/maptiles/gh_mirror.py --plan <ia_layout plan dir> --maproot M:/ratspeak-maps
        [--zooms 3,10,11,12] [--repo jharvey/ratspeak-handheld-for-tdeck-pro] [--dry-run]

One release per zoom: maps-rmp3-world (z03-09_world.tar), maps-rmp3-z10, -z11, -z12 (a release
holds at most 1000 assets; zoom 12 has ~470). The files are the same tars as on archive.org,
same names, packed again from the packs (one at a time in a temp dir, deleted after upload).
Assets already in a release with about the right size are skipped, so a rerun resumes.
Writes mirror.json ({file name: download url}) for ia_catalog.py --mirror.
Needs gh, logged in (gh auth login) with write access to the repo.
"""
import argparse
import json
import os
import subprocess
import sys
import tarfile
import tempfile
import time

FORMAT = "rmp3"


def tag_for(z):
    return "maps-%s-world" % FORMAT if z < 10 else "maps-%s-z%02d" % (FORMAT, z)


def gh(args, check=True):
    r = subprocess.run(["gh"] + args, capture_output=True, text=True)
    if check and r.returncode != 0:
        raise RuntimeError("gh %s: %s" % (" ".join(args[:3]), (r.stderr or r.stdout).strip()[-300:]))
    return r


def release_assets(repo, tag):
    """{name: size} of the release's assets, or None when there is no such release."""
    r = gh(["release", "view", tag, "--repo", repo, "--json", "assets"], check=False)
    if r.returncode != 0:
        return None
    return {x["name"]: x["size"] for x in json.loads(r.stdout)["assets"]}


def notes(z):
    what = "zoom 3-9, the whole world" if z < 10 else "zoom %d, one file per 10 x 10 degree box" % z
    return ("RatSpeak map packs (format rmp3), %s. The same files as on archive.org "
            "(items ratspeak-maps-rmp3-<continent>); this is a second source. Pick the files for an area with "
            "docs/maps/picker.html. Names: z<zoom>_<south-west corner>_<box size>.tar, e.g. z12_N40W080_10x10.tar = "
            "40-50 N, 70-80 W. Unpack at the root of the radio's SD card.\n\n"
            "Credits: U.S. Geological Survey (public domain); Natural Resources Canada (Open Government Licence - "
            "Canada); (c) OpenStreetMap contributors, ODbL, via Protomaps; Copernicus WorldDEM-90 (c) DLR e.V. "
            "2010-2014 and (c) Airbus Defence and Space GmbH 2014-2018 provided under COPERNICUS by the European "
            "Union and ESA; Natural Earth (public domain)." % what)


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--plan", required=True)
    ap.add_argument("--maproot", required=True)
    ap.add_argument("--zooms", default="3,10,11,12")
    ap.add_argument("--repo", default="jharvey/ratspeak-handheld-for-tdeck-pro")
    ap.add_argument("--out", default="mirror.json")
    ap.add_argument("--dry-run", action="store_true")
    a = ap.parse_args()
    zooms = set(int(z) for z in a.zooms.split(","))
    roots = {"us": os.path.join(a.maproot, "built", "card"), "world": os.path.join(a.maproot, "built", "world")}
    rows, seen = [], set()
    for line in open(os.path.join(a.plan, "files.tsv")):
        item, name, z, size, mem = line.rstrip("\n").split("\t")
        if int(z) in zooms and name not in seen:      # the world file is in every item: once
            seen.add(name)
            rows.append((name, int(z), int(size), mem.split(" ")))
    print("%d files, %.2f GB" % (len(rows), sum(r[2] for r in rows) / 1e9))
    if a.dry_run:
        return 0
    mirror = json.load(open(a.out)) if os.path.exists(a.out) else {}
    have = {}
    for t in sorted(set(tag_for(z) for _, z, _, _ in rows)):
        have[t] = release_assets(a.repo, t)
        if have[t] is None:
            z = min(z for _, z, _, _ in rows if tag_for(z) == t)
            gh(["release", "create", t, "--repo", a.repo, "--title", "Map packs %s" % t.split("-", 2)[2],
                "--notes", notes(z)])
            have[t] = {}
            print("release %s made" % t)
    tmp = tempfile.mkdtemp(prefix="ghmirror_")
    done = failed = 0
    for i, (name, z, size, members) in enumerate(rows):
        t = tag_for(z)
        url = "https://github.com/%s/releases/download/%s/%s" % (a.repo, t, name)
        h = have[t].get(name)
        if h is not None and abs(h - size) < size * 0.02 + 1024 * 1024:
            mirror[name] = url
            continue
        path = os.path.join(tmp, name)
        try:
            t0 = time.time()
            with tarfile.open(path, "w", format=tarfile.GNU_FORMAT) as tf:
                for m in members:
                    src, rel = m.split(":", 1)
                    tf.add(os.path.join(roots[src], rel), arcname=rel, recursive=False)
            for attempt in range(3):
                r = gh(["release", "upload", t, path, "--repo", a.repo, "--clobber"], check=False)
                if r.returncode == 0:
                    break
                time.sleep(30)
            if r.returncode != 0:
                raise RuntimeError((r.stderr or r.stdout).strip()[-200:])
            mirror[name] = url
            done += 1
            print("%d/%d %s %.1f MB in %d s" % (i + 1, len(rows), name, os.path.getsize(path) / 1e6, time.time() - t0),
                  flush=True)
            if done % 20 == 0:
                json.dump(mirror, open(a.out, "w"), indent=0, sort_keys=True)
        except Exception as e:
            failed += 1
            print("FAILED %s: %s" % (name, e), flush=True)
        finally:
            if os.path.exists(path):
                os.remove(path)
    json.dump(mirror, open(a.out, "w"), indent=0, sort_keys=True)
    print("done: %d uploaded, %d failed, %d in %s" % (done, failed, len(mirror), a.out))
    return 1 if failed else 0


if __name__ == "__main__":
    sys.exit(main())
