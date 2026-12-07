// Remote console over WiFi: see NetConsole.h.
#include "NetConsole.h"

#if !defined(SIMULATOR)
#include <Arduino.h>
#include <HWCDC.h>
#include <Preferences.h>
#include <esp_heap_caps.h>
#include <esp_random.h>
#include <freertos/FreeRTOS.h>
#include <freertos/task.h>
#include "voice/ChaChaPoly.h"

#include <lwip/netdb.h>
#include <lwip/sockets.h>
#include <WiFiClientSecure.h>
#include <mbedtls/md.h>
#include <mbedtls/platform.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <stdarg.h>
#include <string.h>
#include "hal/SysImage.h"
#include <esp32s3/rom/miniz.h>        // the inflater in the ESP32-S3's ROM
#include <esp32/rom/crc.h>             // crc32_le (maps over WiFi)

namespace netcon {
namespace {

// ---- settings, shared with the task -------------------------------------------------------
Cfg g_cfg;
portMUX_TYPE g_cfgMux = portMUX_INITIALIZER_UNLOCKED;
volatile uint32_t g_cfgGen = 1;          // bumped on every change: the task reconnects
volatile bool g_on = false;              // copy of g_cfg.on for the output path
volatile bool g_linkUp = false;
char g_name[32] = "?";
char g_dest[40] = "?";

// ---- output ring (oldest bytes overwritten) -----------------------------------------------
constexpr size_t kOut = 64 * 1024;          // PSRAM
uint8_t* g_out = nullptr;
size_t g_outHead = 0, g_outTail = 0;     // head = next write, tail = next send; equal = empty
volatile uint32_t g_lost = 0;            // bytes overwritten before they were sent (while connected)
volatile bool g_live = false;            // an authenticated connection is up
portMUX_TYPE g_outMux = portMUX_INITIALIZER_UNLOCKED;

// ---- input ring ---------------------------------------------------------------------------
constexpr size_t kIn = 2048;
uint8_t g_in[kIn];
size_t g_inHead = 0, g_inTail = 0;
portMUX_TYPE g_inMux = portMUX_INITIALIZER_UNLOCKED;

const char* volatile g_status = "off";
volatile uint32_t g_sentB = 0, g_connects = 0;
TaskHandle_t g_task = nullptr;
bool g_teeOn = false;

void outPush(const uint8_t* b, size_t n) {
    if (!g_on || !g_out || !b || !n || xPortInIsrContext()) return;
    // While connected, a writer (not the console task itself) waits up to 300 ms for room,
    // so a burst (a log dump) goes out at network speed instead of overwriting itself.
    // Unconnected, the ring just keeps the latest output.
    if (g_live && n < kOut / 2 && xTaskGetSchedulerState() == taskSCHEDULER_RUNNING &&
        xTaskGetCurrentTaskHandle() != g_task) {
        for (int i = 0; i < 150; i++) {
            portENTER_CRITICAL(&g_outMux);
            const size_t used = (g_outHead + kOut - g_outTail) % kOut;
            portEXIT_CRITICAL(&g_outMux);
            if (used + n < kOut - 1) break;
            vTaskDelay(pdMS_TO_TICKS(2));
        }
    }
    portENTER_CRITICAL(&g_outMux);
    for (size_t i = 0; i < n; i++) {
        g_out[g_outHead] = b[i];
        g_outHead = (g_outHead + 1) % kOut;
        if (g_outHead == g_outTail) {        // full: drop the oldest byte
            g_outTail = (g_outTail + 1) % kOut;
            if (g_live) g_lost++;
        }
    }
    portEXIT_CRITICAL(&g_outMux);
}

// Copies up to n queued output bytes without removing them.
size_t outPeek(uint8_t* dst, size_t n) {
    portENTER_CRITICAL(&g_outMux);
    size_t got = 0, t = g_outTail;
    while (got < n && t != g_outHead) { dst[got++] = g_out[t]; t = (t + 1) % kOut; }
    portEXIT_CRITICAL(&g_outMux);
    return got;
}

// Removes n sent bytes (fewer if the writer overwrote some meanwhile).
void outDrop(size_t n) {
    portENTER_CRITICAL(&g_outMux);
    while (n-- && g_outTail != g_outHead) g_outTail = (g_outTail + 1) % kOut;
    portEXIT_CRITICAL(&g_outMux);
}

void inPush(const uint8_t* b, size_t n) {
    portENTER_CRITICAL(&g_inMux);
    for (size_t i = 0; i < n; i++) {
        const size_t nx = (g_inHead + 1) % kIn;
        if (nx == g_inTail) break;           // full: the main loop is behind, drop the rest
        g_in[g_inHead] = b[i];
        g_inHead = nx;
    }
    portEXIT_CRITICAL(&g_inMux);
}

// The console's output goes through Serial (HWCDC): Print's printf / print / println reach
// write() through the object's table of virtual functions, so Serial gets this class's
// table (as hal/UsbDrive.cpp does for drive + COM port mode). The USB port still gets
// everything; the copy goes to the ring.
class NetTee : public HWCDC {
public:
    size_t write(const uint8_t* b, size_t n) override {
        const size_t r = HWCDC::write(b, n);
        outPush(b, n);
        return r;
    }
    size_t write(uint8_t ch) override { return write(&ch, 1); }
};

void teeInstall() {
    if (g_teeOn) return;
    if (!g_out) g_out = (uint8_t*)heap_caps_malloc(kOut, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!g_out) return;
    static NetTee tee;
    memcpy(static_cast<void*>(&Serial), static_cast<void*>(&tee), sizeof(void*));
    g_teeOn = true;
}

void hexOf(const uint8_t* b, size_t n, char* out) {
    static const char* d = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out[2 * i] = d[b[i] >> 4]; out[2 * i + 1] = d[b[i] & 15]; }
    out[2 * n] = 0;
}

void hmacHex(const char* key, const char* msg, char out[65]) {
    uint8_t mac[32];
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)key, strlen(key),
                    (const uint8_t*)msg, strlen(msg), mac);
    hexOf(mac, 32, out);
}

// Each radio's own console key (tools/netcon/relay.py unit_key): "u:" + the first 40 hex digits
// of HMAC(shared key, "unit-key|" + this chip's MAC). The radio keeps only that, so a key read out
// of one radio opens only its own link; the relay works every radio's key out from the shared one
// and the MAC in the greeting. A shared key given to the radio (setup, "netcon key", or kept from
// an older firmware) is turned into it at once.
void macHex(char out[13]) {
    uint8_t m[6] = {};
    esp_efuse_mac_get_default(m);
    hexOf(m, 6, out);
}
bool isUnitKey(const char* k) { return k[0] == 'u' && k[1] == ':' && strlen(k) == 42; }
void toUnitKey(char* key, size_t cap) {
    if (!key[0] || isUnitKey(key) || cap < 43) return;
    char mh[13], msg[40], h[65];
    macHex(mh);
    snprintf(msg, sizeof(msg), "unit-key|%s", mh);
    hmacHex(key, msg, h);
    snprintf(key, cap, "u:%.40s", h);
    mbedtls_platform_zeroize(h, sizeof(h));
}

