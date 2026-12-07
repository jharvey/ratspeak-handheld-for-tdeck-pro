// Setup page: see WebSetup.h.
#include "WebSetup.h"
#include "WebTcp.h"
#include "voice/ChaChaPoly.h"
#include "security/X25519.h"

#include <Arduino.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace websetup {
namespace {

// The page, gzipped (tools/web_gzip.py makes WebPageGz.inc from WebPage.inc, the file to edit).
const uint8_t kPageGz[] = {
#include "WebPageGz.inc"
};

constexpr int kConns = 4;                    // a browser opens two or three at once, some just in case
constexpr size_t kReqCap = 3072;             // a request: headers ~1 KB, body < 600 bytes
constexpr size_t kHeadCap = 512;
constexpr size_t kPlainCap = 16384;          // the state: 47 contacts, 8 groups, 30 heard radios
constexpr size_t kBodyCap = 2 * kPlainCap + 16;   // plain, then sealed
constexpr uint32_t kConnMs = 10000;          // a connection that does nothing
constexpr uint32_t kSilentMs = 1500;         // ... that never said anything, when all are taken
constexpr int kMaxWrong = 5;

struct Conn {
    int s = -1;
    uint32_t at = 0;                         // last byte either way
    char* req = nullptr;                     // kReqCap + kHeadCap + kBodyCap, PSRAM
    size_t n = 0;
    size_t headLen = 0, sent = 0, bodyLen = 0;
    const char* body = nullptr;
    char* head() const { return req + kReqCap; }
    char* scratch() const { return req + kReqCap + kHeadCap; }
};

Conn g_conn[kConns];
Handler g_h = {};
bool g_on = false;
char g_host[40] = "";
char g_code[9] = "";
bool g_login = false;
// A browser's session: the salt it was given and the keys made from it and the code.
struct Sess {
    bool used = false, live = false;
    uint8_t salt[12];
    uint8_t c2s[32], s2c[32];
    uint32_t last = 0;                       // highest record number seen
    uint32_t at = 0;                         // for making room
};
Sess g_sess[4];
int g_wrong = 0;
uint32_t g_lastUse = 0, g_changes = 0;

void dropConn(Conn& c) {
    if (c.s >= 0) webtcp::drop(c.s);
    c.s = -1;
    free(c.req);
    c.req = nullptr;
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    c = (char)tolower((unsigned char)c);
    return c >= 'a' && c <= 'f' ? c - 'a' + 10 : -1;
}

// Value of a header (name with ':'), trimmed, into out; false = not there.
bool header(const char* req, size_t headLen, const char* name, char* out, size_t cap) {
    const size_t nl = strlen(name);
    out[0] = 0;
    for (size_t i = 0; i + 2 < headLen; i++) {
        if (req[i] != '\r' || req[i + 1] != '\n') continue;
        const size_t at = i + 2;
        if (at + nl > headLen) return false;
        if (strncasecmp(req + at, name, nl)) continue;
        size_t v = at + nl, o = 0;
        while (v < headLen && (req[v] == ' ' || req[v] == '\t')) v++;
        while (v < headLen && req[v] != '\r' && req[v] != '\n') {
            if (o + 1 >= cap) return false;                  // longer than anything expected
            out[o++] = req[v++];
        }
        while (o && out[o - 1] == ' ') o--;
        out[o] = 0;
        return true;
    }
    return false;
}

size_t makeHead(char* head, size_t cap, const char* status, const char* type, size_t len, bool gz = false) {
    const int n = snprintf(head, cap,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\n%sContent-Length: %u\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "connect-src 'self'; img-src data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n",
        status, type, gz ? "Content-Encoding: gzip\r\n" : "", (unsigned)len);
    return n > 0 && (size_t)n < cap ? (size_t)n : 0;
}

}  // namespace

