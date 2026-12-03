#!/usr/bin/env python3
"""Send RatSpeak (LXMF) messages from Home Assistant, or from any script, over your own network.

Reticulum runs here, on a normal computer on the same network as the radios (the radios'
"WiFi mesh" = Reticulum AutoInterface, nothing on the internet). This computer gets its own
Reticulum identity and shows up on the radios as a contact named "Home Assistant" (--name).

Needs the Reticulum and LXMF Python packages (pip install rns lxmf), Python 3.9+.
Tested 2026-12-03 (rns 1.6.2, lxmf 1.3.2, VM on the radios' WiFi): both ways, delivery confirmed.
Use "serve": it keeps running and hears the radios' announces (they announce every few minutes);
a one-off "send" only works if the radio announces within its 30 s.

One message:
    python3 rs_send.py send <radio's address, 32 hex> "Front door opened"
    -> prints "delivered", "sent (no delivery proof)" or "failed: <why>"; exit 0 when it went out

As a small service that Home Assistant calls (keeps Reticulum running, announces itself):
    python3 rs_send.py serve --port 8787            (a token is made on first start, printed)
    curl -s -X POST http://<this computer>:8787/send \\
         -H "Authorization: Bearer <token>" -d '{"to": "<address>", "text": "hello"}'

Home Assistant (configuration.yaml):
    rest_command:
      ratspeak_send:
        url: "http://<this computer>:8787/send"
        method: POST
        headers:
          Authorization: !secret ratspeak_token        # "Bearer <token>" in secrets.yaml
        content_type: "application/json"
        payload: '{"to": "{{ to }}", "text": {{ text | tojson }}}'
    # then in an automation:  service: rest_command.ratspeak_send
    #                         data: {to: "524b9156...", text: "Garage left open"}

Files (identity, Reticulum config, token) are in ~/.ratspeak-send (--home). The radio's address
is its own LXMF address (Settings > Identity on the radio, or the 32 hex digits on its Peers row).
The first message to a radio may wait up to 30 s while this computer learns the way to it.
"""
import argparse, hmac, json, os, secrets, sys, threading, time
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

try:
    import RNS
    import LXMF
except ImportError:
    sys.exit("needs the Reticulum and LXMF packages: pip install rns lxmf")

RNS_CONFIG = """[reticulum]
  enable_transport = False
  share_instance = No
[logging]
  loglevel = 2
[interfaces]
  [[Default Interface]]
    type = AutoInterface
    enabled = yes
"""


class Sender:
    def __init__(self, home, name):
        os.makedirs(home, exist_ok=True)
        cfg = os.path.join(home, "reticulum")
        if not os.path.exists(os.path.join(cfg, "config")):
            os.makedirs(cfg, exist_ok=True)
            open(os.path.join(cfg, "config"), "w").write(RNS_CONFIG)
        # Reticulum 1.6 drops announces without a stamp (proof of work) by default; RatSpeak radios
        # do not stamp theirs (yet), so this sender would never learn the way to them. Off here.
        if hasattr(RNS.Transport, "STAMPS_ENFORCED"):
            RNS.Transport.STAMPS_ENFORCED = False
            RNS.Transport.LR_STAMPS_ENFORCED = False
        self.rns = RNS.Reticulum(configdir=cfg)
        idp = os.path.join(home, "identity")
        if os.path.exists(idp):
            self.identity = RNS.Identity.from_file(idp)
        else:
            self.identity = RNS.Identity()
            self.identity.to_file(idp)
        self.router = LXMF.LXMRouter(identity=self.identity, storagepath=os.path.join(home, "lxmf"))
        self.source = self.router.register_delivery_identity(self.identity, display_name=name)
        self.router.register_delivery_callback(lambda m: print("[in] from %s: %s" % (
            RNS.prettyhexrep(m.source_hash), m.content_as_string()), flush=True))
        self.lock = threading.Lock()
        self.announce()

    def address(self):
        return RNS.hexrep(self.source.hash, delimit=False)

    def announce(self):
        self.router.announce(self.source.hash)

    def send(self, to_hex, text, wait=60):
        """('delivered' | 'sent (no delivery proof)' | 'failed: ...', ok)"""
        to_hex = to_hex.strip().lower()
        if len(to_hex) != 32 or any(c not in "0123456789abcdef" for c in to_hex):
            return "failed: the address is 32 hex digits", False
        if not text or len(text.encode()) > 1000:
            return "failed: the text is empty or longer than 1000 bytes", False
        dest_hash = bytes.fromhex(to_hex)
        with self.lock:
            if not RNS.Transport.has_path(dest_hash):
                RNS.Transport.request_path(dest_hash)
                t0 = time.time()
                while not RNS.Transport.has_path(dest_hash) and time.time() - t0 < 30:
                    time.sleep(0.2)
            ident = RNS.Identity.recall(dest_hash)
            if not ident:
                return "failed: no way to that radio yet (is it on the same network, and announced?)", False
            dest = RNS.Destination(ident, RNS.Destination.OUT, RNS.Destination.SINGLE, "lxmf", "delivery")
            msg = LXMF.LXMessage(dest, self.source, text, title="", desired_method=LXMF.LXMessage.DIRECT)
            msg.try_propagation_on_fail = False
            self.router.handle_outbound(msg)
        t0 = time.time()
        while time.time() - t0 < wait:
            if msg.state == LXMF.LXMessage.DELIVERED:
                return "delivered", True
            if msg.state == LXMF.LXMessage.FAILED:
                return "failed: not delivered", False
            time.sleep(0.25)
        return ("sent (no delivery proof)", True) if msg.state >= LXMF.LXMessage.SENT else ("failed: timed out", False)


