#!/usr/bin/env python3
"""Four-simulator test of the guide's family example (docs/HowTo.md): DAD, MOM, KID1, KID2.

    python sim\scripts\myfam_net.py     (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

DAD has MOM, KID1 and KID2. KID2 has DAD, and MOM under an own name ("MAMA"). KID1 is off.
DAD makes the group MyFam with all three and shares it with KID2. KID2 joins: MOM stays MAMA,
KID1 is added. KID2 writes to the group: DAD and MOM get it. KID1 comes back: DAD shares the
group with KID1. The message KID1 missed: reported (kept or not). Exit 0 = PASS.
"""
import os, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_myfam_net"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48467")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G


def main():
    os.makedirs(G.DATA, exist_ok=True)
    sims, h = {}, {}
    try:
        def start(n, port, fresh=True):
            s = sims[n] = G.Sim("mf_" + n, port, fresh=fresh)
            h[n] = s.ident()
            if fresh:
                s.send("wiz skip")
                time.sleep(1)
                s.send("name " + n.upper())
                time.sleep(3)
            return s

        dad, mom, kid1 = start("dad", 5851), start("mom", 5852), start("kid1", 5853)

        def s1():
            for s in (mom, kid1, dad):
                s.send("a")
                time.sleep(8)
            dad.send("contact %s MOM" % h["mom"])
            dad.send("contact %s KID1" % h["kid1"])
            time.sleep(2)
            kid1.close()                               # KID1 away before KID2 is there
            time.sleep(3)
            k2 = start("kid2", 5854)
            for s in (k2, mom, dad):
                s.send("a")
                time.sleep(8)
            dad.send("contact %s KID2" % h["kid2"])
            k2.send("contact %s DAD" % h["dad"])
            k2.send("contact %s MAMA" % h["mom"])
            time.sleep(3)
        G.step(1, "DAD has everyone; KID1 off; KID2 has DAD and MAMA", s1)
        k2 = sims["kid2"]

        def s2():
            dad.send("grp new MyFam")
            for n in ("mom", "kid1", "kid2"):
                dad.send("grp add 1 " + h[n])
                time.sleep(1)
            dad.ask("grp", r'\[GRP\] 1: "MyFam" #[0-9a-f]{8} 3 members', 20)
            k2.mark(); dad.mark()
            dad.keys("^", "^", "C", "G", "~", "4")      # C, G, MyFam, Enter, 4 Share, KID2, Enter
            m = None
            names = dad.ask("grp", r"\[GRP\] 1: .*", 20)
            # the share list is the members in the group's order: MOM, KID1, KID2
            dad.keys("V", "V", "~")
            dad.expect(r'\[GRP\] share "MyFam" to KID2: 4 of 4 cards', 30)
            for _ in range(4):
                k2.expect(r"\[MSG\] in from " + h["dad"] + r': "Group card: MyFam #', 240)
            time.sleep(5)
            k2.send("chat " + h["dad"])
            time.sleep(3)
            k2.mark()
            k2.keys("~")
            k2.expect(r'\[GRP\] joined "MyFam" #[0-9a-f]{8}: 3 members, 1 new contacts', 30)
            k2.ask("contacts", h["kid1"] + r".*KID1|KID1.*" + h["kid1"], 20)
            k2.ask("contacts", h["mom"] + r".*MAMA|MAMA.*" + h["mom"], 20)
        G.step(2, "KID2 joins MyFam while KID1 is away: KID1 added, MOM stays MAMA", s2)

        def s3():
            k2.keys("^")
            dad.mark(); mom.mark(); k2.mark()
            k2.send("grp open 1")
            time.sleep(2)
            k2.send("t:dinner at six")
            dad.expect(r"\[MSG\] in from " + h["kid2"] + r': "dinner at six"', 300)
            mom.expect(r"\[MSG\] in from " + h["kid2"] + r': "dinner at six"', 300)
        G.step(3, "KID2 writes to MyFam: DAD and MOM get it", s3)

        def s4():
            time.sleep(240)                            # KID2's tries to KID1 run out
            k2.send("held")
            time.sleep(2)
            k1 = start("kid1", 5853, fresh=False)
            time.sleep(8)
            k1.mark()
            k1.send("a")
            try:
                k1.expect(r'"dinner at six"', 240)
                print("INFO: the message KID1 missed ARRIVED after KID1 came back", flush=True)
            except RuntimeError:
                print("INFO: the message KID1 missed did NOT arrive", flush=True)
            dad.mark(); k1.mark()
            dad.send("grp share 1 " + h["kid1"])
            dad.expect(r'\[GRP\] share "MyFam" to KID1: 4 of 4 cards', 30)
            for _ in range(4):
                k1.expect(r"\[MSG\] in from " + h["dad"] + r': "Group card: MyFam #', 240)
        G.step(4, "KID1 back: DAD shares MyFam with KID1", s4)
    except Exception as e:
        G.results.append((0, "setup", False, str(e)))
        print("FAIL setup:", e)
    finally:
        for s in sims.values():
            s.close()
    ok = bool(G.results) and all(r[2] for r in G.results)
    print("PASS" if ok else "FAIL")
    return 0 if ok else 1


if __name__ == "__main__":
    sys.exit(main())
