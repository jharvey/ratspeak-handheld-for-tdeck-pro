#!/usr/bin/env python3
"""Fuzz what was added in the 2026-12 hardening round: everything that reads bytes from outside.

    python3 tools/test/fuzz_new.py [target ...] [--rounds N] [--seeds DIR] [--seed N]    (Linux, g++)

Targets (default: all):
  web      the setup page's HTTP server (remote/WebSetup.cpp as it is): requests straight into
           answer(), and whole connections through tick() with a made-up network that cuts the
           bytes anywhere. Includes real sessions (key exchange, sealed records) so that what is
           behind the code is reached too, and checks that a repeated or changed record is refused.
  rec      the encrypted records of the remote console (remote/NetConsole.cpp, Conn::recv): a
           stream of sealed records, cut anywhere and damaged; nothing changed may come out.
  ota      the firmware writer's hold-back of the signature trailer (hal/SysImage.cpp otaWrite):
           any chunking must give the same image and the same trailer.
  map      the map decoders (MapView.cpp as it is): loose tiles, packs (RMP2) and layered packs
           (RMP1 / RMP3) from --seeds, damaged, then drawn.
           Seeds: a folder with ratdeckpro/maps/... and ratdeckpro/packs/... as on a card.

Built with AddressSanitizer and UndefinedBehaviourSanitizer; every outside buffer is a heap block
of exactly its size. Any memory error or undefined operation stops the run. Exit 0 = clean.
"""
import argparse, os, re, subprocess, sys, tempfile

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
B = os.path.join(ROOT, "src/boards/tdeck_Pro")


def read(rel):
    return open(os.path.join(B, rel), encoding="utf-8").read().replace("\r\n", "\n")


STUBS = {
    "Arduino.h": r'''
#pragma once
#include <stdarg.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
uint32_t millis();
inline void yield() {}
struct SerialStub {
    void printf(const char*, ...) {}
    void println(const char* = "") {}
    void print(const char*) {}
};
extern SerialStub Serial;
''',
    "esp_heap_caps.h": r'''
#pragma once
#include <stdlib.h>
#define MALLOC_CAP_SPIRAM 1
#define MALLOC_CAP_8BIT 2
#define MALLOC_CAP_INTERNAL 4
inline void* heap_caps_malloc(size_t n, int) { return malloc(n); }
inline void* heap_caps_calloc(size_t a, size_t b, int) { return calloc(a, b); }
''',
    "esp_random.h": r'''
#pragma once
#include <stddef.h>
#include <stdint.h>
uint32_t esp_random();
void esp_fill_random(void* p, size_t n);
''',
    "esp_timer.h": r'''
#pragma once
#include <stdint.h>
inline int64_t esp_timer_get_time() { return 0; }
''',
    "esp_system.h": "#pragma once\n",
}

COMMON = r'''
#include <random>
#include <string>
#include <vector>
static std::mt19937 R(SEED);
static uint32_t rnd(uint32_t n) { return n ? R() % n : 0; }
#define MUST(c) do { if (!(c)) { fprintf(stderr, "FUZZ CHECK FAILED line %d: %s\n", __LINE__, #c); abort(); } } while (0)
'''

