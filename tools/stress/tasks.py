#!/usr/bin/env python3
"""Timed random-task test: does the radio keep up with a user?

Instead of random keys (monkey.py), it runs random TASKS, each a short realistic sequence
of key presses with a time budget on every step:

  atlas     open the Atlas, pan / zoom a random number of times in random directions, close
  settings  open Settings, a random section, move down a random number of rows, back out
  contact   open Contacts, a random contact's page, back
  chat      open the Inbox, a chat, back
  markers   Atlas, the marker list, move, back
  layers    Atlas, the layers page, switch a random layer twice (back as it was), back
  library   open the Library, a file, a few pages, back
  peers     open Peers, move, back
  mapmove   Atlas, then left / right / up / down / zoom in random order; after each the map must
            have moved the right way (longitude, latitude, zoom), back to the own position, close
  setpath   Settings, then a random path down through menu pages (only rows that open a page:
            nothing is changed), and back up the same way, page by page
  sequence  3 to 6 random short actions straight after each other, as a person would (menu,
            a list, a contact, the map, Settings ...), without going home in between
  msgcheck  Inbox, a random chat opened (timed), then the radio reads back every message of that
            chat from its store (console msgstat): a message that cannot be read is a failure.
            With --fill N (simulator) the store is nearly full first: N messages in 40 chats,
            texts of 60 to 600 letters, so the oldest are already being pushed out.

Every task also has a time limit: the sum of its steps' budgets plus time to let the screen
settle. Tasks a radio cannot do (no chats, no contacts, no markers, no card) are left out and
named in the report. The energy mode is put back at the end.

Each key is sent with the console's "k" command (the same path as the keyboard) and the step
waits for the firmware's own timing line "[UI] frame ... N ms after the last key": N is what
a user waits from the key to the finished screen. A step fails when its sign (screen change,
page, log line) does not come within its budget. The run cycles through energy modes
(console pm<n>) and reports, per task and per mode, runs, failures and the step times
(median, 95th percentile, worst), plus the heap at the start and end (heartbeat).

  python tools/stress/tasks.py --minutes 10                  (simulator, realistic e-ink timing)
  python tools/stress/tasks.py --port COM3 --minutes 10      (a real unit over USB)
  python tools/stress/tasks.py --wifi TDP-1448 --minutes 10  (a real unit over WiFi: copies itself
                         to the relay machine and runs there, in the unit's current energy mode)
  options: --modes 0,1,2  --seed N  --out <folder>  --budget-scale 1.5 (looser budgets)

Simulator: RS_SIM_EXE (default sim/build/ratspeak-sim.exe); the device gets contacts, a few
chats, markers and the Library files; with --card <folder holding ratdeckpro/> that card too.
Exit 0 = no step over budget and no failure.
"""
import argparse, json, os, random, re, shutil, socket, statistics, subprocess, sys, tempfile, threading, time

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))

# Step budgets in ms (key to finished screen on the unit). --budget-scale multiplies them.
B_KEY = 2000        # a key that redraws (move, pan, zoom, back)
B_DIGIT1 = 3500     # 1 on a Settings page with 10 rows or more: it waits for a second digit
B_OPEN = 4000       # a key that opens a screen that reads storage (map, chat, library file)