bool Form::get(const char* key, char* out, size_t cap) const {
    const size_t kl = strlen(key);
    out[0] = 0;
    size_t i = 0;
    while (i < len) {
        size_t end = i;
        while (end < len && body[end] != '&') end++;
        if (end - i > kl && !strncmp(body + i, key, kl) && body[i + kl] == '=') {
            size_t o = 0;
            for (size_t v = i + kl + 1; v < end && o + 1 < cap; v++) {
                char c = body[v];
                if (c == '+') c = ' ';
                else if (c == '%' && v + 2 < end && hexVal(body[v + 1]) >= 0 && hexVal(body[v + 2]) >= 0) {
                    c = (char)(hexVal(body[v + 1]) * 16 + hexVal(body[v + 2]));
                    v += 2;
                }
                if (c) out[o++] = c;
            }
            out[o] = 0;
            return true;
        }
        i = end + 1;
    }
    return false;
}

size_t answer(const char* req, size_t n, char* head, size_t headCap, const char** body, size_t* bodyLen,
              char* scratch, size_t scratchCap) {
    auto reply = [&](const char* status, const char* type, const char* b, size_t len) {
        *body = b;
        *bodyLen = len;
        return makeHead(head, headCap, status, type, len);
    };
    auto plain = [&](const char* status, const char* t) { return reply(status, "text/plain", t, strlen(t)); };
    size_t hl = 0;                                           // head length with the empty line
    for (size_t i = 0; i + 3 < n; i++)
        if (!memcmp(req + i, "\r\n\r\n", 4)) { hl = i + 4; break; }
    if (!hl) return n >= kReqCap ? plain("431 Request Header Fields Too Large", "too long") : 0;

    const bool isGet = !strncmp(req, "GET ", 4), isPost = !strncmp(req, "POST ", 5);
    if (!isGet && !isPost) return plain("405 Method Not Allowed", "no");
    const char* p = req + (isGet ? 4 : 5);
    char path[32];
    size_t pl = 0;
    while (pl + 1 < sizeof(path) && p + pl < req + hl && p[pl] != ' ' && p[pl] != '?' && p[pl] != '\r') { path[pl] = p[pl]; pl++; }
    path[pl] = 0;

    char v[48];
    if (!header(req, hl, "Host:", v, sizeof(v)) || strcasecmp(v, g_host)) return plain("421 Misdirected Request", "wrong address");
    if (isGet) {
        if (!strcmp(path, "/")) {                            // every browser takes gzip
            *body = (const char*)kPageGz;
            *bodyLen = sizeof(kPageGz);
            return makeHead(head, headCap, "200 OK", "text/html; charset=utf-8", sizeof(kPageGz), true);
        }
        return plain("404 Not Found", "not here");
    }
    size_t cl = 0;
    if (header(req, hl, "Content-Length:", v, sizeof(v))) {
        for (const char* d = v; *d; d++) {
            if (*d < '0' || *d > '9' || cl > kReqCap) return plain("400 Bad Request", "length");
            cl = cl * 10 + (size_t)(*d - '0');
        }
    }
    if (cl > kReqCap - hl || hl > kReqCap) return plain("413 Payload Too Large", "too long");
    if (n < hl + cl) return 0;
    if (strncmp(path, "/api/", 5)) return plain("404 Not Found", "not here");
    const char* what = path + 5;

    // Every call needs a header a plain form of another site cannot send.
    if (!strcmp(what, "hello")) {                        // a session: salt out, keys made
        if (!header(req, hl, "X-Rs:", v, sizeof(v))) return plain("403 Forbidden", "no");
        Sess* s = &g_sess[0];
        for (auto& x : g_sess) {                          // a free one, else the oldest not logged in
            if (!x.used) { s = &x; break; }
            if (s->live || (!x.live && (int32_t)(x.at - s->at) < 0)) s = &x;
        }
        *s = Sess{};
        s->used = true;
        s->at = millis();
        esp_fill_random(s->salt, sizeof(s->salt));
        // Key exchange (X25519): the body is the browser's public key. What is shared, with the
        // code mixed in, makes the keys: listening in gives nothing, whatever the code's length.
        uint8_t theirs[32], mine[32], pub[32], key[32], zero[64] = {}, ks[64 + 16];
        static const uint8_t kBase[32] = {9};
        bool good = cl == 64;
        for (int i = 0; good && i < 32; i++) {
            const int a = hexVal(req[hl + 2 * i]), b = hexVal(req[hl + 2 * i + 1]);
            good = a >= 0 && b >= 0;
            theirs[i] = good ? (uint8_t)(a * 16 + b) : 0;
        }
        uint8_t any = 0;
        if (good) {
            esp_fill_random(mine, sizeof(mine));
            x25519(pub, mine, kBase);
            x25519(key, mine, theirs);
            memset(mine, 0, sizeof(mine));
            for (uint8_t b : key) any |= b;
        }
        if (!good || !any) { *s = Sess{}; return plain("400 Bad Request", "key"); }
        for (int i = 0; i < 8; i++) key[i] ^= (uint8_t)g_code[i];
        chachapoly::seal(key, s->salt, nullptr, 0, zero, sizeof(zero), ks);   // its key stream
        memcpy(s->c2s, ks, 32);
        memcpy(s->s2c, ks + 32, 32);
        memset(ks, 0, sizeof(ks));
        memset(key, 0, sizeof(key));
        char hex[25], ph[65];
        for (int i = 0; i < 12; i++) snprintf(hex + 2 * i, 3, "%02x", s->salt[i]);
        for (int i = 0; i < 32; i++) snprintf(ph + 2 * i, 3, "%02x", pub[i]);
        const int m = snprintf(scratch, scratchCap, "{\"s\":\"%s\",\"p\":\"%s\"}", hex, ph);
        if (m <= 0 || (size_t)m >= scratchCap) { *s = Sess{}; return plain("500 Internal Server Error", "no room"); }
        return reply("200 OK", "application/json", scratch, (size_t)m);
    }
    if (strcmp(what, "x")) return plain("404 Not Found", "not here");
    if (!header(req, hl, "X-S:", v, sizeof(v)) || strlen(v) != 24) return plain("403 Forbidden", "no");
    Sess* s = nullptr;
    for (auto& x : g_sess) {
        char hex[25];
        for (int i = 0; i < 12; i++) snprintf(hex + 2 * i, 3, "%02x", x.salt[i]);
        if (x.used && !strcmp(hex, v)) s = &x;
    }
    if (!s) return plain("401 Unauthorized", "log in");
    if (!header(req, hl, "X-N:", v, sizeof(v))) return plain("403 Forbidden", "no");
    const unsigned long num = strtoul(v, nullptr, 10);
    if (!num || num > 0x7FFFFFFF) return plain("403 Forbidden", "no");
    if (num <= s->last) return plain("409 Conflict", "again");
    if (cl < 17 || cl > 2048 || scratchCap < kBodyCap) return plain("400 Bad Request", "length");
    uint8_t nonce[12];
    chachapoly::noiseNonce(num, nonce);
    if (g_wrong >= kMaxWrong || !chachapoly::open(s->c2s, nonce, nullptr, 0, (const uint8_t*)req + hl, cl - 16, (uint8_t*)scratch)) {
        g_wrong++;
        Serial.printf("[WEB] wrong code (%d of %d)\n", g_wrong, kMaxWrong);
        return plain("403 Forbidden", "code");
    }
    s->last = (uint32_t)num;
    if (!s->live) {                                          // logged in: the older one ends
        for (auto& x : g_sess) if (&x != s && x.live) x = Sess{};
        s->live = g_login = true;
        g_wrong = 0;
        g_changes++;
        Serial.println("[WEB] logged in");
    }
    g_lastUse = millis();
    // "what\n" and the form fields; moved up so the answer can be built from the start of scratch.
    const size_t pn = cl - 16;
    char* text = scratch + kPlainCap;
    memcpy(text, scratch, pn);
    text[pn] = 0;
    char* nl = (char*)memchr(text, '\n', pn);
    if (!nl) return plain("400 Bad Request", "form");
    *nl = 0;
    Form f;
    f.body = nl + 1;
    f.len = pn - (size_t)(nl + 1 - text);
    size_t m = 0;
    const char* err = strcmp(text, "state") ? (g_h.act ? g_h.act(text, f) : "not ready") : nullptr;
    if (err) m = (size_t)snprintf(scratch, kPlainCap, "{\"err\":\"%s\"}", err);   // (a handler must not call stop())
    else m = g_h.state ? g_h.state(scratch, kPlainCap) : 0;
    if (!m || m >= kPlainCap) return plain("500 Internal Server Error", "too much to show");
    chachapoly::seal(s->s2c, nonce, nullptr, 0, (const uint8_t*)scratch, m, (uint8_t*)scratch + kPlainCap);
    memset(scratch, 0, m);
    return reply("200 OK", "application/octet-stream", scratch + kPlainCap, m + 16);
}

