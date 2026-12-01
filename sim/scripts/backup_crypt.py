#!/usr/bin/env python3
"""Encrypted SD backup and restore (S.11.5), in the simulator.

    python sim\\scripts\\backup_crypt.py   (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

Makes contacts, a group and a name, backs up with a password, checks that nothing of it can be read
on the card, changes everything, restores: wrong password refused, right one brings all back; a
damaged and a cut-off file are refused before anything is wiped; a too short password; the open form
still works; another radio can restore with the password. Exit 0 = PASS.
"""
import glob, os, shutil, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_backup_crypt"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48519")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G

PW = "correct-horse"


def start(name, port, fresh):
    for _ in range(3):
        try:
            return G.Sim(name, port, fresh)
        except RuntimeError:
            time.sleep(2)
    raise RuntimeError("no start")


def run_restore(name, port):
    """The start that restores (it ends by itself with a restart)."""
    s = start(name, port, False)
    for _ in range(60):
        if s.p.poll() is not None:
            break
        time.sleep(0.5)
    time.sleep(1)
    s.close()
    time.sleep(1)


def main():
    os.makedirs(G.DATA, exist_ok=True)
    st = {}
    box = {"s": start("bk", 5991, True)}

    def again(line, fresh=False):
        """Send a line that restarts the radio; start the simulator again."""
        s = box["s"]
        s.mark()
        s.send(line)
        s.expect(r"\[RESTORE\] .* restarting", 30)
        time.sleep(3)
        s.close()
        time.sleep(1)
        run_restore("bk", 5991)
        s = box["s"] = start("bk", 5991, False)
        s.ident()

    try:
        s = box["s"]
        st["id"] = s.ident()
        s.send("wiz skip")
        time.sleep(1)
        s.send("name ZQMOM")
        s.send("contact %032x ZQ DAD" % (0x1234567890ABCDEF << 64 | 77))
        time.sleep(3)
        s.send("grp new ZQFAM")
        time.sleep(1)
        s.send("grp add 1 %032x" % (0x1234567890ABCDEF << 64 | 77))
        time.sleep(7)
        sd = os.path.join(s.data, "sd", "backups")

        def s1():
            s = box["s"]
            s.mark()
            s.send("backup short")
            s.expect(r"8 or more", 10)
            s.mark()
            s.send("backup " + PW)
            s.expect(r"\[BACKUP\] ok \(encrypted\)", 60)
            d = sorted(os.listdir(sd))
            assert len(d) == 1, d
            st["dir"] = d[0]
            files = os.listdir(os.path.join(sd, d[0]))
            assert sorted(files) == ["data.rsb", "info.txt"], files
            raw = open(os.path.join(sd, d[0], "data.rsb"), "rb").read()
            for w in (b"ZQMOM", b"ZQ DAD", b"ZQFAM", b"rs_groups", b"json", st["id"].encode()):
                assert w not in raw, w
            assert "ZQ" not in open(os.path.join(sd, d[0], "info.txt")).read()
            st["raw"] = raw
        G.step(1, "encrypted backup: one file, nothing readable in it", s1)

        def s2():
            s = box["s"]
            s.send("name OTHER")
            s.send("grp del 1")
            time.sleep(2)
            s.mark()
            s.send("restore %s wrongpassword" % st["dir"])
            s.expect(r"wrong password", 15)
            s.mark()
            s.send("restore " + st["dir"])
            s.expect(r"wrong password", 15)
            again("restore %s %s" % (st["dir"], PW))
            s = box["s"]
            assert s.ident() == st["id"]
            s.ask("grp", r'\[GRP\] 1: "ZQFAM"', 20)
            s.ask("contacts", "ZQ DAD", 20)
            s.ask("id", "name=ZQMOM", 20)
        G.step(2, "wrong password refused; the right one brings everything back", s2)

        def s3():
            s = box["s"]
            p = os.path.join(sd, st["dir"], "data.rsb")
            for what, raw in (("changed", st["raw"][:700] + bytes([st["raw"][700] ^ 1]) + st["raw"][701:]),
                              ("cut off", st["raw"][:-200]), ("empty tail", st["raw"][:-(len(st["raw"]) // 3)])):
                open(p, "wb").write(raw)
                box["s"].send("name KEEP")
                time.sleep(2)
                again("restore %s %s" % (st["dir"], PW))
                box["s"].ask("id", "name=KEEP", 20)
                box["s"].ask("grp", r'\[GRP\] 1: "ZQFAM"', 20)
            open(p, "wb").write(st["raw"])
        G.step(3, "a damaged or cut-off file is refused and nothing is lost", s3)

        def s4():
            s = box["s"]
            s.mark()
            s.send("backup")
            s.expect(r"\[BACKUP\] ok /backups", 60)
            d = [x for x in os.listdir(sd) if x != st["dir"]][0]
            assert os.path.exists(os.path.join(sd, d, "nvs.txt"))
            box["s"].send("grp del 1")
            time.sleep(2)
            again("restore " + d)
            box["s"].ask("grp", r'\[GRP\] 1: "ZQFAM"', 20)
        G.step(4, "the open form still backs up and restores", s4)

        def s5():
            box["s"].close()
            src = os.path.join(sd, st["dir"])
            t = start("bk2", 5992, True)
            t.ident()
            t.send("wiz skip")
            time.sleep(1)
            dst = os.path.join(t.data, "sd", "backups", st["dir"])
            os.makedirs(os.path.dirname(dst), exist_ok=True)
            shutil.copytree(src, dst)
            box["s"] = t
            t.mark()
            t.send("restore %s %s" % (st["dir"], PW))
            t.expect(r"\[RESTORE\] .* restarting", 30)
            time.sleep(3)
            t.close()
            time.sleep(1)
            run_restore("bk2", 5992)
            t = box["s"] = start("bk2", 5992, False)
            assert t.ident() == st["id"]
            t.ask("grp", r'\[GRP\] 1: "ZQFAM"', 20)
        G.step(5, "another radio restores it with the password", s5)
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
