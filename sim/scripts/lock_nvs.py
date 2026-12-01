#!/usr/bin/env python3
"""The lock survives blanking the settings (as over USB), in the simulator.

    python sim\\scripts\\lock_nvs.py   (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

Sets a lock password, deletes every settings file except the second copy of the password record
(on the radio: the last 4 KB of the core dump partition), restarts: still locked, the password
opens it. Then removes the password, deletes the settings again: not locked (the removal counts).
Exit 0 = PASS.
"""
import os, subprocess, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_lock_nvs"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48521")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G


def blank(data):
    n = 0
    for root, _, files in os.walk(data):
        if os.path.basename(root) != "nvs" and "nvs" not in root:
            continue
        for f in files:
            if not f.startswith("sim_spare"):
                os.remove(os.path.join(root, f))
                n += 1
    return n


def main():
    os.makedirs(G.DATA, exist_ok=True)
    box = {"s": G.Sim("ln", 5995)}

    def restart(erase):
        box["s"].close()
        time.sleep(3)
        if erase:
            n = blank(box["s"].data)
            assert n > 3, "only %d settings files found" % n
        box["s"] = G.Sim(box["s"].name, box["s"].port, False)
        time.sleep(6)

    def keys(text):
        s = box["s"]
        for k in text.split():
            s.send("k " + k)
            time.sleep(1.2)

    try:
        s = box["s"]
        s.ident()
        s.send("wiz skip")
        time.sleep(2)

        def s1():
            keys("^ ^ M S 4 2 5 tigerlily ~ tigerlily ~")
            box["s"].ask("lock", r"password=1", 20)
            restart(False)
            box["s"].ask("lock", r"locked=1 password=1", 30)
        G.step(1, "password set: locked after a restart", s1)

        def s2():
            restart(True)
            box["s"].ask("lock", r"locked=1 password=1", 30)
            # (the console takes no keys while locked: the password goes in by the keyboard)
            box["s"].close()
            time.sleep(3)
            script = os.path.join(G.DATA, "unlock.txt")
            with open(script, "w") as f:
                f.write("expect 60000 [BOOT] ready\nwait 3000\nkey Q\nwait 1500\nkey SHIFT\nwait 800\n"
                        "key Q\nwait 300\nkey ENTER\nwait 4000\nserial lock\nexpect 5000 locked=1\n"
                        "type tigerlily\nkey ENTER\nwait 5000\nserial lock\nexpect 5000 locked=0 password=1\nquit\n")
            env = dict(os.environ, QT_QPA_PLATFORM="offscreen", RS_SIM_AIR_PORT=G.AIR)
            r = subprocess.run([G.EXE, "--name", "ln", "--data", box["s"].data, "--fast", "--script", script, "--quit"],
                               env=env, capture_output=True, text=True, errors="replace", timeout=180)
            assert "[SCRIPT] PASS" in r.stdout + r.stderr, (r.stdout + r.stderr)[-600:]
            box["s"] = G.Sim("ln2", 5996)
            box["s"].ident()
        G.step(2, "settings blanked: still locked; the password opens it", s2)

        def s3():
            s = box["s"]
            s.send("wiz skip")
            time.sleep(2)
            keys("^ ^ M S 4 2 5 tigerlily ~ tigerlily ~")
            s.ask("lock", r"password=1", 20)
            keys("6 tigerlily ~")
            s.ask("lock", r"password=0", 20)
            restart(True)
            box["s"].ask("lock", r"locked=0 password=0", 30)
        G.step(3, "password removed, settings blanked: not locked", s3)
    except Exception as e:
        G.results.append((0, "setup", False, str(e)))
        print("FAIL setup:", e)
    finally:
        box["s"].close()
    ok = bool(G.results) and all(r[2] for r in G.results)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
