// Setup page: see WebSetup.h.
#include "WebSetup.h"
#include "WebTcp.h"

#include <Arduino.h>
#include <ctype.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace websetup {
namespace {

const char kPage[] =
#include "WebPage.inc"
    ;

constexpr int kConns = 4;                    // a browser opens two or three at once, some just in case
constexpr size_t kReqCap = 3072;             // a request: headers ~1 KB, body < 600 bytes
constexpr size_t kHeadCap = 512;
constexpr size_t kBodyCap = 16384;           // the state: 47 contacts, 8 groups, 30 heard radios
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
char g_pin[7] = "";
char g_token[33] = "";
int g_wrong = 0;
uint32_t g_lastUse = 0, g_changes = 0;

void dropConn(Conn& c) {
    if (c.s >= 0) webtcp::drop(c.s);
    c.s = -1;
    free(c.req);
    c.req = nullptr;
}

bool sameText(const char* a, const char* b, size_t n) {     // same time for any difference
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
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

size_t makeHead(char* head, size_t cap, const char* status, const char* type, size_t len) {
    const int n = snprintf(head, cap,
        "HTTP/1.1 %s\r\nContent-Type: %s\r\nContent-Length: %u\r\nConnection: close\r\n"
        "Cache-Control: no-store\r\nX-Content-Type-Options: nosniff\r\nReferrer-Policy: no-referrer\r\n"
        "Content-Security-Policy: default-src 'none'; style-src 'unsafe-inline'; script-src 'unsafe-inline'; "
        "connect-src 'self'; img-src data:; frame-ancestors 'none'; base-uri 'none'; form-action 'none'\r\n\r\n",
        status, type, (unsigned)len);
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
    auto json = [&](const char* err) {
        const int m = snprintf(scratch, scratchCap, "{\"err\":\"%s\"}", err);
        return reply("200 OK", "application/json", scratch, m > 0 && (size_t)m < scratchCap ? (size_t)m : 0);
    };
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
        if (!strcmp(path, "/")) return reply("200 OK", "text/html; charset=utf-8", kPage, sizeof(kPage) - 1);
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
    Form f;
    f.body = req + hl;
    f.len = cl;

    // Every call needs a header a plain form of another site cannot send.
    char tok[40] = "";
    if (!header(req, hl, "X-Token:", tok, sizeof(tok))) return plain("403 Forbidden", "no");
    if (!strcmp(what, "login")) {
        if (g_wrong >= kMaxWrong) return json("Too many wrong PINs: open the page again on the radio");
        char pinIn[12];
        f.get("pin", pinIn, sizeof(pinIn));
        if (strlen(pinIn) != 6 || !sameText(pinIn, g_pin, 6)) {
            g_wrong++;
            Serial.printf("[WEB] wrong PIN (%d of %d)\n", g_wrong, kMaxWrong);
            return json("Wrong PIN");
        }
        for (int i = 0; i < 4; i++) snprintf(g_token + 8 * i, 9, "%08lx", (unsigned long)esp_random());
        g_wrong = 0;
        g_lastUse = millis();
        g_changes++;
        Serial.println("[WEB] logged in");
        const int m = snprintf(scratch, scratchCap, "{\"token\":\"%s\"}", g_token);
        return reply("200 OK", "application/json", scratch, (size_t)m);
    }
    if (!g_token[0] || strlen(tok) != 32 || !sameText(tok, g_token, 32)) return plain("401 Unauthorized", "log in");
    g_lastUse = millis();
    if (strcmp(what, "state")) {
        const char* err = g_h.act ? g_h.act(what, f) : "not ready";
        if (err) return json(err);                           // (a handler must not call stop())
    }
    const size_t m = g_h.state ? g_h.state(scratch, scratchCap) : 0;
    if (!m) return plain("500 Internal Server Error", "too much to show");
    return reply("200 OK", "application/json", scratch, m);
}

bool start(const Handler& h, const char* host) {
    stop();
    if (!webtcp::serve(kPort)) return false;
    g_h = h;
    const char* o = webtcp::hostOverride();
    snprintf(g_host, sizeof(g_host), "%s", o ? o : host);
    snprintf(g_pin, sizeof(g_pin), "%06lu", (unsigned long)(esp_random() % 1000000UL));
    g_token[0] = 0;
    g_wrong = 0;
    g_lastUse = millis();
    g_on = true;
    return true;
}

void stop() {
    for (auto& c : g_conn) dropConn(c);
    webtcp::stop();
    g_on = false;
    memset(g_token, 0, sizeof(g_token));
    memset(g_pin, 0, sizeof(g_pin));
}

bool running() { return g_on; }
const char* pin() { return g_pin; }
bool loggedIn() { return g_token[0] != 0; }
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
