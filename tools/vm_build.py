#!/usr/bin/env python3
"""Build the firmware on the build VM (VM100, ssh host "debian-build") instead of locally.

The repo lives on the NAS (M:), where PlatformIO spends most of a build reading files over the
network (full build ~38 min, small change ~9 min). The VM keeps a copy on its own disk
(~/ratspeak, no .git) and builds there.

Each run:
  1. sends the files that changed since the last run (tracked files plus new, untracked
     files under src/ lib/ include/ partitions/ tools/ protocol/), as they are in the working
     tree, uncommitted edits included; files deleted here are deleted there;
  2. runs `pio run -e <env>` on the VM (output streamed here);
  3. copies firmware.bin back to C:/Users/MyPC/pio-build/vm/<env>/ and into the repo as
     firmware/<env>.bin + firmware/<env>.txt (source commit, sha256); --commit commits just
     those two files and pushes.
Flash from this PC with tools/flash_app.py (no local build; the units are on its USB ports).

  python tools/vm_build.py --commit            # tdeck_pro_standalone, commit + push the image
  python tools/vm_build.py -e <env> [--full]   # --full: resend every file
  python tools/vm_build.py --sync-only
"""
import argparse
import io
import json
import os
import subprocess
import sys
import tarfile

ROOT = os.path.dirname(os.path.dirname(os.path.abspath(__file__)))
HOST = os.environ.get("RS_VM_HOST", "kicad-vm")       # VM105; VM100 (debian-build) is for the map jobs only
REMOTE = "ratspeak"                      # under the VM user's home
PIO = "~/.platformio/penv/bin/pio"
STATE = os.path.join(os.environ.get("LOCALAPPDATA", os.path.expanduser("~")), "ratspeak_vm_sync.json")
OUT = os.environ.get("RS_VM_OUT", "C:/Users/MyPC/pio-build/vm105")
UNTRACKED_DIRS = ("src/", "lib/", "include/", "partitions/", "tools/", "protocol/")


def git_lines(*args):
    r = subprocess.run(["git", "-C", ROOT] + list(args), capture_output=True, text=True, check=True)
    return [l for l in r.stdout.splitlines() if l]


def ssh(cmd, **kw):
    return subprocess.run(["ssh", "-o", "BatchMode=yes", HOST, cmd], **kw)