WEB = COMMON + r'''
#include <Arduino.h>
#include <esp_random.h>
#include "remote/WebSetup.h"
#include "remote/WebTcp.h"
#include "voice/ChaChaPoly.h"
#include "security/X25519.h"
SerialStub Serial;
static uint32_t g_ms = 1000;
uint32_t millis() { return g_ms; }
uint32_t esp_random() { return R(); }
void esp_fill_random(void* p, size_t n) { for (size_t i = 0; i < n; i++) ((uint8_t*)p)[i] = (uint8_t)R(); }

// ---- a made-up network ----
struct FakeConn { std::string in; size_t at = 0; bool closeAfter = false, dropped = false; std::string out; };
static std::vector<FakeConn*> g_wait, g_live;
namespace webtcp {
bool serve(uint16_t) { return true; }
void stop() {}
const char* hostOverride() { return nullptr; }
int next() {
    if (g_wait.empty()) return -1;
    g_live.push_back(g_wait.back());
    g_wait.pop_back();
    return (int)g_live.size() - 1;
}
int get(int s, char* buf, size_t cap) {
    FakeConn& c = *g_live[s];
    MUST(!c.dropped);
    if (c.at >= c.in.size()) return c.closeAfter ? -1 : 0;
    if (!rnd(4)) return 0;
    size_t k = 1 + rnd(rnd(3) ? 2000 : 8);
    if (k > c.in.size() - c.at) k = c.in.size() - c.at;
    if (k > cap) k = cap;
    if (!k) return 0;
    char* exact = (char*)malloc(k);                          // the caller's buffer must hold k: checked by writing through
    memcpy(exact, c.in.data() + c.at, k);
    memcpy(buf, exact, k);
    free(exact);
    c.at += k;
    return (int)k;
}
int put(int s, const char* buf, size_t n) {
    FakeConn& c = *g_live[s];
    MUST(!c.dropped);
    if (!rnd(40)) return -1;
    if (!rnd(4)) return 0;
    size_t k = 1 + rnd((uint32_t)n);
    c.out.append(buf, k);                                    // reads buf[0..k): past the end is caught
    return (int)k;
}
void drop(int s) { g_live[s]->dropped = true; }
}

// ---- the app's side ----
static size_t g_stateLen = 0;
static size_t fzState(char* out, size_t cap) {
    size_t n = g_stateLen;
    if (n >= cap) return 0;
    memset(out, 'j', n);
    return n;
}
static const char* fzAct(const char* what, const websetup::Form& f) {
    static const char* keys[] = {"name", "hash", "id", "members", "n", "", "a"};
    for (const char* k : keys) {
        const size_t cap = 1 + rnd(48);
        char* o = (char*)malloc(cap);
        const bool got = f.get(k, o, cap);
        MUST(strlen(o) < cap);
        (void)got;
        free(o);
    }
    MUST(strlen(what) < 20000);
    return rnd(3) ? nullptr : "refused";
}

static const char* kHost = "192.168.1.5";
static std::string hex(const uint8_t* p, size_t n) { std::string s; char b[3]; for (size_t i = 0; i < n; i++) { snprintf(b, 3, "%02x", p[i]); s += b; } return s; }

struct Out { size_t headLen; std::string head, body; };
// One request into answer(): every buffer exactly as long as said.
static Out ask(const std::string& req, size_t scratchCap = 2 * 16384 + 16) {
    char* r = (char*)malloc(req.size() ? req.size() : 1);
    memcpy(r, req.data(), req.size());
    const size_t headCap = 512;
    char* head = (char*)malloc(headCap);
    char* scratch = (char*)malloc(scratchCap ? scratchCap : 1);
    const char* body = nullptr;
    size_t bodyLen = 0;
    Out o;
    o.headLen = websetup::answer(r, req.size(), head, headCap, &body, &bodyLen, scratch, scratchCap);
    if (o.headLen) {
        MUST(o.headLen < headCap);
        o.head.assign(head, o.headLen);
        MUST(body != nullptr || bodyLen == 0);
        o.body.assign(body ? body : "", bodyLen);            // reads every byte the server would send
    }
    free(scratch); free(head); free(r);
    return o;
}

struct Client {
    uint8_t c2s[32], s2c[32];
    std::string salt;
    uint32_t n = 0;
    bool ok = false;
};
static std::string helloReq(const uint8_t pub[32]) {
    return std::string("POST /api/hello HTTP/1.1\r\nHost: ") + kHost + "\r\nX-Rs: 1\r\nContent-Length: 64\r\n\r\n" + hex(pub, 32);
}
static Client login(bool rightCode) {
    Client c;
    uint8_t priv[32], pub[32], base[32] = {9};
    esp_fill_random(priv, 32);
    x25519(pub, priv, base);
    Out o = ask(helloReq(pub));
    if (o.head.find("200 OK") == std::string::npos) return c;
    // {"s":"<24 hex>","p":"<64 hex>"}
    MUST(o.body.size() == 6 + 24 + 7 + 64 + 2);
    c.salt = o.body.substr(6, 24);
    uint8_t salt[12], theirs[32], key[32], zero[64] = {}, ks[80];
    for (int i = 0; i < 12; i++) salt[i] = (uint8_t)strtoul(c.salt.substr(2 * i, 2).c_str(), nullptr, 16);
    for (int i = 0; i < 32; i++) theirs[i] = (uint8_t)strtoul(o.body.substr(37 + 2 * i, 2).c_str(), nullptr, 16);
    x25519(key, priv, theirs);
    const char* code = websetup::code();
    for (int i = 0; i < 8; i++) key[i] ^= (uint8_t)(rightCode ? code[i] : code[i] ^ 1);
    chachapoly::seal(key, salt, nullptr, 0, zero, 64, ks);
    memcpy(c.c2s, ks, 32);
    memcpy(c.s2c, ks + 32, 32);
    c.ok = true;
    return c;
}
static std::string callReq(Client& c, const std::string& plain, uint32_t num) {
    uint8_t nonce[12];
    chachapoly::noiseNonce(num, nonce);
    std::string sealed(plain.size() + 16, 0);
    chachapoly::seal(c.c2s, nonce, nullptr, 0, (const uint8_t*)plain.data(), plain.size(), (uint8_t*)&sealed[0]);
    return std::string("POST /api/x HTTP/1.1\r\nHost: ") + kHost + "\r\nX-S: " + c.salt + "\r\nX-N: " + std::to_string(num) +
           "\r\nContent-Length: " + std::to_string(sealed.size()) + "\r\n\r\n" + sealed;
}
static std::string junk(size_t n) { std::string s; for (size_t i = 0; i < n; i++) s += (char)R(); return s; }
static std::string formText() {
    static const char* parts[] = {"name=Dad", "&", "=", "hash=0123456789abcdef0123456789abcdef", "%", "%4", "%41", "%00", "+", "id=1",
                                  "members=1,2,3", "n=", "name", "&&", "a=b=c", "%zz", "\n", "name=%"};
    std::string s;
    for (uint32_t k = rnd(12); k; k--) {
        if (rnd(6)) s += parts[rnd(sizeof(parts) / sizeof(*parts))];
        else s += junk(rnd(40));
    }
    return s;
}
static std::string callText() {
    static const char* what[] = {"state", "contact", "contactdel", "group", "groupdel", "name", "close", "", "zzzz"};
    std::string s = rnd(8) ? what[rnd(9)] : junk(rnd(30));
    if (rnd(10)) s += "\n";
    s += formText();
    if (!rnd(30)) s += junk(rnd(2100));
    if (s.size() > 2030 && rnd(4)) s.resize(2030);
    return s;
}
static std::string mutate(std::string s) {
    static const char* bits[] = {"\r\n", "\r\n\r\n", "Host: ", "Content-Length: ", "X-N: ", "X-S: ", "X-Rs: ", "99999999999999999999", "-1", "0",
                                 " ", "\t", ":", "GET ", "POST ", "/api/x", "/api/hello", "?", "4294967296", "2147483648", "HTTP/1.1"};
    for (uint32_t k = 1 + rnd(5); k; k--) {
        switch (rnd(7)) {
            case 0: if (!s.empty()) s[rnd(s.size())] = (char)R(); break;
            case 1: if (!s.empty()) s.resize(rnd(s.size() + 1)); break;
            case 2: s.insert(rnd(s.size() + 1), rnd(rnd(8) ? 60 : 4000), (char)(32 + rnd(95))); break;
            case 3: if (!s.empty()) { size_t a = rnd(s.size()); s.erase(a, rnd(30)); } break;
            case 4: s.insert(rnd(s.size() + 1), bits[rnd(sizeof(bits) / sizeof(*bits))]); break;
            case 5: s += s.substr(0, rnd(s.size() + 1)); break;
            case 6: if (!s.empty()) s[rnd(s.size())] ^= (char)(1 << rnd(8)); break;
        }
    }
    if (s.size() > 9000) s.resize(9000);
    return s;
}
static void restart() {
    websetup::Handler h = {fzState, fzAct};
    MUST(websetup::start(h, kHost));
}
int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 200000;
    long okCalls = 0, logins = 0, refused = 0, conns = 0, replays = 0;
    restart();
    const std::string getReq = std::string("GET / HTTP/1.1\r\nHost: ") + kHost + "\r\nAccept: */*\r\n\r\n";
    for (long i = 0; i < rounds; i++) {
        g_ms += rnd(50) ? rnd(300) : rnd(30000);
        if (websetup::blown() || !rnd(2000)) restart();
        const uint32_t pick = rnd(100);
        if (pick < 10) {                                          // a real session, then calls
            Client c = login(rnd(10) != 0);
            if (!c.ok) continue;
            logins++;
            for (uint32_t k = 1 + rnd(6); k; k--) {
                g_stateLen = rnd(4) ? rnd(600) : rnd(2) ? 16383 - rnd(4) : rnd(20000);
                const std::string plain = callText();
                const uint32_t num = c.n + 1 + rnd(3);
                std::string req = callReq(c, plain, num);
                const bool whole = rnd(5) != 0;
                if (!whole) req = mutate(req);
                Out o = ask(req);
                if (o.head.find("200 OK") != std::string::npos) {
                    okCalls++;
                    c.n = num > c.n ? num : c.n;
                    if (whole) {                                  // the answer opens with the other key
                        MUST(o.body.size() >= 16);
                        std::string back(o.body.size() - 16, 0);
                        uint8_t nonce[12];
                        chachapoly::noiseNonce(num, nonce);
                        MUST(chachapoly::open(c.s2c, nonce, nullptr, 0, (const uint8_t*)o.body.data(), o.body.size() - 16, (uint8_t*)&back[0]));
                        Out again = ask(req);                     // the same record a second time: never taken
                        MUST(again.head.find("200 OK") == std::string::npos);
                        replays++;
                    }
                } else refused++;
            }
        } else if (pick < 55) {                                   // broken requests straight in
            std::string base;
            switch (rnd(4)) {
                case 0: base = getReq; break;
                case 1: { uint8_t p[32]; esp_fill_random(p, 32); if (!rnd(6)) memset(p, 0, 32); base = helloReq(p); break; }
                case 2: { Client c; c.salt = hex((const uint8_t*)junk(12).data(), 12); memset(c.c2s, 7, 32); base = callReq(c, callText(), 1 + rnd(5)); break; }
                default: base = junk(rnd(200)); break;
            }
            Out o = ask(mutate(base), rnd(10) ? 2 * 16384 + 16 : rnd(40000));
            if (o.headLen) MUST(o.head.compare(0, 9, "HTTP/1.1 ") == 0);
        } else {                                                  // whole connections through tick()
            for (uint32_t k = 1 + rnd(7); k; k--) {
                FakeConn* f = new FakeConn;
                std::string base = rnd(3) ? getReq : rnd(2) ? junk(rnd(5000)) : std::string();
                if (!rnd(3)) { uint8_t p[32]; esp_fill_random(p, 32); base = helloReq(p); }
                f->in = rnd(3) ? base : mutate(base);
                f->closeAfter = rnd(3) == 0;
                g_wait.push_back(f);
                conns++;
            }
            for (int t = 0; t < 400; t++) {
                websetup::tick();
                g_ms += rnd(20) ? rnd(40) : rnd(4000);
                bool busy = !g_wait.empty();
                for (auto* f : g_live) busy = busy || !f->dropped;
                if (!busy) break;
            }
            g_ms += 20000;                                        // whatever is left times out
            for (int t = 0; t < 8; t++) websetup::tick();
            for (auto* f : g_live) {
                MUST(f->dropped);
                if (f->in == getReq && f->out.size() > 9) MUST(f->out.compare(0, 9, "HTTP/1.1 ") == 0);
                delete f;
            }
            for (auto* f : g_wait) delete f;
            g_live.clear(); g_wait.clear();
        }
    }
    websetup::stop();
    printf("fuzz web: %ld rounds, no memory error. Logins %ld, calls taken %ld, refused %ld, repeats refused %ld, connections %ld\n",
           rounds, logins, okCalls, refused, replays, conns);
    MUST(okCalls > 0 && replays > 0);
}
'''

