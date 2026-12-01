#!/usr/bin/env python3
"""Four-simulator test of docs/MyFam_YourFam.md: two families swap their groups.

    python sim\scripts\yourfam_net.py     (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

ME has YOU and MY DAD, and the group MyFam (MY DAD). YOU has ME and an own MY DAD, and an own
MyFam. Each shares MyFam with the other, who is not a member. On joining, the other radio asks
for another name (YourFam is filled in) and saves the new contact as YOUR DAD. A message to
YourFam reaches both of them, and a later share keeps the name YourFam. Exit 0 = PASS.
"""
import os, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_yourfam_net"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48471")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G


def main():
    os.makedirs(G.DATA, exist_ok=True)
    sims, h = {}, {}
    try:
        for i, (n, name) in enumerate((("me", "ME"), ("mydad", "SAM"), ("you", "YOU"), ("yourdad", "JO"))):
            s = sims[n] = G.Sim("yf_" + n, 5861 + i)
            h[n] = s.ident()
            s.send("wiz skip")
            time.sleep(1)
            s.send("name " + name)
            time.sleep(3)
        me, you = sims["me"], sims["you"]

        def s1():
            for s in sims.values():
                s.send("a")
                time.sleep(8)
            me.send("contact %s YOU" % h["you"])
            me.send("contact %s MY DAD" % h["mydad"])
            you.send("contact %s ME" % h["me"])
            you.send("contact %s MY DAD" % h["yourdad"])
            time.sleep(3)
            for s, dad in ((me, "mydad"), (you, "yourdad")):
                s.send("grp new MyFam")
                time.sleep(1)
                s.send("grp add 1 " + h[dad])
                s.ask("grp", r'\[GRP\] 1: "MyFam" #[0-9a-f]{8} 1 members', 20)
        G.step(1, "each side makes its own MyFam", s1)

        def swap(a, b, an, bn, dad, keys):
            """a shares with b (by keys: b is row 2, the one member first); b joins by keys."""
            b.mark(); a.mark()
            if keys:
                a.keys("^", "^", "C", "G", "~", "4", "V", "~")
            else:                                    # two contacts are not members now: any order
                a.send("grp share 1 " + h[bn.lower()])
            a.expect(r'\[GRP\] share "MyFam" to %s: 2 of 2 cards' % bn, 30)
            for _ in range(2):
                b.expect(r"\[MSG\] in from " + h[an.lower()] + r': "Group card: MyFam #', 240)
            time.sleep(5)
            b.send("chat " + h[an.lower()])
            time.sleep(3)
            b.mark()
            b.keys("~")
            b.expect(r'\[GRP\] joined "MyFam" #[0-9a-f]{8}: 2 members, 1 new contacts', 30)
            b.expect(r'"MyFam" is taken: asking for another name \("YourFam"\)', 10)
            b.keys("~")
            b.expect(r'\[GRP\] renamed -> "YourFam"', 10)
            b.ask("contacts", h[dad] + r" YOUR DAD", 20)
        G.step(2, "ME shares MyFam with YOU: YOU has YourFam and YOUR DAD", lambda: swap(me, you, "ME", "YOU", "mydad", True))
        G.step(3, "YOU shares MyFam with ME: ME has YourFam and YOUR DAD", lambda: swap(you, me, "YOU", "ME", "yourdad", False))

        def s4():
            me.keys("^", "^")
            for s in sims.values():
                s.mark()
            me.send("grp open 2")
            time.sleep(2)
            me.send("t:meet at noon")
            you.expect(r"\[MSG\] in from " + h["me"] + r': "meet at noon"', 300)
            sims["yourdad"].expect(r"\[MSG\] in from " + h["me"] + r': "meet at noon"', 300)
            me.ask("grp", r'\[GRP\] 1: "MyFam" #[0-9a-f]{8} 1 members', 20)     # nobody was put in
        G.step(4, "ME writes to YourFam: YOU and their dad get it; MyFam unchanged", s4)

        def s5():
            me.keys("^", "^")
            me.mark()
            you.send("grp share 1 " + h["me"])
            for _ in range(2):
                me.expect(r"\[MSG\] in from " + h["you"] + r': "Group card: MyFam #', 240)
            time.sleep(5)
            me.send("chat " + h["you"])
            time.sleep(3)
            me.mark()
            me.keys("~")
            me.expect(r'\[GRP\] updated "YourFam"', 30)
        G.step(5, "a later share updates YourFam and keeps its name", s5)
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