def sync(full):
    files = set(git_lines("ls-files"))
    files |= {f for f in git_lines("ls-files", "--others", "--exclude-standard") if f.startswith(UNTRACKED_DIRS)}
    files = {f for f in files if os.path.isfile(os.path.join(ROOT, f)) and not f.startswith("firmware/")}
    try:
        old = {} if full else json.load(open(STATE))
    except (OSError, ValueError):
        old = {}
    now = {}
    for f in files:
        st = os.stat(os.path.join(ROOT, f))
        now[f] = [int(st.st_mtime), st.st_size]
    changed = sorted(f for f in files if old.get(f) != now[f])
    gone = sorted(f for f in old if f not in files)
    if changed:
        buf = io.BytesIO()
        with tarfile.open(fileobj=buf, mode="w") as tar:
            for f in changed:
                tar.add(os.path.join(ROOT, f), arcname=f)
        r = ssh("mkdir -p ~/%s && tar -xf - -C ~/%s" % (REMOTE, REMOTE), input=buf.getvalue())
        if r.returncode:
            sys.exit("sync failed")
    if gone:
        r = ssh("cd ~/%s && rm -f -- %s" % (REMOTE, " ".join("'%s'" % g.replace("'", "") for g in gone)))
        if r.returncode:
            sys.exit("delete failed")
    json.dump(now, open(STATE, "w"))
    print("[vm] sent %d changed file(s), deleted %d" % (len(changed), len(gone)))
    for f in changed[:15]:
        print("     " + f)
    if len(changed) > 15:
        print("     ...")


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("-e", "--env", default="tdeck_pro_standalone")
    ap.add_argument("--full", action="store_true", help="resend every file")
    ap.add_argument("--sync-only", action="store_true")
    ap.add_argument("--commit", action="store_true", help="commit firmware/<env>.bin + .txt and push")
    ap.add_argument("--allow-dirty", action="store_true", help="--commit even with uncommitted source changes")
    a = ap.parse_args()
    if a.commit and not a.allow_dirty:
        # A committed image says "VM build of <commit>": it must be that commit and nothing else
        # (hardening 2026-12). Commit the source first, or test-build without --commit.
        pending = git_lines("status", "--porcelain", "--untracked-files=no", "--", ".", ":!firmware")
        if pending:
            sys.exit("[vm] --commit refused: uncommitted source changes:\n" + "".join("  %s\n" % l for l in pending))
    # The setup page as served (gzip): made again here when WebPage.inc changed.
    subprocess.run([sys.executable, os.path.join(ROOT, "tools", "web_gzip.py")], check=True)
    sync(a.full)
    if a.sync_only:
        return
    # The build id (firmware console "ver", the relay list, tools/fw_versions.py): written as
    # one generated file on the VM only, so just that file recompiles.
    import time
    src = git_lines("rev-parse", "HEAD")[0]
    dirty = git_lines("status", "--porcelain", "--untracked-files=no", "--", ".", ":!firmware")
    build_id = "%s_%s%s" % (time.strftime("%Y-%m-%dT%H:%M"), src[:7], "+" if dirty else "")
    gen = 'const char* rsBuildId() { return "%s"; }\n' % build_id
    r = ssh("printf '%%s' '%s' > ~/%s/src/boards/tdeck_Pro/BuildId.gen.cpp && cd ~/%s && %s run -e %s"
            % (gen, REMOTE, REMOTE, PIO, a.env))
    if r.returncode:
        sys.exit("[vm] build FAILED")
    dst = os.path.join(OUT, a.env)
    os.makedirs(dst, exist_ok=True)
    r = subprocess.run(["scp", "-q", "-o", "BatchMode=yes",
                        "%s:%s/.pio/build/%s/firmware.bin" % (HOST, REMOTE, a.env), dst + "/firmware.bin"])
    if r.returncode:
        sys.exit("[vm] copy back failed")
    # Signed here, not on the VM: the key never leaves this PC (tools/sign_fw.py).
    sys.path.insert(0, os.path.join(ROOT, "tools"))
    import sign_fw
    if a.env == "tdeck_pro_standalone" and os.path.exists(sign_fw.KEY):
        sign_fw.sign(dst + "/firmware.bin")
    else:
        print("[vm] NOT SIGNED (no key on this PC): radios take it over USB only")
    print("[vm] firmware: %s/firmware.bin (%d bytes)" % (dst, os.path.getsize(dst + "/firmware.bin")))
    store(a.env, dst + "/firmware.bin", a.commit, build_id)


def store(env, fw, commit, build_id="?"):
    """firmware/<env>.bin + firmware/<env>.txt (source commit, sha256) in the repo, so the
    PC flashes the committed image without building (tools/flash_app.py). --commit commits
    just those two files and pushes."""
    import hashlib
    import shutil
    import time
    src = git_lines("rev-parse", "HEAD")[0]
    dirty = git_lines("status", "--porcelain", "--untracked-files=no", "--", ".", ":!firmware")
    d = os.path.join(ROOT, "firmware")
    os.makedirs(d, exist_ok=True)
    shutil.copyfile(fw, os.path.join(d, env + ".bin"))
    sha = hashlib.sha256(open(fw, "rb").read()).hexdigest()
    with open(os.path.join(d, env + ".txt"), "w", newline="\n") as f:
        f.write("build %s\n" % build_id)
        f.write("env %s\nsource %s%s\nbuilt %s on %s (tools/vm_build.py)\nsize %d\nsha256 %s\n"
                % (env, src, " + uncommitted changes" if dirty else "", time.strftime("%Y-%m-%d %H:%M"),
                   HOST, os.path.getsize(fw), sha))
        f.write("uncommitted changes in the build:\n" + ("".join("  %s\n" % l for l in dirty) or "  none\n"))
    print("[vm] firmware/%s.bin  sha256 %s" % (env, sha[:16]))
    if not commit:
        return
    paths = ["firmware/%s.bin" % env, "firmware/%s.txt" % env]
    subprocess.run(["git", "-C", ROOT, "add", "--"] + paths, check=True)
    msg = "firmware/%s.bin: VM build of %s%s\n" % (env, src[:7], " + uncommitted changes" if dirty else "")
    r = subprocess.run(["git", "-C", ROOT, "commit", "-q", "-m", msg, "--"] + paths)
    if r.returncode:
        sys.exit("[vm] commit failed (image unchanged?)")
    subprocess.run(["git", "-C", ROOT, "push", "-q", "origin", "HEAD:main"], check=True)
    print("[vm] committed and pushed: %s" % git_lines("log", "--oneline", "-1")[0])


if __name__ == "__main__":
    main()