REC = COMMON + r'''
#include <Arduino.h>
#include "voice/ChaChaPoly.h"
SerialStub Serial;
uint32_t millis() { return 0; }
__REC__
struct FConn {
    Rec* rec = nullptr;
    std::string wire; size_t at = 0;
    int flush() { return 1; }
    int rawRecv(void* p, size_t n) {
        MUST(n > 0);
        if (at >= wire.size()) return -1;
        if (!rnd(5)) return 0;
        size_t k = 1 + rnd(rnd(3) ? (uint32_t)n : 3);
        if (k > n) k = n;
        if (k > wire.size() - at) k = wire.size() - at;
        memcpy(p, wire.data() + at, k);
        at += k;
        return (int)k;
    }
__RECV__
};
int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 200000;
    long clean = 0, cut = 0, bytes = 0;
    for (long i = 0; i < rounds; i++) {
        FConn c;
        c.rec = (Rec*)calloc(1, sizeof(Rec));
        for (int k = 0; k < 32; k++) c.rec->kRx[k] = (uint8_t)R();
        std::string plain;
        uint64_t n = 0;
        for (uint32_t k = 1 + rnd(6); k; k--) {
            const size_t len = rnd(4) ? 1 + rnd(200) : rnd(2) ? 1 + rnd(4096) : 4096 - rnd(3);
            std::string p; for (size_t j = 0; j < len; j++) p += (char)R();
            uint8_t nonce[12], head[2] = {(uint8_t)((len + 16) >> 8), (uint8_t)(len + 16)};
            chachapoly::noiseNonce(n++, nonce);
            std::string sealed(len + 16, 0);
            chachapoly::seal(c.rec->kRx, nonce, head, 2, (const uint8_t*)p.data(), len, (uint8_t*)&sealed[0]);
            c.wire.append((char*)head, 2); c.wire += sealed;
            plain += p;
        }
        const bool damage = rnd(3) != 0;
        size_t firstBad = c.wire.size();
        if (damage) {
            for (uint32_t k = 1 + rnd(3); k; k--) {
                const size_t a = rnd((uint32_t)c.wire.size());
                switch (rnd(4)) {
                    case 0: c.wire[a] ^= (char)(1 << rnd(8)); break;
                    case 1: c.wire.resize(a); break;
                    case 2: c.wire.insert(a, 1 + rnd(5000), (char)R()); break;
                    case 3: if (a + 1 < c.wire.size()) { c.wire[a] = (char)0xFF; c.wire[a + 1] = (char)0xFF; } break;
                }
                if (a < firstBad) firstBad = a;
                if (c.wire.empty()) break;
            }
        }
        std::string got;
        for (int t = 0; t < 200000; t++) {
            const size_t want = 1 + rnd(rnd(4) ? 64 : 5000);
            char* o = (char*)malloc(want);
            const int r = c.recv(o, want);
            if (r > 0) { MUST((size_t)r <= want); got.append(o, (size_t)r); }
            free(o);
            if (r < 0) break;
        }
        // Whatever came out is the start of what was sealed, never anything changed.
        MUST(got.size() <= plain.size() && !memcmp(got.data(), plain.data(), got.size()));
        if (!damage) { MUST(got == plain); clean++; } else cut++;
        bytes += (long)got.size();
        free(c.rec);
    }
    printf("fuzz rec: %ld rounds, no memory error. Clean streams %ld, damaged %ld, %ld bytes handed out, none changed\n", rounds, clean, cut, bytes);
}
'''