bool sameText(const char* a, const char* b) {       // same time wherever they differ
    const size_t n = strlen(a);
    if (n != strlen(b)) return false;
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= (uint8_t)(a[i] ^ b[i]);
    return d == 0;
}

// Let's Encrypt roots (ISRG Root X1, valid to 2035; ISRG Root X2, to 2040): the public relay
// address (Tailscale Funnel) serves Let's Encrypt certificates.
const char kRoots[] =
    "-----BEGIN CERTIFICATE-----\n"
    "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\n"
    "-----END CERTIFICATE-----\n"
    "-----BEGIN CERTIFICATE-----\n"
    "MIICGzCCAaGgAwIBAgIQQdKd0XLq7qeAwSxs6S+HUjAKBggqhkjOPQQDAzBPMQsw\n"
    "CQYDVQQGEwJVUzEpMCcGA1UEChMgSW50ZXJuZXQgU2VjdXJpdHkgUmVzZWFyY2gg\n"
    "R3JvdXAxFTATBgNVBAMTDElTUkcgUm9vdCBYMjAeFw0yMDA5MDQwMDAwMDBaFw00\n"
    "MDA5MTcxNjAwMDBaME8xCzAJBgNVBAYTAlVTMSkwJwYDVQQKEyBJbnRlcm5ldCBT\n"
    "ZWN1cml0eSBSZXNlYXJjaCBHcm91cDEVMBMGA1UEAxMMSVNSRyBSb290IFgyMHYw\n"
    "EAYHKoZIzj0CAQYFK4EEACIDYgAEzZvVn4CDCuwJSvMWSj5cz3es3mcFDR0HttwW\n"
    "+1qLFNvicWDEukWVEYmO6gbf9yoWHKS5xcUy4APgHoIYOIvXRdgKam7mAHf7AlF9\n"
    "ItgKbppbd9/w+kHsOdx1ymgHDB/qo0IwQDAOBgNVHQ8BAf8EBAMCAQYwDwYDVR0T\n"
    "AQH/BAUwAwEB/zAdBgNVHQ4EFgQUfEKWrt5LSDv6kviejM9ti6lyN5UwCgYIKoZI\n"
    "zj0EAwMDaAAwZQIwe3lORlCEwkSHRhtFcP9Ymd70/aTSVaYgLXTWNLxBo1BfASdW\n"
    "tL4ndQavEi51mI38AjEAi/V3bNTIZargCyzuFJ0nN6T5U6VR5CmD1/iQMVtCnwr1\n"
    "/q4AaOeMSQ+2b1tbFfLn\n"
    "-----END CERTIFICATE-----\n";

char g_err[72] = "";                      // last connection failure, for the console

