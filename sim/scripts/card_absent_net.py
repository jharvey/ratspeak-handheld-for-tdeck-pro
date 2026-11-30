#!/usr/bin/env python3
"""Three-simulator test: sharing a contact who is not there.

    python sim\scripts\card_absent_net.py     (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

YOU knows MOM and DAD. MOM and DAD have never heard each other. MOM is switched off. YOU sends
DAD MOM's contact card; DAD saves it (Enter in the chat) and writes to MOM: kept, she is off.
MOM starts and announces: DAD's message reaches her by itself, and she can answer. Exit 0 = PASS.
"""
import os, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_card_absent_net"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48457")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G


def main():
    os.makedirs(G.DATA, exist_ok=True)
    sims, h = {}, {}
    try:
        def start(n, port, fresh=True):
            s = sims[n] = G.Sim("ca_" + n, port, fresh=fresh)
            h[n] = s.ident()
            if fresh:
                s.send("wiz skip")
                time.sleep(1)
                s.send("name " + n.upper())
                time.sleep(4)
            return s

        you, mom = start("you", 5821), start("mom", 5822)

        def s1():
            for s in (mom, you):
                s.send("a")
                time.sleep(8)
            you.send("contact %s MOM" % h["mom"])
            you.ask("contacts", h["mom"], 20)
            mom.close()                              # MOM is off before DAD exists
            time.sleep(3)
            dad = start("dad", 5823)
            for s in (dad, you):
                s.send("a")
                time.sleep(8)
            you.send("contact %s DAD" % h["dad"])
            dad.send("contact %s YOU" % h["you"])
            time.sleep(3)
        G.step(1, "YOU knows MOM (now off) and DAD; DAD never heard MOM", s1)
        dad = sims["dad"]

        def s2():
            def go(who):                             # list on screen: move to that radio's row
                m = you.ask("ui", r"\[UI\] row (\d+) " + h[who], 20)
                row = int(m.group(1))
                sel = int(you.ask("ui", r"\[UI\] screen=\S+ sel=(\d+)", 20).group(1))
                you.keys(*(["V"] * (row - sel) if row >= sel else ["T"] * (sel - row)))
            you.keys("^", "^", "C")                  # C, MOM, Enter, 3 (Share), DAD, Enter
            go("mom")
            you.keys("~", "3")
            go("dad")
            dad.mark()
            you.keys("~")
            dad.expect(r"Contact card: MOM", 240)
            time.sleep(8)
            dad.send("chat " + h["you"])
            time.sleep(3)
            dad.mark()
            dad.keys("~")
            dad.expect(r'\[CARD\] saved "MOM" ' + h["mom"], 20)
        G.step(2, "DAD gets MOM's card while MOM is off, and saves it", s2)

        def s3():
            dad.keys("^", "^")
            dad.send("chat " + h["mom"])
            time.sleep(3)
            dad.mark()
            dad.send("t:hello mom")
            dad.expect(r'\[HELD\] kept for MOM .*"hello mom"', 500)
        G.step(3, "DAD writes to MOM: kept, she is off", s3)

        def s4():
            m = start("mom", 5822, fresh=False)
            time.sleep(8)
            m.mark()
            dad.mark()
            m.send("a")
            m.expect(r'\[MSG\] in from ' + h["dad"] + r': "hello mom"', 300)
        G.step(4, "MOM on again: DAD's message reaches her by itself", s4)

        def s5():
            m = sims["mom"]
            m.send("chat " + h["dad"])
            time.sleep(3)
            dad.mark()
            m.send("t:hello dad")
            dad.expect(r'\[MSG\] in from ' + h["mom"] + r': "hello dad"', 300)
        G.step(5, "MOM answers DAD", s5)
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