def serve(s, home, host, port):
    tp = os.path.join(home, "token")
    if not os.path.exists(tp):
        open(tp, "w").write(secrets.token_urlsafe(24) + "\n")
        os.chmod(tp, 0o600)
    token = open(tp).read().strip()
    print("token (Home Assistant: Authorization: Bearer <token>): %s" % token, flush=True)

    class H(BaseHTTPRequestHandler):
        def reply(self, code, obj):
            b = json.dumps(obj).encode()
            self.send_response(code)
            self.send_header("Content-Type", "application/json")
            self.send_header("Content-Length", str(len(b)))
            self.end_headers()
            self.wfile.write(b)

        def do_POST(self):
            auth = self.headers.get("Authorization", "")
            if not hmac.compare_digest(auth.encode(), ("Bearer " + token).encode()):
                return self.reply(401, {"ok": False, "error": "wrong token"})
            if self.path != "/send":
                return self.reply(404, {"ok": False, "error": "POST /send"})
            n = int(self.headers.get("Content-Length") or 0)
            if n <= 0 or n > 4096:
                return self.reply(400, {"ok": False, "error": "body missing or too long"})
            try:
                body = json.loads(self.rfile.read(n))
                to, text = str(body["to"]), str(body["text"])
            except (ValueError, KeyError, TypeError):
                return self.reply(400, {"ok": False, "error": 'JSON {"to": "<32 hex>", "text": "..."}'})
            res, ok = s.send(to, text)
            print("[send] %s: %s" % (to[:8], res), flush=True)
            self.reply(200 if ok else 502, {"ok": ok, "result": res})

        def log_message(self, *a):
            pass

    def announcer():
        while True:
            time.sleep(1800)
            s.announce()
    threading.Thread(target=announcer, daemon=True).start()
    print("listening on %s:%d, this sender's address %s" % (host, port, s.address()), flush=True)
    ThreadingHTTPServer((host, port), H).serve_forever()


def main():
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    ap.add_argument("--home", default=os.path.expanduser("~/.ratspeak-send"))
    ap.add_argument("--name", default="Home Assistant", help="the name the radios see")
    sub = ap.add_subparsers(dest="cmd", required=True)
    p = sub.add_parser("send")
    p.add_argument("to")
    p.add_argument("text")
    p = sub.add_parser("serve")
    p.add_argument("--host", default="0.0.0.0")
    p.add_argument("--port", type=int, default=8787)
    sub.add_parser("address", help="print this sender's own address")
    a = ap.parse_args()
    s = Sender(a.home, a.name)
    if a.cmd == "address":
        print(s.address())
    elif a.cmd == "send":
        time.sleep(3)                                # (the network interface comes up)
        res, ok = s.send(a.to, a.text)
        print(res)
        time.sleep(1)
        sys.exit(0 if ok else 1)
    else:
        serve(s, a.home, a.host, a.port)


if __name__ == "__main__":
    main()