class Link:
    """Console line I/O with a reader thread; serial (real unit), the WiFi remote console
    relay (on the relay's machine) or TCP (simulator)."""

    def __init__(self, port=None, tcp=None, relay=None):
        self.lines, self.lock, self.alive = [], threading.Lock(), True
        if relay:
            ctl = os.path.expanduser("~/rscon/ctl.sock")

            def conn(line):
                s = socket.socket(socket.AF_UNIX, socket.SOCK_STREAM)
                s.connect(ctl)
                s.sendall((line + "\n").encode())
                return s
            f = conn("follow " + relay)
            f.settimeout(0.2)

            def rd():
                try:
                    return f.recv(65536)
                except socket.timeout:
                    return b""

            def wr(b):
                s = conn("send %s %s" % (relay, b.decode().rstrip("\n")))
                s.settimeout(3)
                try:
                    s.recv(64)
                except socket.timeout:
                    pass
                s.close()
            self.read, self.write = rd, wr
        elif port:
            import serial
            self.ser = serial.Serial(port, 115200, timeout=0.2)
            self.read = lambda: self.ser.read(4096)
            self.write = lambda b: self.ser.write(b)
        else:
            end = time.time() + 90
            self.sock = None
            while time.time() < end and self.sock is None:
                try:
                    self.sock = socket.create_connection(("127.0.0.1", tcp), timeout=1)
                except OSError:
                    time.sleep(1)
            if not self.sock:
                raise RuntimeError("no simulator serial port")
            self.sock.settimeout(0.2)

            def rd():
                try:
                    return self.sock.recv(65536)
                except socket.timeout:
                    return b""
            self.read = rd
            self.write = lambda b: self.sock.sendall(b)
        threading.Thread(target=self._pump, daemon=True).start()

    def _pump(self):
        pend = b""
        while self.alive:
            try:
                d = self.read()
            except Exception:
                time.sleep(0.2)
                continue
            if not d:
                continue
            pend += d
            *ls, pend = pend.split(b"\n")
            with self.lock:
                for l in ls:
                    self.lines.append((time.time(), l.decode(errors="replace").rstrip("\r")))

    def mark(self):
        with self.lock:
            return len(self.lines)

    def send(self, s):
        self.write((s + "\n").encode())

    def wait(self, pat, timeout, start):
        rx = re.compile(pat)
        end = time.time() + timeout
        while time.time() < end:
            with self.lock:
                for i in range(start, len(self.lines)):
                    m = rx.search(self.lines[i][1])
                    if m:
                        return m, i + 1
            time.sleep(0.02)
        return None, start


FRAME = r"\[UI\] frame (\d+)ms .*?, (\d+) ms after the last key"


class Runner:
    def __init__(self, link, scale, log):
        self.l, self.scale, self.log = link, scale, log
        self.steps = []          # (task, mode, step, ms or None, ok)
        self.allow = 0           # ms this task may take: the budgets of its steps so far

    def frame(self, t0, st, timeout):
        """ms from this key to its frame. A frame that says it came longer after the last key
        than this key is old (a hint line clearing itself 2.5 s after the key before) is not it."""
        end = time.time() + timeout
        while time.time() < end:
            m, st = self.l.wait(FRAME, max(0.05, end - time.time()), st)
            if not m:
                return None
            if int(m.group(2)) <= (time.time() - t0) * 1000 + 200:
                return int(m.group(2))
        return None

    def ask(self, cmd, pat, timeout=3.0):
        st = self.l.mark()
        self.l.send(cmd)
        m, _ = self.l.wait(pat, timeout, st)
        return m

    def check(self, task, mode, what, ok, detail=""):
        """A step that checks what the screen shows, not how long it took."""
        self.steps.append((task, mode, what, None, bool(ok)))
        if not ok:
            self.log("   %s %s WRONG %s %s" % (task, mode, what, detail))
        return ok

    def settle(self, quiet=0.8, limit=5.0):
        """Wait until the screen is still (no frame for `quiet` s), so a late redraw of the
        previous step is not counted against this one."""
        end = time.time() + limit
        last = self.l.mark()
        still = time.time()
        while time.time() < end:
            time.sleep(0.1)
            now = self.l.mark()
            with self.l.lock:
                new_frames = any("[UI] frame" in self.l.lines[i][1] for i in range(last, now))
            last = now
            if new_frames:
                still = time.time()
            elif time.time() - still >= quiet:
                return

    def key(self, task, mode, k, sign=None, budget=B_KEY, label=None):
        """Press one key; wait for its sign (default: a frame) within the budget."""
        budget = int(budget * self.scale)
        self.allow += budget + 1000
        self.settle()
        st = self.l.mark()
        t0 = time.time()
        self.l.send("k " + k)
        ms, ok = None, True
        if sign:
            m, _ = self.l.wait(sign, budget / 1000.0 + 1.0, st)
            ok = m is not None
            ms = int((time.time() - t0) * 1000)
            f = self.frame(t0, st, 2.5)                  # the frame for that screen, if any
            if f is not None:
                ms = f
        else:
            ms = self.frame(t0, st, budget / 1000.0 + 1.0)
            ok = ms is not None
        over = ms is not None and ms > budget
        self.steps.append((task, mode, label or k, ms, ok and not over))
        if not ok or over:
            self.log("   %s %s step %s: %s (budget %d ms)" % (task, mode, label or k,
                     "no sign" if not ok else "%d ms OVER" % ms, budget))
        time.sleep(0.15)
        return ok

    def home(self):
        for _ in range(3):
            self.l.send("k ^")
            time.sleep(0.4)
        self.l.send("k I")
        time.sleep(0.8)