OTA = COMMON + r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
constexpr size_t kTrailer = __KTRAILER__;
static uint8_t* g_hold;
static size_t g_held = 0;
static int g_ota = 1;
static std::string g_out;
static bool writeThrough(const uint8_t* d, size_t n) { if (n) g_out.append((const char*)d, n); return true; }
__OTAWRITE__
int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 200000;
    for (long i = 0; i < rounds; i++) {
        g_hold = (uint8_t*)malloc(kTrailer);
        g_held = 0; g_out.clear();
        const size_t total = rnd(5) ? rnd(3000) : rnd(200);
        std::string all; for (size_t j = 0; j < total; j++) all += (char)R();
        size_t at = 0;
        while (at < total) {
            size_t k = rnd(4) ? rnd(200) : rnd(1500);
            if (k > total - at) k = total - at;
            uint8_t* d = (uint8_t*)malloc(k ? k : 1);
            memcpy(d, all.data() + at, k);
            MUST(otaWrite(d, k));
            free(d);
            at += k;
            MUST(g_held <= kTrailer);
        }
        const size_t body = total > kTrailer ? total - kTrailer : 0;
        MUST(g_held == total - body);
        MUST(g_out.size() == body && !memcmp(g_out.data(), all.data(), body));
        MUST(!memcmp(g_hold, all.data() + body, g_held));
        free(g_hold);
    }
    printf("fuzz ota: %ld rounds, no memory error; image and trailer the same for every chunking\n", rounds);
}
'''

MAP = COMMON + r'''
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <math.h>
#include "MapView.h"
static std::string g_seedDir;
static std::map<std::string, std::string> g_files;          // path as the map asks -> bytes ("" = absent)
struct Patch { std::string path; size_t at; uint8_t v; };
static std::vector<Patch> g_patch;
static std::map<std::string, size_t> g_cut;
static long g_reads = 0, g_kind[3] = {};
static const std::string& fileOf(const char* path) {
    auto it = g_files.find(path);
    if (it != g_files.end()) return it->second;
    std::string full = g_seedDir + "/ratdeckpro" + path, data;
    if (FILE* f = fopen(full.c_str(), "rb")) {
        char b[65536]; size_t n;
        while ((n = fread(b, 1, sizeof(b), f)) > 0) data.append(b, n);
        fclose(f);
    }
    return g_files[path] = data;
}
static size_t reader(const char* path, uint32_t offset, uint8_t* buf, size_t len) {
    const std::string& d = fileOf(path);
    size_t size = d.size();
    auto c = g_cut.find(path);
    if (c != g_cut.end() && c->second < size) size = c->second;
    if (offset >= size || !len) return 0;
    size_t k = size - offset < len ? size - offset : len;
    if (!rnd(400)) k = rnd((uint32_t)k + 1);                 // a short read (card busy)
    uint8_t* exact = (uint8_t*)malloc(k ? k : 1);
    memcpy(exact, d.data() + offset, k);
    for (const Patch& p : g_patch) if (p.path == path && p.at >= offset && p.at < offset + k) exact[p.at - offset] = p.v;
    memcpy(buf, exact, k);
    free(exact);
    g_reads++;
    g_kind[!strncmp(path, "/packs/", 7) ? 0 : !strncmp(path, "/maps/packs/", 12) ? 1 : 2]++;
    return k;
}
static void px(int, int, bool) {}
struct Where { int z; double x0, y0; int side; std::vector<std::string> files; };
static void tileCentre(int z, double x, double y, double& lat, double& lon) {
    const double n = pow(2.0, z);
    lon = x / n * 360.0 - 180.0;
    lat = atan(sinh(M_PI * (1 - 2 * y / n))) * 180.0 / M_PI;
}
int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 20000;
    g_seedDir = argc > 2 ? argv[2] : ".";
    // argv[3...]: "z x y path [path ...] ;" groups: a tile to look at and the files behind it
    std::vector<Where> where;
    for (int i = 3; i < argc;) {
        Where w; w.z = atoi(argv[i]); w.x0 = atof(argv[i + 1]); w.y0 = atof(argv[i + 2]); w.side = atoi(argv[i + 3]);
        i += 4;
        while (i < argc && strcmp(argv[i], ";")) w.files.push_back(argv[i++]);
        i++;
        where.push_back(w);
    }
    MUST(!where.empty());
    mapview::setReader(reader);
    long drawn = 0;
    for (long i = 0; i < rounds; i++) {
        const Where& w = where[rnd((uint32_t)where.size())];
        g_patch.clear(); g_cut.clear();
        if (rnd(12)) {
            for (uint32_t k = 1 + rnd(6); k; k--) {
                const std::string& path = w.files[rnd((uint32_t)w.files.size())];
                const size_t size = fileOf(path.c_str()).size();
                if (!size) continue;
                // mostly the head and the index, where the lengths and offsets are
                const size_t a = rnd(3) ? rnd((uint32_t)(size < 6000 ? size : 6000)) : rnd((uint32_t)size);
                switch (rnd(5)) {
                    case 0: g_patch.push_back({path, a, (uint8_t)R()}); break;
                    case 1: g_patch.push_back({path, a, (uint8_t)0xFF}); if (a + 1 < size) g_patch.push_back({path, a + 1, (uint8_t)0xFF}); break;
                    case 2: for (size_t j = 0; j < 4 && a + j < size; j++) g_patch.push_back({path, a + j, (uint8_t)(rnd(2) ? 0xFF : R())}); break;
                    case 3: g_cut[path] = rnd((uint32_t)size); break;
                    case 4: g_patch.push_back({path, a, (uint8_t)0}); break;
                }
            }
        }
        mapview::forget();
        mapview::setLayers(rnd(4) ? mapview::kLayerAll : rnd(128));
        double lat, lon;                                         // any tile of the block, anywhere in it
        tileCentre(w.z, w.x0 + rnd(w.side) + rnd(100) / 100.0, w.y0 + rnd(w.side) + rnd(100) / 100.0, lat, lon);
        mapview::open(lat, lon, true, false);
        mapview::setZoom(w.z);
        mapview::draw(px, 0, 0, 240, 224, rnd(2));
        if (!rnd(4)) { mapview::key("wasdzx"[rnd(6)], false); mapview::draw(px, 0, 0, 240, 224, false); }
        char st[64]; mapview::status(st, sizeof(st));
        mapview::close();
        drawn++;
    }
    uint32_t tiles, streams, coded, bad;
    mapview::layeredStats(tiles, streams, coded, bad);
    printf("fuzz map: %ld rounds, no memory error. %ld file reads; layered tiles %u, streams %u (coded %u), refused %u. Reads: layered packs %ld, packs %ld, loose tiles %ld\n",
           rounds, g_reads, tiles, streams, coded, bad, g_kind[0], g_kind[1], g_kind[2]);
    MUST(g_kind[0] && g_kind[1] && g_kind[2]);
    MUST(g_reads > rounds);
}
'''


def build(name, src, extra, d):
    inc = os.path.join(d, "stubs")
    os.makedirs(inc, exist_ok=True)
    for f, t in STUBS.items():
        open(os.path.join(inc, f), "w").write(t)
    cpp = os.path.join(d, name + ".cpp")
    open(cpp, "w").write(src)
    exe = os.path.join(d, name)
    cmd = ["g++", "-std=c++17", "-O1", "-g", "-w", "-fsanitize=address,undefined,float-cast-overflow",
           "-fno-sanitize-recover=all", "-I", inc, "-I", B, cpp] + extra + ["-o", exe]
    if subprocess.run(cmd).returncode:
        print("build failed:", cpp)
        sys.exit(2)
    return exe


def block(text, start, end):
    a = text.index(start)
    return text[a:text.index(end, a) + len(end)]


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("targets", nargs="*")
    ap.add_argument("--rounds", type=int, default=0)
    ap.add_argument("--seeds", default="")
    ap.add_argument("--seed", type=int, default=12345)
    a = ap.parse_args()
    todo = a.targets or ["web", "rec", "ota", "map"]
    d = tempfile.mkdtemp()
    sd = "#define SEED %d\n" % a.seed
    bad = 0
    for t in todo:
        if t == "web":
            exe = build("web", sd + WEB, [os.path.join(B, "remote/WebSetup.cpp"), os.path.join(B, "voice/ChaChaPoly.cpp"),
                                         os.path.join(B, "security/X25519.cpp")], d)
            args = [str(a.rounds or 300000)]
        elif t == "rec":
            nc = read("remote/NetConsole.cpp")
            rec = block(nc, "constexpr size_t kRecPlain", "\n};\n")
            recv = block(nc, "    int recv(void* p, size_t n) {", "\n    }\n")
            exe = build("rec", sd + REC.replace("__REC__", rec).replace("__RECV__", recv), [os.path.join(B, "voice/ChaChaPoly.cpp")], d)
            args = [str(a.rounds or 300000)]
        elif t == "ota":
            si = read("hal/SysImage.cpp")
            kt = re.search(r"constexpr size_t kTrailer = (\d+);", si).group(1)
            fn = block(si, "bool otaWrite(const uint8_t* d, size_t n) {", "\n}\n")
            exe = build("ota", sd + OTA.replace("__KTRAILER__", kt).replace("__OTAWRITE__", fn), [], d)
            args = [str(a.rounds or 2000000)]
        elif t == "map":
            if not a.seeds:
                print("map: needs --seeds DIR (a folder holding ratdeckpro/maps and ratdeckpro/packs)")
                bad = 1
                continue
            mz = os.path.join(ROOT, "sim/third_party/miniz")
            mzo = os.path.join(d, "miniz.o")
            if subprocess.run(["gcc", "-O1", "-g", "-w", "-fsanitize=address,undefined", "-c", os.path.join(mz, "miniz.c"), "-o", mzo]).returncode:
                sys.exit(2)
            exe = build("map", sd + MAP, ["-DSIMULATOR", "-I", mz, os.path.join(B, "MapView.cpp"), mzo], d)
            args = [str(a.rounds or 30000), a.seeds] + seeds_of(a.seeds)
        else:
            sys.exit("no such target: " + t)
        r = subprocess.run([exe] + args).returncode
        if r:
            print("FAILED: %s (exit %d). Source: %s" % (t, r, os.path.join(d, t + ".cpp")))
            bad = 1
    sys.exit(bad)


def seeds_of(root):
    """The tiles to look at: one per layered pack, pack and loose tile found (a few of each)."""
    out = []
    base = os.path.join(root, "ratdeckpro")
    n = 0
    for dp, _, fs in sorted(os.walk(os.path.join(base, "packs"))):          # packs/<z>/<bx>/<by>.rmp, 16x16 tiles
        for f in sorted(fs):
            if f.endswith(".rmp") and n < 6:
                z, bx = dp.replace("\\", "/").split("/")[-2:]
                by = f[:-4]
                out += [z, str(int(bx) * 16), str(int(by) * 16), "16", "/packs/%s/%s/%s.rmp" % (z, bx, by), ";"]
                n += 1
    n = 0
    for dp, _, fs in sorted(os.walk(os.path.join(base, "maps", "packs"))):  # maps/packs/<z>/<bx>_<by>.rmp, 64x64 tiles
        for f in sorted(fs):
            if f.endswith(".rmp") and n < 6:
                z = dp.replace("\\", "/").split("/")[-1]
                bx, by = f[:-4].split("_")
                out += [z, str(int(bx) * 64), str(int(by) * 64), "64", "/maps/packs/%s/%s_%s.rmp" % (z, bx, by), ";"]
                n += 1
    n = 0
    for dp, _, fs in sorted(os.walk(os.path.join(base, "maps"))):           # maps/<z>/<x>/<y>.rmt
        if "packs" in dp or "coverage" in dp:
            continue
        for f in sorted(fs):
            if f.endswith(".rmt") and n < 6:
                z, x = dp.replace("\\", "/").split("/")[-2:]
                out += [z, x, f[:-4], "1", "/maps/%s/%s/%s" % (z, x, f), ";"]
                n += 1
    return out


if __name__ == "__main__":
    main()
