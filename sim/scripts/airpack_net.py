#!/usr/bin/env python3
"""Two-simulator test: over-air text compression (S.11.8, console "airpack on|off").

    python sim\\scripts\\airpack_net.py     (from the repo root; RS_SIM_EXE=<ratspeak-sim.exe>)

1. ANN on, BOB off: ANN's text goes packed and BOB shows it as written.
2. ANN off: plain on the air, BOB shows it.
3. BOB on, ANN off: BOB's reply goes packed and ANN (option off) still reads it.
4. ANN on, but BOB as if its announce had not said it reads packed text: plain on the air.
Exit 0 = PASS.
"""
import os, sys, tempfile, time

os.environ.setdefault("RS_SIM_DATA", os.path.join(tempfile.gettempdir(), "rs_airpack_net"))
os.environ.setdefault("RS_SIM_AIR_PORT", "48455")
sys.path.insert(0, os.path.dirname(os.path.abspath(__file__)))
import groups_net as G

TEXT1 = "On my way to the trailhead, see you at the parking lot around noon"
TEXT2 = "plain text this time"
TEXT3 = "Got it, I will wait for you at the bridge near the old mill"
TEXT4 = "This one goes plain because that radio never said it can read packed text"


def main():
    os.makedirs(G.DATA, exist_ok=True)
    sims = {}
    try:
        for i, n in enumerate(("ann", "bob")):
            sims[n] = G.Sim("ap_" + n, 5731 + i)
        a, b = sims["ann"], sims["bob"]
        h = {n: s.ident() for n, s in sims.items()}
        for n, s in sims.items():
            s.send("wiz skip")
            time.sleep(1)
            s.send("name " + n.upper())
        time.sleep(4)
        for s in sims.values():
            s.send("a")
            time.sleep(5)
        time.sleep(10)
        a.send("contact %s BOB" % h["bob"])
        b.send("contact %s ANN" % h["ann"])
        time.sleep(2)

        def s1():
            a.ask("airpack on", r"\[MSG\] over-air compression on", 10)
            a.send("chat " + h["bob"])
            time.sleep(2)
            a.mark(); b.mark()
            a.send("t:" + TEXT1)
            a.expect(r"\[TX\] text packed for the air: %d -> \d+ bytes" % len(TEXT1), 60)
            b.expect(r'\[MSG\] in from ' + h["ann"] + r': "' + TEXT1 + '"', 150)
        G.step(1, "packed on the air, read as written", s1)

        def s2():
            a.ask("airpack off", r"\[MSG\] over-air compression off", 10)
            b.mark()
            a.send("t:" + TEXT2)
            b.expect(r'\[MSG\] in from ' + h["ann"] + r': "' + TEXT2 + '"', 150)
        G.step(2, "option off: plain", s2)

        def s3():
            b.ask("airpack on", r"\[MSG\] over-air compression on", 10)
            b.send("chat " + h["ann"])
            time.sleep(2)
            a.mark(); b.mark()
            b.send("t:" + TEXT3)
            b.expect(r"\[TX\] text packed for the air", 60)
            a.expect(r'\[MSG\] in from ' + h["bob"] + r': "' + TEXT3 + '"', 150)
        G.step(3, "receiver with the option off still reads a packed text", s3)

        def s4():
            a.ask("airpack peer " + h["bob"], r"\[MSG\] %s reads packed text" % h["bob"][:8], 10)
            a.ask("airpack on", r"\[MSG\] over-air compression on", 10)
            a.ask("airpack peer %s forget" % h["bob"], r"\[MSG\] %s plain text only" % h["bob"][:8], 10)
            a.send("chat " + h["bob"])
            time.sleep(2)
            a.mark(); b.mark()
            a.send("t:" + TEXT4)
            a.expect(r"\[TX\] text sent plain: that radio has not said it reads packed text", 60)
            b.expect(r'\[MSG\] in from ' + h["ann"] + r': "' + TEXT4 + '"', 150)
        G.step(4, "a radio that has not announced support gets plain text", s4)
    except Exception as e:
        G.results.append((0, "setup", False, str(e)))
        print("FAIL setup:", e, flush=True)
    finally:
        for s in sims.values():
            try:
                s.close()
            except Exception:
                pass
    bad = [r for r in G.results if not r[2]]
    print("%d of %d steps passed" % (len(G.results) - len(bad), len(G.results)))
    return 1 if bad or not G.results else 0


if __name__ == "__main__":
    sys.exit(main())