// TLS memory from PSRAM (internal RAM is short with WiFi on; the framework's mbedTLS
// allocates internal RAM by default). Same as ESP-IDF's "external memory" option.
void* psCalloc(size_t n, size_t sz) {
    return heap_caps_calloc_prefer(n, sz, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

// The encrypted records of one connection, after the key check ("RSCON2" / "RSFW2"): two bytes
// length (big endian, of what follows), then ChaCha20-Poly1305 ciphertext + 16-byte tag. One key
// per direction, made from the shared key and both nonces; the nonce counts up per record, the
// length is authenticated. A changed, repeated, dropped or reordered record ends the connection.
constexpr size_t kRecPlain = 1024;                  // what this side puts into one record
constexpr size_t kRecIn = 4096 + 16;                // the longest record it takes
struct Rec {
    uint8_t kTx[32], kRx[32];
    uint64_t nTx = 0, nRx = 0;
    uint8_t tx[2 + kRecPlain + 16];
    size_t txLen = 0, txAt = 0;                     // a sealed record on its way out
    uint8_t rx[2 + kRecIn];
    size_t rxLen = 0;                               // bytes of the record being received
    uint8_t in[kRecIn];
    size_t inLen = 0, inAt = 0;                     // opened text not handed out yet
};

// One connection to the relay: a plain socket (home relay) or TLS (internet relay), with the
// records above on top once `rec` is set.
struct Conn {
    int s = -1;
    WiFiClientSecure* tls = nullptr;
    Rec* rec = nullptr;
    bool open() const { return s >= 0 || tls; }

    // Pushes out what is left of the sealed record. 1 = all gone, 0 = later, -1 = broken.
    int flush() {
        while (rec && rec->txAt < rec->txLen) {
            const int w = rawSend(rec->tx + rec->txAt, rec->txLen - rec->txAt);
            if (w < 0) return -1;
            if (!w) return 0;
            rec->txAt += (size_t)w;
        }
        return 1;
    }
    // >0 bytes sent, 0 = try again later, -1 = broken
    int send(const void* p, size_t n) {
        if (!rec) return rawSend(p, n);
        const int f = flush();
        if (f <= 0) return f;
        if (n > kRecPlain) n = kRecPlain;
        if (!n) return 0;
        uint8_t nonce[12];
        chachapoly::noiseNonce(rec->nTx++, nonce);
        rec->tx[0] = (uint8_t)((n + 16) >> 8);
        rec->tx[1] = (uint8_t)(n + 16);
        chachapoly::seal(rec->kTx, nonce, rec->tx, 2, (const uint8_t*)p, n, rec->tx + 2);
        rec->txLen = 2 + n + 16;
        rec->txAt = 0;
        return flush() < 0 ? -1 : (int)n;
    }
    // >0 bytes read, 0 = nothing yet, -1 = closed or broken
    int recv(void* p, size_t n) {
        if (!rec) return rawRecv(p, n);
        if (flush() < 0) return -1;
        while (rec->inAt >= rec->inLen) {
            const size_t want = rec->rxLen < 2 ? 2 : 2 + ((size_t)rec->rx[0] << 8 | rec->rx[1]);
            if (want > sizeof(rec->rx) || (rec->rxLen >= 2 && want < 2 + 17)) return -1;
            if (rec->rxLen < want) {
                const int r = rawRecv(rec->rx + rec->rxLen, want - rec->rxLen);
                if (r <= 0) return r;
                rec->rxLen += (size_t)r;
                continue;
            }
            const size_t len = want - 2 - 16;
            uint8_t nonce[12];
            chachapoly::noiseNonce(rec->nRx++, nonce);
            if (!chachapoly::open(rec->kRx, nonce, rec->rx, 2, rec->rx + 2, len, rec->in)) {
                Serial.println("[NETCON] a changed record: connection closed");
                return -1;
            }
            rec->inLen = len;
            rec->inAt = 0;
            rec->rxLen = 0;
        }
        const size_t k = rec->inLen - rec->inAt < n ? rec->inLen - rec->inAt : n;
        memcpy(p, rec->in + rec->inAt, k);
        rec->inAt += k;
        return (int)k;
    }
    int rawSend(const void* p, size_t n) {
        if (tls) {
            if (!tls->connected()) return -1;
            const size_t w = tls->write((const uint8_t*)p, n);
            return w ? (int)w : -1;
        }
        const int w = ::send(s, p, n, MSG_DONTWAIT);
        if (w >= 0) return w;
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    }
    int rawRecv(void* p, size_t n) {
        if (tls) {
            const int a = tls->available();
            if (a > 0) {
                const int r = tls->read((uint8_t*)p, n < (size_t)a ? n : (size_t)a);
                return r > 0 ? r : 0;
            }
            return tls->connected() ? 0 : -1;
        }
        const int r = ::recv(s, p, n, MSG_DONTWAIT);
        if (r > 0) return r;
        if (r == 0) return -1;
        return (errno == EAGAIN || errno == EWOULDBLOCK) ? 0 : -1;
    }
    void close() {
        if (tls) { tls->stop(); delete tls; tls = nullptr; }
        if (s >= 0) { ::close(s); s = -1; }
        if (rec) {
            mbedtls_platform_zeroize(rec, sizeof(*rec));
            free(rec);
            rec = nullptr;
        }
    }
};

bool sendAll(Conn& c, const char* p, size_t n, uint32_t ms) {
    const uint32_t t0 = millis();
    while (n) {
        const int w = c.send(p, n);
        if (w > 0) { p += w; n -= w; continue; }
        if (w < 0 || millis() - t0 > ms) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
    for (;;) {                                      // the last record
        const int f = c.flush();
        if (f) return f > 0;
        if (millis() - t0 > ms) return false;
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}

// One text line (without the newline), waiting up to ms.
bool recvLine(Conn& c, char* out, size_t cap, uint32_t ms) {
    const uint32_t t0 = millis();
    size_t n = 0;
    while (millis() - t0 < ms) {
        char ch;
        const int r = c.recv(&ch, 1);
        if (r == 1) {
            if (ch == '\n') { out[n] = 0; if (n && out[n - 1] == '\r') out[n - 1] = 0; return true; }
            if (n + 1 < cap) out[n++] = ch;
            continue;
        }
        if (r < 0) return false;
        vTaskDelay(pdMS_TO_TICKS(20));
    }
    return false;
}

// Home relay: plain TCP, short timeout (it either answers at once or is not on this network).
int dialPlain(const Cfg& c) {
    char port[8];
    snprintf(port, sizeof(port), "%u", (unsigned)c.port);
    addrinfo hints = {}, *res = nullptr;
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    if (getaddrinfo(c.host, port, &hints, &res) != 0 || !res) { snprintf(g_err, sizeof(g_err), "home relay: host not found"); return -1; }
    const int s = socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (s < 0) { freeaddrinfo(res); snprintf(g_err, sizeof(g_err), "no socket"); return -1; }
    fcntl(s, F_SETFL, fcntl(s, F_GETFL, 0) | O_NONBLOCK);
    const int r = connect(s, res->ai_addr, res->ai_addrlen);
    freeaddrinfo(res);
    if (r < 0 && errno != EINPROGRESS) { close(s); snprintf(g_err, sizeof(g_err), "home relay not reachable"); return -1; }
    fd_set w;
    FD_ZERO(&w);
    FD_SET(s, &w);
    timeval tv = {3, 0};
    int err = 0;
    socklen_t el = sizeof(err);
    if (select(s + 1, nullptr, &w, nullptr, &tv) <= 0 || getsockopt(s, SOL_SOCKET, SO_ERROR, &err, &el) < 0 || err) {
        close(s);
        snprintf(g_err, sizeof(g_err), "home relay not reachable");
        return -1;
    }
    int one = 1, idle = 20, intvl = 5, cnt = 3;
    setsockopt(s, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    setsockopt(s, IPPROTO_TCP, TCP_KEEPIDLE, &idle, sizeof(idle));
    setsockopt(s, IPPROTO_TCP, TCP_KEEPINTVL, &intvl, sizeof(intvl));
    setsockopt(s, IPPROTO_TCP, TCP_KEEPCNT, &cnt, sizeof(cnt));
    setsockopt(s, IPPROTO_TCP, TCP_NODELAY, &one, sizeof(one));
    return s;
}

// Internet relay: TLS to "host[:port]", certificate checked against the Let's Encrypt roots.
bool dialTls(Conn& c, const char* pub) {
    static bool memSet = false;
    if (!memSet) { mbedtls_platform_set_calloc_free(psCalloc, free); memSet = true; }
    char host[64];
    strlcpy(host, pub, sizeof(host));
    uint16_t port = 443;
    char* colon = strrchr(host, ':');
    if (colon) { port = (uint16_t)atoi(colon + 1); *colon = 0; }
    auto* t = new WiFiClientSecure();
    t->setCACert(kRoots);
    t->setHandshakeTimeout(30);
    const uint32_t t0 = millis();
    if (!t->connect(host, port, 15000)) {
        char e[48] = "";
        t->lastError(e, sizeof(e));
        snprintf(g_err, sizeof(g_err), "internet relay: %s", e[0] ? e : "not reachable");
        t->stop();
        delete t;
        return false;
    }
    Serial.printf("[NETCON] TLS to %s:%u in %lu ms (internal RAM free %u)\n", host, (unsigned)port,
                  (unsigned long)(millis() - t0), (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL));
    c.tls = t;
    return true;
}

// Greeting and key check both ways. false = closed (g_err says why).
}  // namespace (reopened below)
}  // namespace netcon
const char* rsBuildId();                     // StandaloneApp.cpp / BuildId.gen.cpp
namespace netcon {
namespace {
void recKey(const char* key, const char* dir, const char* word, const char* nu, const char* nr, uint8_t out[32]) {
    char msg[128];
    snprintf(msg, sizeof(msg), "key|%s|%s|%s|%s", dir, word, nu, nr);
    mbedtls_md_hmac(mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), (const uint8_t*)key, strlen(key),
                    (const uint8_t*)msg, strlen(msg), out);
}

// The keys are only known to the two ends, and everything the greeting said is in the check, so
// nobody on the way can change it or ask for the older unencrypted form (not spoken any more).
bool handshake(Conn& s, const Cfg& c, const char* word0 = "RSCON2") {
    // With this radio's own key: RSCON3 / RSFW3 and the MAC as a sixth word (and in the check).
    const bool own = isUnitKey(c.key);
    char word[8], mh[13] = "";
    strlcpy(word, word0, sizeof(word));
    if (own) { word[strlen(word) - 1] = '3'; macHex(mh); }
    uint8_t rnd[16];
    esp_fill_random(rnd, sizeof(rnd));
    char nu[33], line[220], msg[300], want[65];
    hexOf(rnd, sizeof(rnd), nu);
    char name[32], dest[40];
    portENTER_CRITICAL(&g_cfgMux);
    strlcpy(name, g_name, sizeof(name));
    strlcpy(dest, g_dest, sizeof(dest));
    portEXIT_CRITICAL(&g_cfgMux);
    for (char* p = name; *p; p++) if (*p == ' ') *p = '_';
    // The fifth word, the firmware build, lets the relay list what each unit runs.
    snprintf(line, sizeof(line), "%s %s %s %s %s%s%s\n", word, name, dest, nu, rsBuildId(), own ? " " : "", mh);
    if (!sendAll(s, line, strlen(line), 5000)) { snprintf(g_err, sizeof(g_err), "relay closed"); return false; }
    if (!recvLine(s, line, sizeof(line), 10000)) { snprintf(g_err, sizeof(g_err), "relay did not answer"); return false; }
    char hello[200];
    snprintf(hello, sizeof(hello), "%s|%s|%s|%s%s%s", word, name, dest, rsBuildId(), own ? "|" : "", mh);
    char nr[40] = "", mac[80] = "";
    if (sscanf(line, "AUTH2 %39s %79s", nr, mac) != 2 || strlen(nr) != 32) { snprintf(g_err, sizeof(g_err), "relay refused"); return false; }
    snprintf(msg, sizeof(msg), "relay|%s|%s|%s", hello, nu, nr);
    hmacHex(c.key, msg, want);
    if (!sameText(want, mac)) { snprintf(g_err, sizeof(g_err), "wrong key at relay"); return false; }
    snprintf(msg, sizeof(msg), "unit|%s|%s|%s", hello, nr, nu);
    hmacHex(c.key, msg, want);
    snprintf(line, sizeof(line), "OK %s\n", want);
    if (!sendAll(s, line, strlen(line), 5000)) { snprintf(g_err, sizeof(g_err), "relay closed"); return false; }
    Rec* r = (Rec*)heap_caps_calloc(1, sizeof(Rec), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!r) { snprintf(g_err, sizeof(g_err), "no memory"); return false; }
    recKey(c.key, "u2r", word, nu, nr, r->kTx);
    recKey(c.key, "r2u", word, nu, nr, r->kRx);
    s.rec = r;
    return true;
}

void task(void*) {
    uint32_t backoff = 2000;
    for (;;) {
        Cfg c;
        portENTER_CRITICAL(&g_cfgMux);
        c = g_cfg;
        const uint32_t gen = g_cfgGen;
        portEXIT_CRITICAL(&g_cfgMux);
        if (!c.on) { g_status = "off"; vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        if (!c.host[0] && !c.pub[0]) { g_status = "no relay set"; vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        if (!c.key[0]) { g_status = "no key set"; vTaskDelay(pdMS_TO_TICKS(1000)); continue; }
        if (!g_linkUp) { g_status = "waiting for WiFi"; vTaskDelay(pdMS_TO_TICKS(1000)); continue; }

        Conn conn;
        bool home = false;
        if (c.host[0]) {
            g_status = "connecting (home)";
            conn.s = dialPlain(c);
            home = conn.s >= 0;
        }
        if (!conn.open() && c.pub[0]) {
            g_status = "connecting (internet)";
            dialTls(conn, c.pub);
        }
        if (conn.open() && handshake(conn, c)) {
            g_status = home ? "connected (home)" : "connected (internet)";
            g_connects++;
            g_lost = 0;
            g_live = true;
            backoff = 2000;
            Serial.printf("[NETCON] %s\n", g_status);
            uint8_t buf[1024];
            uint32_t lostSaid = 0;
            for (;;) {
                if (g_cfgGen != gen || !g_linkUp) { g_status = "reconnecting"; break; }
                bool busy = false;
                if (g_lost != lostSaid) {        // tell the relay bytes were lost (ring overrun)
                    char note[64];
                    lostSaid = g_lost;
                    const int n = snprintf(note, sizeof(note), "\n[NETCON] %lu bytes lost (ring full)\n",
                                           (unsigned long)lostSaid);
                    if (!sendAll(conn, note, n, 5000)) { g_status = "connection lost"; break; }
                }
                const size_t n = outPeek(buf, sizeof(buf));
                if (n) {
                    const int w = conn.send(buf, n);
                    if (w > 0) { outDrop(w); g_sentB += w; busy = true; }
                    else if (w < 0) { g_status = "connection lost"; break; }
                }
                const int r = conn.recv(buf, sizeof(buf));
                if (r > 0) { inPush(buf, r); busy = true; }
                else if (r < 0) { g_status = "connection lost"; break; }
                vTaskDelay(pdMS_TO_TICKS(busy ? 2 : 25));
            }
            g_live = false;
            conn.close();
            Serial.printf("[NETCON] %s\n", g_status);
            vTaskDelay(pdMS_TO_TICKS(1000));
            continue;
        }
        conn.close();
        g_status = "not connected";
        Serial.printf("[NETCON] %s, retry in %lu s\n", g_err, (unsigned long)(backoff / 1000));
        // wait, but react at once to a settings change
        for (uint32_t t = 0; t < backoff && g_cfgGen == gen; t += 250) vTaskDelay(pdMS_TO_TICKS(250));
        backoff = backoff * 2 > 60000 ? 60000 : backoff * 2;
    }
}

// ---- firmware over WiFi (see NetConsole.h) ------------------------------------------------
volatile int g_fwState = FW_IDLE;
char g_fwWhy[72] = "";
char g_fwMarker[48] = "";
TaskHandle_t g_fwTask = nullptr;

bool hasSeq(const uint8_t* h, size_t n, const char* s, size_t m) {
    if (n < m) return false;
    for (size_t i = 0; i + m <= n; i++)
        if (h[i] == (uint8_t)s[0] && !memcmp(h + i, s, m)) return true;
    return false;
}

// ---- Firmware over WiFi: the download --------------------------------------------------------
// After the key check the unit says what it wants:   WANT z <offset> <sha or ->
//   z       it takes the image compressed (raw deflate; the inflater is in the chip's ROM)
//   offset  bytes of the compressed image it has already (0 at the start)
//   sha     of the image it has part of (so a changed image is not continued)
// and the relay answers   IMGZ <size> <sha256> <compressed size> <offset>   then the compressed
// bytes from that offset. A connection that breaks is taken up again where it stopped, up to
// kFwResumes times: an update over a poor link (the internet relay, a phone's hotspot) no
// longer starts from nothing. A relay that does not know WANT sends "IMG <size> <sha>" and the
// plain image, as before.
constexpr int kFwResumes = 10;
struct FwRx {
    bool begun = false, z = false, marker = false;
    uint32_t size = 0, zsize = 0, zdone = 0, done = 0, t0 = 0;
    char sha[72] = "";
    int shown = 0;
    mbedtls_sha256_context sh;
    uint8_t hdr[36], edge[128];
    size_t tail = 0;
    uint8_t* in = nullptr;                   // 4 KB from the connection
    uint8_t* dict = nullptr;                 // 32 KB, what the inflater looks back into
    tinfl_decompressor* inf = nullptr;
    size_t dictAt = 0;
    bool inflated = false;                   // the compressed stream said "end"
};
void fwRxFree(FwRx& x) {
    if (x.begun) mbedtls_sha256_free(&x.sh);
    free(x.in); free(x.dict); free(x.inf);
    x.in = x.dict = nullptr; x.inf = nullptr;
    x.begun = false;
}
// Image bytes, in order: checks, hash, flash. false: why says why.
bool fwTake(FwRx& x, const uint8_t* b, size_t n, char* why, size_t cap) {
    const size_t ml = strlen(g_fwMarker);
    if (x.done + n > x.size) { snprintf(why, cap, "more than the image"); return false; }
    // An app image: magic E9, and the app description (magic ABCD5432) at byte 32.
    // A merged image (bootloader first) or any other file stops here.
    if (x.done < sizeof(x.hdr)) {
        const size_t k = sizeof(x.hdr) - x.done < n ? sizeof(x.hdr) - x.done : n;
        memcpy(x.hdr + x.done, b, k);
        if (x.done + k == sizeof(x.hdr) &&
            !(x.hdr[0] == 0xE9 && x.hdr[32] == 0x32 && x.hdr[33] == 0x54 && x.hdr[34] == 0xCD && x.hdr[35] == 0xAB)) {
            snprintf(why, cap, "not an app image");
            return false;
        }
    }
    if (!x.marker && ml) {
        const size_t head = n < ml - 1 ? n : ml - 1;
        memcpy(x.edge + x.tail, b, head);
        x.marker = hasSeq(x.edge, x.tail + head, g_fwMarker, ml) || hasSeq(b, n, g_fwMarker, ml);
        x.tail = n < ml - 1 ? n : ml - 1;
        memcpy(x.edge, b + n - x.tail, x.tail);
    }
    mbedtls_sha256_update(&x.sh, b, n);
    if (!sysimg::otaWrite(b, n)) { snprintf(why, cap, "flash write failed"); return false; }
    x.done += (uint32_t)n;
    const int pct = (int)((uint64_t)x.done * 100 / x.size);
    if (pct / 10 > x.shown / 10) {
        x.shown = pct;
        snprintf(g_fwWhy, sizeof(g_fwWhy), "%d%%", pct);
        Serial.printf("[FWNET] %d%% (%lu KB)\n", pct, (unsigned long)(x.done >> 10));
    }
    return true;
}
// One connection's part of the download. 1 = the image is complete and installed, 0 = failed
// for good (why), -1 = the connection broke and what there is can be continued.
int fwSession(Conn& c, FwRx& x, char* why, size_t cap) {
    char line[160];
    snprintf(line, sizeof(line), "WANT z %lu %s\n", (unsigned long)x.zdone, x.begun ? x.sha : "-");
    if (!sendAll(c, line, strlen(line), 5000)) { snprintf(why, cap, "relay closed"); return x.begun ? -1 : 0; }
    if (!recvLine(c, line, sizeof(line), 20000)) { snprintf(why, cap, "relay sent no image"); return x.begun ? -1 : 0; }
    if (!strncmp(line, "NOIMG", 5)) { snprintf(why, cap, "relay: %s", line[5] ? line + 6 : "no image"); return 0; }
    unsigned long size = 0, zsize = 0, off = 0;
    char sha[72] = "";
    const bool z = sscanf(line, "IMGZ %lu %70s %lu %lu", &size, sha, &zsize, &off) == 4;
    if (!z && sscanf(line, "IMG %lu %70s", &size, sha) != 2) { snprintf(why, cap, "bad IMG line"); return 0; }
    if (strlen(sha) != 64) { snprintf(why, cap, "bad IMG line"); return 0; }
    if (x.begun && (!z || strcmp(sha, x.sha) || off != x.zdone)) { snprintf(why, cap, "the image changed on the way"); return 0; }
    if (!x.begun) {
        if (z && off != 0) { snprintf(why, cap, "bad IMGZ line"); return 0; }
        if (!sysimg::otaBegin((uint32_t)size, why, cap)) return 0;
        mbedtls_sha256_init(&x.sh);
        mbedtls_sha256_starts(&x.sh, 0);
        x.begun = true;
        x.z = z;
        x.size = (uint32_t)size;
        x.zsize = z ? (uint32_t)zsize : (uint32_t)size;
        x.marker = g_fwMarker[0] == 0;
        strlcpy(x.sha, sha, sizeof(x.sha));
        x.t0 = millis();
        x.in = (uint8_t*)heap_caps_malloc(4096, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (z) {
            x.dict = (uint8_t*)heap_caps_malloc(TINFL_LZ_DICT_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            x.inf = (tinfl_decompressor*)heap_caps_malloc(sizeof(tinfl_decompressor), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            if (x.inf) tinfl_init(x.inf);
        }
        if (!x.in || (z && (!x.dict || !x.inf))) { snprintf(why, cap, "no memory"); return 0; }
        if (z) Serial.printf("[FWNET] compressed: %lu KB to fetch for %lu KB\n", zsize >> 10, size >> 10);
    } else {
        Serial.printf("[FWNET] taken up again at %lu KB of %lu\n", (unsigned long)(x.zdone >> 10), (unsigned long)(x.zsize >> 10));
    }
    uint32_t last = millis();
    while (x.zdone < x.zsize) {
        const size_t room = x.zsize - x.zdone < 4096 ? x.zsize - x.zdone : 4096;
        const int r = c.recv(x.in, room);
        if (r < 0) { snprintf(why, cap, "connection lost at %lu KB", (unsigned long)(x.done >> 10)); return -1; }
        if (r == 0) {
            if (millis() - last > 30000) { snprintf(why, cap, "timed out at %lu KB", (unsigned long)(x.done >> 10)); return -1; }
            vTaskDelay(pdMS_TO_TICKS(5));
            continue;
        }
        last = millis();
        const size_t n = (size_t)r;
        x.zdone += (uint32_t)n;
        if (!x.z) {
            if (!fwTake(x, x.in, n, why, cap)) return 0;
            continue;
        }
        const uint8_t* p = x.in;
        size_t left = n;
        for (;;) {                               // inflate what came, as far as it goes
            size_t inBytes = left, outBytes = TINFL_LZ_DICT_SIZE - x.dictAt;
            const tinfl_status st = tinfl_decompress(x.inf, p, &inBytes, x.dict, x.dict + x.dictAt, &outBytes,
                                                     x.zdone < x.zsize ? TINFL_FLAG_HAS_MORE_INPUT : 0);
            p += inBytes;
            left -= inBytes;
            if (outBytes && !fwTake(x, x.dict + x.dictAt, outBytes, why, cap)) return 0;
            x.dictAt = (x.dictAt + outBytes) & (TINFL_LZ_DICT_SIZE - 1);
            if (st == TINFL_STATUS_DONE) { x.inflated = true; break; }
            if (st < TINFL_STATUS_DONE) { snprintf(why, cap, "compressed image damaged"); return 0; }
            if (st == TINFL_STATUS_NEEDS_MORE_INPUT && !left) break;
        }
        if (x.inflated && x.zdone < x.zsize) { snprintf(why, cap, "compressed image damaged"); return 0; }
    }
    if (x.z && !x.inflated) { snprintf(why, cap, "compressed image cut off"); return 0; }
    if (x.done != x.size) { snprintf(why, cap, "image is %lu bytes, not %lu", (unsigned long)x.done, (unsigned long)x.size); return 0; }
    uint8_t got[32];
    mbedtls_sha256_finish(&x.sh, got);
    char gotHex[65];
    hexOf(got, 32, gotHex);
    if (strcasecmp(gotHex, x.sha) != 0) { snprintf(why, cap, "SHA-256 does not match"); return 0; }
    if (!x.marker) { snprintf(why, cap, "not T-Deck Pro firmware"); return 0; }
    mbedtls_sha256_free(&x.sh);
    x.begun = false;                             // (the OTA handle goes to otaEnd)
    if (!sysimg::otaEnd(why, cap)) return 0;
    Serial.printf("[FWNET] %lu bytes in %lu s, SHA-256 ok\n", (unsigned long)x.size, (unsigned long)((millis() - x.t0) / 1000));
    return 1;
}

// ---- Maps over WiFi (see NetConsole.h) ---------------------------------------------------
char g_mapSet[32] = "";
volatile MapPhase g_mapPhase = MAP_IDLE;
volatile bool g_mapStop = false;
TaskHandle_t g_mapTask = nullptr;
char g_mapWhy[96] = "";
MapEntry* g_mapList = nullptr;
size_t g_mapN = 0, g_mapCap = 0;
volatile uint32_t g_mapNeedFiles = 0, g_mapGotFiles = 0;
volatile uint64_t g_mapNeedBytes = 0, g_mapGotBytes = 0;
uint32_t g_mapT0 = 0;
MapFile g_mapFile = {};
uint8_t* g_mapBufs[2] = {};
size_t g_mapBufCaps[2] = {};

bool mapLine(Conn& c, char* l, size_t cap, uint32_t ms) { return recvLine(c, l, cap, ms); }

// The whole of a reply's n bytes into out.
bool recvExact(Conn& c, uint8_t* out, size_t n, uint32_t ms) {
    uint32_t t0 = millis();
    size_t got = 0;
    while (got < n) {
        if (g_mapStop) return false;
        const int r = c.recv(out + got, n - got);
        if (r > 0) { got += r; t0 = millis(); continue; }
        if (r < 0 || millis() - t0 > ms) return false;
        vTaskDelay(pdMS_TO_TICKS(5));
    }
    return true;
}

// One session; 1 = all done, 0 = stop (g_mapWhy), -1 = connection lost (try again).
int mapSession(Conn& c) {
    char l[160];
    if (g_mapPhase == MAP_LISTING && !g_mapSet[0]) {    // no set named: the relay's first one
        if (!sendAll(c, "SETS\n", 5, 5000)) return -1;
        for (;;) {
            if (!mapLine(c, l, sizeof(l), 120000)) { snprintf(g_mapWhy, sizeof(g_mapWhy), "relay sent no sets"); return -1; }
            if (!strncmp(l, "BUSY", 4)) { snprintf(g_mapWhy, sizeof(g_mapWhy), "relay busy with another radio: try later"); return 0; }
            if (!strcmp(l, "END")) break;
            char name[32];
            if (!g_mapSet[0] && sscanf(l, "SET %31s", name) == 1) strlcpy(g_mapSet, name, sizeof(g_mapSet));
        }
        if (!g_mapSet[0]) { snprintf(g_mapWhy, sizeof(g_mapWhy), "the relay has no map sets"); return 0; }
    }
    if (g_mapPhase == MAP_LISTING) {
        snprintf(l, sizeof(l), "LIST %s\n", g_mapSet);
        if (!sendAll(c, l, strlen(l), 5000)) return -1;
        g_mapN = 0;
        for (;;) {
            if (!mapLine(c, l, sizeof(l), 120000)) { snprintf(g_mapWhy, sizeof(g_mapWhy), "relay sent no file list"); return -1; }
            if (!strncmp(l, "BUSY", 4)) { snprintf(g_mapWhy, sizeof(g_mapWhy), "relay busy with another radio (%s): try later", l + 4); return 0; }
            if (!strcmp(l, "END")) break;
            int z = 0; unsigned long x = 0, y = 0, size = 0, crc = 0; int used = 0;
            if (sscanf(l, "F packs/%d/%lu/%lu.rmp %lu %lx%n", &z, &x, &y, &size, &crc, &used) != 5) continue;
            if (g_mapN == g_mapCap) {
                const size_t cap = g_mapCap ? g_mapCap * 2 : 1024;
                void* p = heap_caps_realloc(g_mapList, cap * sizeof(MapEntry), MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
                if (!p) { snprintf(g_mapWhy, sizeof(g_mapWhy), "no memory for the file list"); return 0; }
                g_mapList = (MapEntry*)p;
                g_mapCap = cap;
            }
            g_mapList[g_mapN++] = MapEntry{(uint32_t)x, (uint32_t)y, (uint32_t)size, (uint32_t)crc, (uint8_t)z, 1};
        }
        if (!g_mapN) { snprintf(g_mapWhy, sizeof(g_mapWhy), "set '%s' is empty or not on the relay", g_mapSet); return 0; }
        Serial.printf("[MAPNET] %s: %u files on the relay; checking the card\n", g_mapSet, (unsigned)g_mapN);
        g_mapPhase = MAP_CHECK;
        uint32_t ping = millis();
        while (g_mapPhase == MAP_CHECK && !g_mapStop) {     // the main loop looks at the card
            vTaskDelay(pdMS_TO_TICKS(200));
            if (millis() - ping > 60000) {                  // (the relay waits 5 min for a word)
                ping = millis();
                if (!sendAll(c, "PING\n", 5, 5000) || !mapLine(c, l, sizeof(l), 20000)) return -1;
            }
        }
        if (g_mapStop || g_mapPhase != MAP_GETTING) return 0;
    }
    // Two buffers: the next file comes over the network while the main loop writes the last one.
    int k = 0;
    MapEntry* handed = nullptr;                   // the file the main loop is writing (from g_mapBufs[k ^ 1])
    auto settle = [&]() -> bool {                 // wait until the handed file is on the card
        if (!handed) return true;
        while (g_mapFile.state == 1 && !g_mapStop) vTaskDelay(pdMS_TO_TICKS(5));
        if (g_mapFile.state != 2) { snprintf(g_mapWhy, sizeof(g_mapWhy), g_mapStop ? "stopped" : "card write failed (full?)"); return false; }
        handed->need = 0;
        g_mapGotFiles++;
        g_mapGotBytes += handed->size;
        handed = nullptr;
        return true;
    };
    for (size_t i = 0; i < g_mapN && !g_mapStop; i++) {
        MapEntry& e = g_mapList[i];
        if (!e.need || &e == handed) continue;
        if (e.size > g_mapBufCaps[k]) {
            free(g_mapBufs[k]);
            g_mapBufs[k] = (uint8_t*)heap_caps_malloc(e.size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
            g_mapBufCaps[k] = g_mapBufs[k] ? e.size : 0;
            if (!g_mapBufs[k]) { snprintf(g_mapWhy, sizeof(g_mapWhy), "no memory for a %lu KB file", (unsigned long)(e.size >> 10)); return 0; }
        }
        snprintf(l, sizeof(l), "GET %s packs/%u/%lu/%lu.rmp 0\n", g_mapSet, (unsigned)e.z, (unsigned long)e.x, (unsigned long)e.y);
        if (!sendAll(c, l, strlen(l), 5000)) return -1;
        if (!mapLine(c, l, sizeof(l), 60000)) return -1;
        unsigned long n = 0;
        if (sscanf(l, "DATA %lu", &n) != 1) { Serial.printf("[MAPNET] %u/%lu/%lu: %s (skipped)\n", (unsigned)e.z, (unsigned long)e.x, (unsigned long)e.y, l); e.need = 0; continue; }
        if (n != e.size) { snprintf(g_mapWhy, sizeof(g_mapWhy), "a file changed on the relay: start again"); return 0; }
        if (!recvExact(c, g_mapBufs[k], n, 60000)) return -1;
        if ((crc32_le(0, g_mapBufs[k], n) & 0xffffffff) != e.crc) { Serial.println("[MAPNET] CRC wrong: fetched again"); i--; continue; }
        if (!settle()) return 0;                  // the previous one first
        g_mapFile.e = &e; g_mapFile.data = g_mapBufs[k]; g_mapFile.len = n; g_mapFile.state = 1;
        handed = &e;
        k ^= 1;
    }
    if (!settle() || g_mapStop) { if (g_mapStop) snprintf(g_mapWhy, sizeof(g_mapWhy), "stopped"); return 0; }
    sendAll(c, "BYE\n", 4, 3000);
    return 1;
}

void mapTask(void*) {
    Cfg c;
    portENTER_CRITICAL(&g_cfgMux);
    c = g_cfg;
    portEXIT_CRITICAL(&g_cfgMux);
    int res = 0;
    for (int attempt = 0; attempt <= 20 && !g_mapStop; attempt++) {
        if (attempt) { Serial.printf("[MAPNET] %s: trying again (%d)\n", g_mapWhy, attempt); vTaskDelay(pdMS_TO_TICKS(5000)); }
        Conn conn;
        if (c.host[0]) conn.s = dialPlain(c);
        if (!conn.open() && c.pub[0]) dialTls(conn, c.pub);
        if (!conn.open()) { snprintf(g_mapWhy, sizeof(g_mapWhy), "%s", g_err[0] ? g_err : "relay not reachable"); res = -1; }
        else if (!handshake(conn, c, "RSMAP2")) { snprintf(g_mapWhy, sizeof(g_mapWhy), "%s", g_err); res = -1; }
        else res = mapSession(conn);
        conn.close();
        if (res >= 0) break;
    }
    while (g_mapFile.state == 1) vTaskDelay(pdMS_TO_TICKS(20));   // (never free a buffer being written)
    for (int b = 0; b < 2; b++) { free(g_mapBufs[b]); g_mapBufs[b] = nullptr; g_mapBufCaps[b] = 0; }
    g_mapFile = {};
    if (res == 1) snprintf(g_mapWhy, sizeof(g_mapWhy), "done: %lu files, %lu KB in %lu s", (unsigned long)g_mapGotFiles,
                           (unsigned long)(g_mapGotBytes >> 10), (unsigned long)((millis() - g_mapT0) / 1000));
    Serial.printf("[MAPNET] %s\n", g_mapWhy);
    g_mapPhase = res == 1 ? MAP_DONE : MAP_FAILED;
    g_mapTask = nullptr;
    vTaskDelete(nullptr);
}

void fwTask(void*) {
    Cfg c;
    portENTER_CRITICAL(&g_cfgMux);
    c = g_cfg;
    portEXIT_CRITICAL(&g_cfgMux);
    char why[72] = "";
    FwRx* x = new FwRx();
    int res = 0;
    for (int attempt = 0; attempt <= kFwResumes; attempt++) {
        if (attempt) {
            Serial.printf("[FWNET] %s: trying again (%d of %d)\n", why, attempt, kFwResumes);
            vTaskDelay(pdMS_TO_TICKS(3000));
        }
        Conn conn;
        if (c.host[0]) conn.s = dialPlain(c);
        if (!conn.open() && c.pub[0]) dialTls(conn, c.pub);
        if (!conn.open()) { snprintf(why, sizeof(why), "%s", g_err[0] ? g_err : "relay not reachable"); res = x->begun ? -1 : 0; }
        else if (!handshake(conn, c, "RSFW2")) { snprintf(why, sizeof(why), "%s", g_err); res = x->begun ? -1 : 0; }
        else {
            res = fwSession(conn, *x, why, sizeof(why));
            if (res >= 0) {
                char l[100];
                snprintf(l, sizeof(l), "%s %s\n", res ? "DONE" : "FAIL", res ? "ok" : why);
                sendAll(conn, l, strlen(l), 3000);
                vTaskDelay(pdMS_TO_TICKS(200));
            }
        }
        conn.close();
        if (res >= 0) break;
    }
    const bool ok = res == 1;
    if (!ok && x->begun) sysimg::otaAbort();
    fwRxFree(*x);
    delete x;
    strlcpy(g_fwWhy, ok ? "installed" : why, sizeof(g_fwWhy));
    Serial.printf("[FWNET] %s\n", ok ? "installed: restarting into it" : why);
    g_fwTask = nullptr;
    g_fwState = ok ? FW_DONE : FW_FAILED;
    vTaskDelete(nullptr);
}

void startIfOn() {
    if (!g_cfg.on) return;
    teeInstall();
    if (g_task) return;
    // The TLS handshake needs a deep stack (6 KB overflowed). This framework rejects task
    // stacks in PSRAM (xTaskCreateStatic asserts), so 12 KB of internal RAM; the TLS buffers
    // themselves go to PSRAM (psCalloc).
    xTaskCreatePinnedToCore(task, "netcon", 12 * 1024, nullptr, 2, &g_task, 0);
}

}  // namespace

void load() {
    Preferences p;
    if (p.begin("rs_ncon", true)) {
        g_cfg.on = p.getUChar("on", 0) != 0;
        strlcpy(g_cfg.host, p.getString("host", "").c_str(), sizeof(g_cfg.host));
        g_cfg.port = p.getUShort("port", kDefaultPort);
        if (!g_cfg.port) g_cfg.port = kDefaultPort;
        strlcpy(g_cfg.key, p.getString("key", "").c_str(), sizeof(g_cfg.key));
        strlcpy(g_cfg.pub, p.getString("pub", "").c_str(), sizeof(g_cfg.pub));
        p.end();
    }
    if (g_cfg.key[0] && !isUnitKey(g_cfg.key)) {         // a shared key from an older firmware
        toUnitKey(g_cfg.key, sizeof(g_cfg.key));
        Preferences w;
        if (w.begin("rs_ncon", false)) { w.putString("key", g_cfg.key); w.end(); }
        Serial.println("[NETCON] the shared console key is now this radio's own key (the shared one is gone)");
    }
    g_on = g_cfg.on;
    startIfOn();
}

Cfg cfg() {
    portENTER_CRITICAL(&g_cfgMux);
    Cfg c = g_cfg;
    portEXIT_CRITICAL(&g_cfgMux);
    return c;
}

void set(const Cfg& c0) {
    Cfg c = c0;
    toUnitKey(c.key, sizeof(c.key));                     // never kept as given: see toUnitKey
    Preferences p;
    if (p.begin("rs_ncon", false)) {
        p.putUChar("on", c.on ? 1 : 0);
        p.putString("host", c.host);
        p.putUShort("port", c.port);
        p.putString("key", c.key);
        p.putString("pub", c.pub);
        p.end();
    }
    portENTER_CRITICAL(&g_cfgMux);
    g_cfg = c;
    g_cfgGen++;
    portEXIT_CRITICAL(&g_cfgMux);
    g_on = c.on;
    startIfOn();
    Serial.printf("[NETCON] %s, home relay %s:%u, internet relay %s, key %s\n", c.on ? "on" : "off",
                  c.host[0] ? c.host : "-", (unsigned)c.port, c.pub[0] ? c.pub : "-", c.key[0] ? "set" : "not set");
}

void tick(bool wifiUp, const char* name, const char* dest) {
    g_linkUp = wifiUp;
    if (name && dest && (strcmp(name, g_name) || strcmp(dest, g_dest))) {
        portENTER_CRITICAL(&g_cfgMux);
        strlcpy(g_name, name, sizeof(g_name));
        strlcpy(g_dest, dest, sizeof(g_dest));
        portEXIT_CRITICAL(&g_cfgMux);
    }
}

int read() {
    int c = -1;
    portENTER_CRITICAL(&g_inMux);
    if (g_inTail != g_inHead) { c = g_in[g_inTail]; g_inTail = (g_inTail + 1) % kIn; }
    portEXIT_CRITICAL(&g_inMux);
    return c;
}

bool mapStart(const char* set) {
    const Cfg c = cfg();
    if (g_mapTask) { snprintf(g_mapWhy, sizeof(g_mapWhy), "already running"); return false; }
    if (g_fwTask) { snprintf(g_mapWhy, sizeof(g_mapWhy), "a firmware update is running"); return false; }
    if (!isUnitKey(c.key) || (!c.host[0] && !c.pub[0])) { snprintf(g_mapWhy, sizeof(g_mapWhy), "remote console not set up"); return false; }
    if (!g_linkUp) { snprintf(g_mapWhy, sizeof(g_mapWhy), "no WiFi"); return false; }
    strlcpy(g_mapSet, set, sizeof(g_mapSet));
    g_mapStop = false;
    g_mapNeedFiles = g_mapGotFiles = 0;
    g_mapNeedBytes = g_mapGotBytes = 0;
    g_mapT0 = millis();
    g_mapPhase = MAP_LISTING;
    snprintf(g_mapWhy, sizeof(g_mapWhy), "starting");
    if (xTaskCreatePinnedToCore(mapTask, "mapnet", 12 * 1024, nullptr, 1, &g_mapTask, 0) != pdPASS) {
        g_mapPhase = MAP_FAILED;
        snprintf(g_mapWhy, sizeof(g_mapWhy), "no memory for the task");
        return false;
    }
    return true;
}
void mapStop() { if (g_mapTask) g_mapStop = true; }
MapPhase mapPhase() { return g_mapPhase; }
MapEntry* mapEntries(size_t* n) { *n = g_mapPhase == MAP_CHECK ? g_mapN : 0; return g_mapList; }
void mapChecked(uint32_t files, uint64_t bytes) {
    g_mapNeedFiles = files;
    g_mapNeedBytes = bytes;
    Serial.printf("[MAPNET] %lu files (%lu MB) to fetch\n", (unsigned long)files, (unsigned long)(bytes >> 20));
    g_mapPhase = files ? MAP_GETTING : MAP_GETTING;   // (nothing needed: the session just says BYE)
}
MapFile* mapFile() { return g_mapPhase == MAP_GETTING ? &g_mapFile : nullptr; }
void mapStatus(char* out, size_t cap) {
    static const char* kPh[] = {"idle", "listing", "checking the card", "fetching", "done", "stopped"};
    const uint32_t s = (millis() - g_mapT0) / 1000;
    snprintf(out, cap, "[MAPNET] %s %s: %lu of %lu files, %lu of %lu MB, %lu KB/s; %s", g_mapSet, kPh[g_mapPhase],
             (unsigned long)g_mapGotFiles, (unsigned long)g_mapNeedFiles, (unsigned long)(g_mapGotBytes >> 20),
             (unsigned long)(g_mapNeedBytes >> 20), (unsigned long)(s ? (g_mapGotBytes >> 10) / s : 0), g_mapWhy);
}

bool fwStart(const char* marker) {
    if (g_fwState == FW_RUNNING) { strlcpy(g_fwWhy, "already running", sizeof(g_fwWhy)); return false; }
    const Cfg c = cfg();
    if (!c.key[0] || (!c.host[0] && !c.pub[0])) { strlcpy(g_fwWhy, "remote console not set up", sizeof(g_fwWhy)); return false; }
    if (!g_linkUp) { strlcpy(g_fwWhy, "no WiFi", sizeof(g_fwWhy)); return false; }
    char why[48];
    if (!sysimg::otaCheck(64 * 1024, why, sizeof(why))) { strlcpy(g_fwWhy, why, sizeof(g_fwWhy)); return false; }
    if (g_mapTask) { strlcpy(g_fwWhy, "a map download is running", sizeof(g_fwWhy)); return false; }
    strlcpy(g_fwMarker, marker ? marker : "", sizeof(g_fwMarker));
    strlcpy(g_fwWhy, "starting", sizeof(g_fwWhy));
    g_fwState = FW_RUNNING;
    // 12 KB like the console task (TLS); priority 1, below the console task.
    // (Right after a failed try the old task is not cleaned up yet: wait a little.)
    BaseType_t made = pdFAIL;
    for (int i = 0; i < 10 && made != pdPASS; i++) {
        if (i) vTaskDelay(pdMS_TO_TICKS(50));
        made = xTaskCreatePinnedToCore(fwTask, "netfw", 12 * 1024, nullptr, 1, &g_fwTask, 0);
    }
    if (made != pdPASS) {
        g_fwState = FW_FAILED;
        strlcpy(g_fwWhy, "no memory for the task", sizeof(g_fwWhy));
        return false;
    }
    return true;
}
FwState fwState() { return (FwState)g_fwState; }
const char* fwWhy() { return g_fwWhy; }

const char* status() { return g_status; }
const char* lastError() { return g_err; }
uint32_t sentKb() { return g_sentB >> 10; }
uint32_t connects() { return g_connects; }

}  // namespace netcon
#endif
