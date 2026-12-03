#!/usr/bin/env python3
"""No full refresh (the black-white flash) unless the owner asks for one, 2026-12-03.

    python sim\\scripts\\no_flash.py        (from the repo root; needs sim\\build, or set
                                           RS_SIM_EXE=<path to ratspeak-sim.exe>)

After the start-up screen, the radio walks through Settings (a More group too), the Atlas,
the idle screen (twice, woken by a key) and dark / light: every panel update must be
a partial one. Then MIC asks for a full refresh, and exactly one must follow.
Exit 0 = PASS.
"""
import os, shutil, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
EXE = os.environ.get("RS_SIM_EXE") or os.path.join(ROOT, "build", "ratspeak-sim.exe")
BASE = os.path.join(tempfile.gettempdir(), "rs_no_flash")
DATA = os.path.join(BASE, "data")

SCRIPT = """expect 60000 [BOOT] ready
serial wiz skip
wait 1500
serial echo --- walk
key M
wait 800
key S
wait 800
key 9
wait 800
key 3
wait 1200
key BACK
wait 800
key BACK
wait 800
key 2
wait 1200
key BACK
wait 800
key BACK
wait 800
key M
wait 800
key A
wait 2500
key BACK
wait 1500
serial idle now
expect 5000 [IDLE] enter
wait 2500
key SPACE
wait 2000
serial idle now
expect 5000 [IDLE] enter
wait 2500
key SPACE
wait 2000
serial theme dark
wait 2000
serial theme light
wait 2000
serial echo --- mic
key MIC
wait 3000
quit
"""


def main():
    shutil.rmtree(BASE, ignore_errors=True)
    os.makedirs(DATA)
    sc = os.path.join(BASE, "s.txt")
    with open(sc, "w") as f:
        f.write(SCRIPT)
    try:
        r = subprocess.run([EXE, "--name", "noflash", "--data", DATA, "--fast", "--script", sc, "--quit"],
                           capture_output=True, text=True, errors="replace", timeout=240)
        out = r.stdout + r.stderr
    except subprocess.TimeoutExpired as e:
        out = (e.stdout or b"").decode(errors="replace") if isinstance(e.stdout, bytes) else (e.stdout or "")
        print("FAIL: simulator timed out")
        print(out[-2000:])
        return 1
    lines = out.splitlines()
    try:
        walk = next(i for i, l in enumerate(lines) if "--- walk" in l)
        mic = next(i for i, l in enumerate(lines) if "--- mic" in l)
    except StopIteration:
        print("FAIL: the script did not run through (no markers)")
        print("\n".join(lines[-40:]))
        return 1
    ok = True
    flashes = [l for l in lines[walk:mic] if "[EINK] full" in l]
    partials = [l for l in lines[walk:mic] if "[EINK] partial" in l]
    idles = [l for l in lines[walk:mic] if l.startswith("[IDLE] enter")]
    if flashes:
        ok = False
        print("FAIL: %d full refresh(es) nobody asked for:" % len(flashes))
        for i in range(walk, mic):
            if "[EINK] full" in lines[i]:
                print("   ...", " | ".join(x.strip()[:70] for x in lines[max(walk, i - 4):i + 1]))
    else:
        print("PASS walk: %d partial updates, no full refresh (idle entered %d times)" % (len(partials), len(idles)))
    if len(idles) != 2:
        ok = False
        print("FAIL: idle screen entered %d times, expected 2" % len(idles))
    after = [l for l in lines[mic:] if "[EINK] full" in l]
    if len(after) != 1:
        ok = False
        print("FAIL: MIC gave %d full refreshes, expected 1" % len(after))
    else:
        print("PASS MIC: one full refresh")
    print("ALL PASS" if ok else "FAILED")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