bool start(const Handler& h, const char* host) {
    stop();
    if (!webtcp::serve(kPort)) return false;
    g_h = h;
    const char* o = webtcp::hostOverride();
    snprintf(g_host, sizeof(g_host), "%s", o ? o : host);
    const uint64_t r = (uint64_t)esp_random() << 32 | esp_random();
    snprintf(g_code, sizeof(g_code), "%08lu", (unsigned long)(r % 100000000ULL));
    for (auto& s : g_sess) s = Sess{};
    g_login = false;
    g_wrong = 0;
    g_lastUse = millis();
    g_on = true;
    return true;
}

void stop() {
    for (auto& c : g_conn) dropConn(c);
    webtcp::stop();
    g_on = false;
    for (auto& s : g_sess) { memset(s.c2s, 0, 32); memset(s.s2c, 0, 32); s = Sess{}; }
    g_login = false;
    memset(g_code, 0, sizeof(g_code));
}

bool running() { return g_on; }
const char* code() { return g_code; }
bool loggedIn() { return g_login; }
bool blown() { return g_wrong >= kMaxWrong; }
uint32_t lastUseMs() { return g_lastUse; }
uint32_t changes() { return g_changes; }

void tick() {
    if (!g_on) return;
    bool full = true;
    for (const auto& c : g_conn) full = full && c.s >= 0;
    for (auto& c : g_conn) {
        if (full && !c.n && millis() - c.at > kSilentMs) dropConn(c);
        if (c.s < 0) {
            c.s = webtcp::next();
            if (c.s < 0) continue;
            c.req = (char*)heap_caps_malloc(kReqCap + kHeadCap + kBodyCap, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            c.at = millis();
            c.n = c.headLen = c.sent = c.bodyLen = 0;
            c.body = nullptr;
            if (!c.req) { dropConn(c); continue; }
        }
        if (!c.headLen) {                                    // still reading the request
            const int r = c.n < kReqCap ? webtcp::get(c.s, c.req + c.n, kReqCap - c.n) : 0;
            if (r < 0) { dropConn(c); continue; }
            if (r > 0) {
                c.n += (size_t)r;
                c.at = millis();
                c.headLen = answer(c.req, c.n, c.head(), kHeadCap, &c.body, &c.bodyLen, c.scratch(), kBodyCap);
                if (c.headLen == 0 && c.n >= kReqCap) { dropConn(c); continue; }
            }
        }
        for (int burst = 0; c.headLen && burst < 6; burst++) {   // answering, a few KB per loop pass
            const bool inHead = c.sent < c.headLen;
            const char* from = inHead ? c.head() + c.sent : c.body + (c.sent - c.headLen);
            size_t left = inHead ? c.headLen - c.sent : c.headLen + c.bodyLen - c.sent;
            if (left > 1400) left = 1400;
            const int r = left ? webtcp::put(c.s, from, left) : 0;
            if (r < 0) { dropConn(c); break; }
            if (r > 0) { c.sent += (size_t)r; c.at = millis(); }
            if (c.sent >= c.headLen + c.bodyLen) { dropConn(c); break; }
            if (r == 0) break;
        }
        if (c.s >= 0 && millis() - c.at > kConnMs) dropConn(c);
    }
}

}  // namespace websetup