def tasks(r, rnd, have):
    def mapat(m):
        """(zoom, lat, lon) of the open map, or None (other coordinate format)."""
        x = r.ask("map", r"\[MAP\] open z(\d+) (?:no tiles +)?(-?\d+\.\d+),(-?\d+\.\d+)")
        return (int(x.group(1)), float(x.group(2)), float(x.group(3))) if x else None

    def mapmove(m):
        r.key("mapmove", m, "A", r"\[MAP\] open", B_OPEN, "open")
        r.settle()
        was = mapat(m)
        for _ in range(rnd.randint(2, 7)):
            k = rnd.choice("FHTVZW")
            if k in "ZW":                                     # at the last zoom nothing is drawn: check only
                r.settle()
                r.l.send("k " + k)
                time.sleep(2.2)
            else:
                r.key("mapmove", m, k, None, B_KEY, {"F": "left", "H": "right", "T": "up", "V": "down"}[k])
            now = mapat(m)
            if was and now:
                dz, dla, dlo = now[0] - was[0], now[1] - was[1], now[2] - was[2]
                ok = {"F": dlo < 0, "H": dlo > 0, "T": dla > 0, "V": dla < 0,
                      "Z": dz in (0, 1), "W": dz in (0, -1)}[k] or (dz < 0 and k in "FHTVZ")  # no map there: zoomed out
                r.check("mapmove", m, "moved " + k, ok, "%s -> %s" % (was, now))
            was = now
        if have["position"]:
            r.key("mapmove", m, "D", None, B_KEY, "own position")
        r.key("mapmove", m, "^", r"\[MAP\] closed", B_KEY, "close")

    def menu_rows():
        """(row number, title) of the rows on this Settings page that open another page."""
        st = r.l.mark()
        r.l.send("ui")
        r.l.wait(r"\[UI\] screen=", 3.0, st)
        time.sleep(0.6)
        with r.l.lock:
            ls = [l for _, l in r.l.lines[st:]]
        out = []
        for l in ls:
            x = re.search(r"\[UI\] srow \d+ (\d+) : Menu : (.+?) \|", l)
            if x and int(x.group(1)) <= 9:
                out.append((x.group(1), x.group(2)))
        return out

    def setpath(m):
        r.key("setpath", m, "M", None, B_KEY, "menu")
        r.key("setpath", m, "S", r"\[UI\] -> Settings", B_KEY, "open")
        depth = 0
        for _ in range(rnd.randint(1, 3)):
            rows = menu_rows()
            if not rows:
                break
            n, title = rnd.choice(rows)
            if not r.key("setpath", m, n, r"\[UI\] page ",
                         B_DIGIT1 if n == "1" else B_KEY, "into " + title):
                break
            depth += 1
            for _ in range(rnd.randint(0, 3)):
                r.l.send("k V")                                # on the last row nothing is drawn: not timed
                time.sleep(1.2)
        for _ in range(depth):
            r.key("setpath", m, "^", r"\[UI\] page ", B_KEY, "back up")

    def sequence(m):
        def go(k, sign, what, b=B_KEY):
            r.key("sequence", m, k, sign, b, what)
        acts = ["menu", "peers", "settings", "inbox"]
        if have["contacts"]:
            acts += ["contact", "contact"]
        if have["atlas"]:
            acts += ["map", "map"]
        last = None
        for _ in range(rnd.randint(3, 6)):
            a = rnd.choice([x for x in acts if x != last])
            last = a
            if a == "menu":
                go("M", None, "menu")
                go("^", None, "menu closed")
            elif a == "peers":
                go("P", r"\[UI\] -> Peers", "peers")
            elif a == "inbox":
                go("I", r"\[UI\] -> Inbox", "inbox")
            elif a == "contact":
                go("C", r"\[UI\] -> Contacts", "contacts")
                go("V", None, "row down")
                go("~", None, "contact page", B_OPEN)
                go("^", None, "back")
            elif a == "settings":
                go("M", None, "menu")
                go("S", r"\[UI\] -> Settings", "settings")
                go(str(rnd.choice((2, 4, 6, 9))), r"\[UI\] page ", "section")
                go("^", r"\[UI\] page ", "back")
                go("M", None, "menu")
                go("I", r"\[UI\] -> Inbox", "inbox")
            elif a == "map":
                go("A", r"\[MAP\] open", "map", B_OPEN)
                for _ in range(rnd.randint(1, 3)):
                    go(rnd.choice("FHTV"), None, "pan")
                go("^", r"\[MAP\] closed", "map closed")

    def atlas(m):
        r.key("atlas", m, "A", r"\[MAP\] open", B_OPEN, "open")
        for _ in range(rnd.randint(1, 8)):
            r.key("atlas", m, rnd.choice("TFVH"), None, B_KEY, "pan")
        r.key("atlas", m, "^", r"\[MAP\] closed", B_KEY, "close")

    def settings(m):
        r.key("settings", m, "M", None, B_KEY, "menu")
        r.key("settings", m, "S", r"\[UI\] -> Settings", B_KEY, "open")
        r.key("settings", m, str(rnd.randint(1, 9)), r"\[UI\] page ", B_KEY, "section")
        for _ in range(rnd.randint(0, 5)):
            r.key("settings", m, "V", None, B_KEY, "row down")
        r.key("settings", m, "^", r"\[UI\] page ", B_KEY, "back")

    def contact(m):
        r.key("contact", m, "C", r"\[UI\] -> Contacts", B_KEY, "open")
        for _ in range(rnd.randint(0, 3)):
            r.key("contact", m, "V", None, B_KEY, "row down")
        r.key("contact", m, "~", None, B_OPEN, "contact page")
        r.key("contact", m, "^", None, B_KEY, "back")

    def msgcheck(m):
        r.key("msgcheck", m, "I", r"\[UI\] -> Inbox", B_KEY, "inbox")
        x = r.ask("ui", r"\[UI\] screen=\w+ sel=(-?\d+) rows=(\d+)")
        rows = int(x.group(2)) if x else 0
        for _ in range(rnd.randint(0, max(0, min(rows, 12) - 1))):
            r.key("msgcheck", m, "V", None, B_KEY, "row down")
        r.key("msgcheck", m, "~", r"\[HIST\]", B_OPEN, "open chat")
        x = r.ask("ui", r"thread=([0-9a-f]{32})")
        if x:
            t0 = time.time()
            st = r.ask("msgstat " + x.group(1), r"\[STAT\] %s (\w+) in=(\d+) out=(\d+).* bad=(\d+)" % x.group(1), 30)
            took = int((time.time() - t0) * 1000)
            r.check("msgcheck", m, "every message readable", st and st.group(1) == "ok" and int(st.group(4)) == 0,
                    "msgstat: %s" % (st.group(0) if st else "no answer in 30 s"))
            if st:
                r.log("   msgcheck %s: %s messages read back in %d ms, bad %s" % (
                    x.group(1)[:8], int(st.group(2)) + int(st.group(3)), took, st.group(4)))
        else:
            r.check("msgcheck", m, "a chat is open", False)
        r.key("msgcheck", m, "^", None, B_KEY, "back")

    def chat(m):
        r.key("chat", m, "I", r"\[UI\] -> Inbox", B_KEY, "inbox")
        r.key("chat", m, "~", r"\[HIST\]", B_OPEN, "open chat")
        r.key("chat", m, "^", None, B_KEY, "back")

    def markers(m):
        r.key("markers", m, "A", r"\[MAP\] open", B_OPEN, "atlas")
        r.key("markers", m, "J", r"\[MARK\] list", B_KEY, "list")
        for _ in range(rnd.randint(0, 3)):
            r.key("markers", m, "V", None, B_KEY, "row down")
        r.key("markers", m, "^", None, B_KEY, "back")
        r.key("markers", m, "^", r"\[MAP\] closed", B_KEY, "close")

    def layers(m):
        r.key("layers", m, "A", r"\[MAP\] open", B_OPEN, "atlas")
        r.key("layers", m, "O", r"\[MAP\] layers page", B_KEY, "page")
        d = str(rnd.randint(1, 6))
        r.key("layers", m, d, r"\[MAP\] layer ", B_KEY, "switch")
        r.key("layers", m, d, r"\[MAP\] layer ", B_KEY, "switch back")
        r.key("layers", m, "^", None, B_OPEN, "map again")
        r.key("layers", m, "^", r"\[MAP\] closed", B_KEY, "close")

    def library(m):
        r.key("library", m, "M", None, B_KEY, "menu")
        r.key("library", m, "R", r"\[LIB\] \d+ files", B_OPEN, "open")
        for _ in range(rnd.randint(0, 4)):
            r.key("library", m, "V", None, B_KEY, "row down")
        r.key("library", m, "~", r"\[LIB\] open ", B_OPEN, "open file")
        for _ in range(rnd.randint(1, 4)):
            r.key("library", m, "N", None, B_OPEN, "next page")
        r.key("library", m, "^", None, B_KEY, "list")
        r.key("library", m, "^", None, B_KEY, "close")

    def peers(m):
        r.key("peers", m, "P", r"\[UI\] -> Peers", B_KEY, "open")
        # Peers opens on the last 5 min: often one row or none. Down on the last row changes
        # nothing (no frame comes), so only as many moves as there are rows below.
        x = r.ask("ui", r"\[UI\] screen=\w+ sel=(-?\d+) rows=(\d+)")
        below = max(0, int(x.group(2)) - 1 - max(0, int(x.group(1)))) if x else 0
        for _ in range(min(rnd.randint(0, 3), below)):
            r.key("peers", m, "V", None, B_KEY, "row down")
        r.key("peers", m, "I", r"\[UI\] -> Inbox", B_KEY, "leave")

    def quickreply(m):                                   # opens the list, sends nothing
        r.key("quickreply", m, "I", r"\[UI\] -> Inbox", B_KEY, "inbox")
        r.key("quickreply", m, "~", r"\[HIST\]", B_OPEN, "open chat")
        r.key("quickreply", m, "!", None, B_KEY, "MIC menu")
        r.key("quickreply", m, "Q", None, B_KEY, "quick replies")
        r.key("quickreply", m, "^", None, B_KEY, "close list")
        r.key("quickreply", m, "^", None, B_KEY, "back")

    def sos(m):                                          # a countdown, cancelled by a key
        r.settle()
        st = r.l.mark()
        r.l.send("btn hold")
        got, _ = r.l.wait(r"\[SOS\] countdown started", 3.0, st)
        if got:
            time.sleep(rnd.uniform(0.3, 2.5))
            st = r.l.mark()                              # no settle(): the countdown redraws each second
            t0 = time.time()
            r.l.send("k x")
            ok, _ = r.l.wait(r"\[SOS\] countdown cancelled \(key\)", B_KEY * r.scale / 1000.0 + 1.0, st)
            ms = int((time.time() - t0) * 1000)
            r.steps.append(("sos", m, "cancel", ms, ok is not None and ms <= B_KEY * r.scale))
        else:
            r.steps.append(("sos", m, "start", None, False))
        r.l.send("sos off")                              # never leave an SOS running
        time.sleep(0.5)

    return {"atlas": atlas, "settings": settings, "contact": contact, "chat": chat,
            "markers": markers, "layers": layers, "library": library, "peers": peers,
            "quickreply": quickreply, "sos": sos, "mapmove": mapmove, "setpath": setpath, "sequence": sequence,
            "msgcheck": msgcheck}


# What each task needs on the radio (see have in main).
NEEDS = {"atlas": "atlas", "markers": "markers", "layers": "card", "library": "library", "chat": "chats", "msgcheck": "chats",
         "quickreply": "chats", "contact": "contacts", "mapmove": "atlas", "sos": "sos"}


def pct(v, p):
    v = sorted(v)
    return v[min(len(v) - 1, int(round(p / 100.0 * (len(v) - 1))))] if v else None


def main():
    ap = argparse.ArgumentParser(description="Timed random-task test (see the top of the file).")
    ap.add_argument("--port", help="a real unit's serial port (else a simulator)")
    ap.add_argument("--wifi", help="a real unit's name: run over the WiFi remote console relay")
    ap.add_argument("--host", default="kicad-vm", help="--wifi: ssh name of the relay machine (VM105)")
    ap.add_argument("--relay", help=argparse.SUPPRESS)         # on the relay machine itself
    ap.add_argument("--only", help="only these tasks, comma separated")
    ap.add_argument("--sos", action="store_true", help="real unit: also the SOS countdown task (cancelled each time)")
    ap.add_argument("--minutes", type=float, default=10)
    ap.add_argument("--modes", default=None, help="energy modes to cycle (console pm<n>)")
    ap.add_argument("--seed", type=int, default=None)
    ap.add_argument("--budget-scale", type=float, default=1.0)
    ap.add_argument("--card", help="simulator: folder holding ratdeckpro/ for the SD card")
    ap.add_argument("--fill", type=int, default=0, help="simulator: fill the message store with N messages first")
    ap.add_argument("--out", default=os.path.join(tempfile.gettempdir(), "rs_tasks"))
    a = ap.parse_args()
    if a.wifi:                                                # hand over to the relay machine
        me = os.path.abspath(__file__).replace("\\", "/")
        subprocess.run(["scp", "-q", me, a.host + ":rscon/tasks.py"], check=True)
        args = ["--relay", a.wifi, "--minutes", str(a.minutes), "--budget-scale", str(a.budget_scale),
                "--out", "rscon/tasks_" + a.wifi]
        args += ["--seed", str(a.seed)] if a.seed is not None else []
        args += ["--only", a.only] if a.only else []
        args += ["--sos"] if a.sos else []
        rc = subprocess.run(["ssh", a.host, "python3 -u rscon/tasks.py " + " ".join(args)]).returncode
        os.makedirs(a.out, exist_ok=True)
        dst = os.path.join(a.out, "report_%s.txt" % a.wifi).replace("\\", "/")
        subprocess.run(["scp", "-q", "%s:rscon/tasks_%s/report.txt" % (a.host, a.wifi), dst])
        return rc
    seed = a.seed if a.seed is not None else int(time.time())
    rnd = random.Random(seed)
    os.makedirs(a.out, exist_ok=True)
    report = open(os.path.join(a.out, "report.txt"), "w", encoding="utf-8")

    def log(*x):
        s = " ".join(str(v) for v in x)
        print(s, flush=True)
        report.write(s + "\n")
        report.flush()

    proc = None
    if a.relay:
        link = Link(relay=a.relay)
        log("unit", a.relay, "over WiFi")
        time.sleep(1)
    elif a.port:
        link = Link(port=a.port)
        log("unit on", a.port, "(opening the port may restart it: waiting for it)")
        link.wait(r"\[BOOT\] ready", 240, 0)
        time.sleep(8)
    else:
        exe = os.environ.get("RS_SIM_EXE") or os.path.join(ROOT, "sim", "build", "ratspeak-sim.exe")
        data = os.path.join(a.out, "simdata")
        shutil.rmtree(data, ignore_errors=True)
        os.makedirs(os.path.join(data, "sd", "ratdeckpro", "library"))
        lib = os.path.join(ROOT, "tools", "sdcard", "library")
        for f in os.listdir(lib):
            shutil.copy(os.path.join(lib, f), os.path.join(data, "sd", "ratdeckpro", "library"))
        if a.card:
            shutil.copytree(os.path.join(a.card, "ratdeckpro"), os.path.join(data, "sd", "ratdeckpro"), dirs_exist_ok=True)
        open(os.path.join(data, "sim.ini"), "w").write("gps = 35.28330,-86.37000\n")
        env = dict(os.environ, QT_QPA_PLATFORM="offscreen", RS_SIM_AIR_PORT="48447",
                   QT_QPA_FONTDIR=os.path.join(os.environ.get("WINDIR", "C:\\Windows"), "Fonts"))
        proc = subprocess.Popen([exe, "--name", "tasks", "--data", data, "--serial-tcp", "5741"],   # no --fast: real e-ink timing
                                env=env, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
        link = Link(tcp=5741)
        link.wait(r"\[BOOT\] ready", 120, 0)
        time.sleep(3)
        for c in ["wiz skip", "name TASKS"] + ["contact a%d0000000000000000000000000000a%d Friend %d" % (i, i, i) for i in range(1, 7)] + \
                 ["msgfill 40 4 120", "mark new hazard 35.29000 -86.37000 test", "mark new camp 35.27500 -86.36000 tents"]:
            link.send(c)
            time.sleep(0.6)
        done, lens = 0, (60, 150, 300, 600)
        while done < a.fill:                       # nearly full: the oldest are pushed out already
            n = min(400, a.fill - done)
            st = link.mark()
            link.send("msgfill %d 40 %d 1 0 0 %d 1" % (n, lens[(done // 400) % 4], 10 + (done // 400) % 3))
            x, _ = link.wait(r"\[FILL\] saved (\d+), failed (\d+).*flash (\d+) of", 600, st)
            if not x:
                sys.exit("fill: no answer")
            done += n
            log("fill: %d of %d (%s)" % (done, a.fill, x.group(0)))
        x = r0 = None
        st = link.mark()
        link.send("msgbudget")
        x, _ = link.wait(r"\[FLASH\] message .*", 5, st)
        if a.fill:
            log("fill done: %s" % (x.group(0) if x else "?"))
        time.sleep(5)
    link.send("hb 30")
    r = Runner(link, a.budget_scale, log)
    names = ["Full", "Balanced", "Eco", "Saver"]
    x = r.ask("pw", r"mode=([A-Za-z-]+)")
    start_mode = names.index(x.group(1)) if x and x.group(1) in names else None
    real = bool(a.port or a.relay)
    if a.relay and a.modes:
        sys.exit("--wifi runs in the unit's own energy mode (Eco and Saver turn WiFi off)")
    modes = [int(m) for m in (a.modes or ("" if a.relay else "0,1,2")).split(",") if m.strip()]
    if not modes:
        modes = [start_mode if start_mode is not None else 9]
    r.home()
    if not r.ask("ui", r"\[UI\] screen="):
        sys.exit("no answer to 'ui': the radio is locked or not connected")

    # What this radio has: tasks it cannot do are left out, not counted as failures.
    r.ask("k C", r"-> Contacts", 5.0)
    time.sleep(1.5)
    x = r.ask("ui", r"\[UI\] screen=(\w+) sel=-?\d+ rows=(\d+)")
    contacts = int(x.group(2)) - 1 if x else 0
    st = link.mark()
    r.ask("k I", r"-> Inbox", 5.0)
    time.sleep(1.5)
    r.ask("k ~", r"\[HIST\]", 3.0)                           # Enter on the first row: a chat with messages?
    hist, _ = link.wait(r"\[HIST\] ([1-9]\d*) messages", 2.0, st)
    r.home()
    x = r.ask("mark", r"\[MARK\] (\d+) markers")
    marks = int(x.group(1)) if x else 0
    x = r.ask("sdls /ratdeckpro/library", r"\[SDLS\] +\d+ \S|\[SDLS\] cannot|no card")
    lib = bool(x and re.search(r"\] +\d", x.group(0)))
    x = r.ask("sdls /ratdeckpro", r"\[SDLS\] <dir> \S*(packs|maps)", 4.0)
    x = r.ask("g", r"\[GPS\] position (none|-?\d)")
    have = {"position": bool(x and x.group(1) != "none"), "contacts": contacts >= 1, "chats": bool(hist), "markers": marks > 0, "library": lib,
            "card": bool(x), "atlas": True, "sos": not real or a.sos}
    T = tasks(r, rnd, have)
    left = [n for n in T if NEEDS.get(n) and not have[NEEDS[n]]]
    if a.only:
        left = [n for n in T if n in left or n not in a.only.split(",")]
    for n in left:
        T.pop(n)
    log("on this radio:", have)
    if left:
        log("left out:", ", ".join(left))
    if not T:
        sys.exit("no task left to run")
    heap = {}
    log("seed", seed, "minutes", a.minutes, "modes", modes, "budgets: key %d ms, open %d ms (x%.1f)" % (B_KEY, B_OPEN, a.budget_scale))
    end = time.time() + a.minutes * 60
    per_mode = (a.minutes * 60) / max(1, len(modes))
    runs = []
    for m in modes:
        if m != start_mode and m != 9:
            link.send("pm%d" % m)
        time.sleep(2)
        st = link.mark()
        r.home()
        mend = min(end, time.time() + per_mode)
        while time.time() < mend:
            name = rnd.choice(list(T))
            t0 = time.time()
            n0 = len(r.steps)
            r.allow = 4000
            try:
                T[name](m)
            except Exception as e:
                log("   task", name, "error", e)
            took = time.time() - t0
            limit = r.allow + 2500 * len(r.steps[n0:]) + 5000         # + the waits for a still screen
            if took * 1000 > limit:
                r.steps.append((name, m, "whole task", int(took * 1000), False))
                log("   %s took %.0f s, limit %.0f s" % (name, took, limit / 1000))
            runs.append((name, m, took, all(s[4] for s in r.steps[n0:])))
            r.home()
        with link.lock:
            hb = [int(x.group(1)) for t, l in link.lines[st:] for x in [re.search(r"\[HB\] .*?heap=(\d+)", l)] if x]
        heap[m] = (hb[0], min(hb), hb[-1]) if hb else None
    if start_mode is not None and modes[-1] != start_mode:
        link.send("pm%d" % start_mode)                        # as it was found
    log("\n== results (step times in ms: key to finished screen) ==")
    bad = 0
    for name in T:
        for m in modes:
            st = [s for s in r.steps if s[0] == name and s[1] == m]
            if not st:
                continue
            v = [s[3] for s in st if s[3] is not None]
            fails = sum(1 for s in st if not s[4])
            bad += fails
            nr = sum(1 for x in runs if x[0] == name and x[1] == m)
            log("%-9s mode %d: %3d runs, %4d steps, %3d over budget / failed; median %s, p95 %s, worst %s" % (
                name, m, nr, len(st), fails, pct(v, 50), pct(v, 95), max(v) if v else None))
    for m in modes:
        log("mode %d heap (start, lowest, end): %s" % (m, heap.get(m)))
    slow = sorted((s for s in r.steps if s[3] is not None), key=lambda s: -s[3])[:10]
    log("slowest steps:", [(s[0], s[1], s[2], s[3]) for s in slow])
    json.dump({"seed": seed, "steps": r.steps, "runs": runs, "heap": heap}, open(os.path.join(a.out, "steps.json"), "w"))
    log("seed %d: %s" % (seed, "PASS" if bad == 0 else "FAIL: %d steps over budget or failed" % bad))
    link.alive = False
    if proc:
        proc.terminate()
    return 0 if bad == 0 else 1


if __name__ == "__main__":
    sys.exit(main())
