#include "protocol/AnnounceStamp.h"

#include <Arduino.h>
#include <Preferences.h>
#include <mbedtls/sha256.h>
#include <stdio.h>
#include <string.h>

// The search runs in the main loop, a few milliseconds at a time (tick()): no task of its own,
// so no stack in internal RAM (a 4 KB task left a radio with 24 KB free unable to start a
// firmware update over WiFi: it needs 12 KB in one piece). A PC can also find the stamp in a few
// seconds (tools/stamp_for.py) and give it to the radio ("stamp set"), as upstream RatSpeak's
// web flasher does.

namespace annstamp {
namespace {

uint8_t g_material[90];          // dest 16 | public key 64 | name hash 10
uint8_t g_stamp[kStampLen];
bool g_have = false;             // g_stamp belongs to g_material
bool g_loaded = false;
bool g_searching = false;
uint8_t g_searchFor[90];
uint8_t g_cand[kStampLen];       // the next candidate
uint32_t g_mid[8];               // SHA-256 state after the first 64 bytes
uint32_t g_tries = 0, g_startMs = 0, g_tookMs = 0;
bool g_set = false;              // the stamp came from "stamp set"

bool good(const uint8_t material[90], const uint8_t stamp[kStampLen]) {
    uint8_t buf[90 + kStampLen], h[32];
    memcpy(buf, material, 90);
    memcpy(buf + 90, stamp, kStampLen);
    mbedtls_sha256(buf, sizeof(buf), h, 0);
    return h[0] == 0 && h[1] == 0 && h[2] == 0;   // 24 zero bits (kZeroBits)
}

void loadOnce() {
    if (g_loaded) return;
    g_loaded = true;
    Preferences p;
    if (!p.begin("rs_stamp", true)) return;
    uint8_t m[90], s[kStampLen];
    const bool ok = p.getBytes("m", m, sizeof(m)) == sizeof(m) && p.getBytes("s", s, sizeof(s)) == sizeof(s);
    p.end();
    if (ok && good(m, s)) {
        memcpy(g_material, m, 90);
        memcpy(g_stamp, s, kStampLen);
        g_have = true;
    }
}

void keep(const uint8_t m[90], const uint8_t s[kStampLen]) {
    memcpy(g_material, m, 90);
    memcpy(g_stamp, s, kStampLen);
    g_have = true;
    g_searching = false;
    Preferences p;
    if (!p.begin("rs_stamp", false)) return;
    p.putBytes("m", m, 90);
    p.putBytes("s", s, kStampLen);
    p.end();
}

// SHA-256 compression (FIPS 180-4), for the search only: the first 64 bytes of material + stamp
// never change, so their state is worked out once and each try compresses just the second block
// (26 bytes of material, the 14-byte stamp, the padding). Every stamp found is checked again
// with mbedtls (good()).
constexpr uint32_t kK[64] = {
    0x428a2f98, 0x71374491, 0xb5c0fbcf, 0xe9b5dba5, 0x3956c25b, 0x59f111f1, 0x923f82a4, 0xab1c5ed5,
    0xd807aa98, 0x12835b01, 0x243185be, 0x550c7dc3, 0x72be5d74, 0x80deb1fe, 0x9bdc06a7, 0xc19bf174,
    0xe49b69c1, 0xefbe4786, 0x0fc19dc6, 0x240ca1cc, 0x2de92c6f, 0x4a7484aa, 0x5cb0a9dc, 0x76f988da,
    0x983e5152, 0xa831c66d, 0xb00327c8, 0xbf597fc7, 0xc6e00bf3, 0xd5a79147, 0x06ca6351, 0x14292967,
    0x27b70a85, 0x2e1b2138, 0x4d2c6dfc, 0x53380d13, 0x650a7354, 0x766a0abb, 0x81c2c92e, 0x92722c85,
    0xa2bfe8a1, 0xa81a664b, 0xc24b8b70, 0xc76c51a3, 0xd192e819, 0xd6990624, 0xf40e3585, 0x106aa070,
    0x19a4c116, 0x1e376c08, 0x2748774c, 0x34b0bcb5, 0x391c0cb3, 0x4ed8aa4a, 0x5b9cca4f, 0x682e6ff3,
    0x748f82ee, 0x78a5636f, 0x84c87814, 0x8cc70208, 0x90befffa, 0xa4506ceb, 0xbef9a3f7, 0xc67178f2};
inline uint32_t ror(uint32_t x, int n) { return (x >> n) | (x << (32 - n)); }
void compress(uint32_t st[8], const uint8_t blk[64]) {
    uint32_t w[64];
    for (int i = 0; i < 16; i++)
        w[i] = (uint32_t)blk[4 * i] << 24 | (uint32_t)blk[4 * i + 1] << 16 | (uint32_t)blk[4 * i + 2] << 8 | blk[4 * i + 3];
    for (int i = 16; i < 64; i++) {
        const uint32_t s0 = ror(w[i - 15], 7) ^ ror(w[i - 15], 18) ^ (w[i - 15] >> 3);
        const uint32_t s1 = ror(w[i - 2], 17) ^ ror(w[i - 2], 19) ^ (w[i - 2] >> 10);
        w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint32_t a = st[0], b = st[1], c = st[2], d = st[3], e = st[4], f = st[5], g = st[6], h = st[7];
    for (int i = 0; i < 64; i++) {
        const uint32_t t1 = h + (ror(e, 6) ^ ror(e, 11) ^ ror(e, 25)) + ((e & f) ^ (~e & g)) + kK[i] + w[i];
        const uint32_t t2 = (ror(a, 2) ^ ror(a, 13) ^ ror(a, 22)) + ((a & b) ^ (a & c) ^ (b & c));
        h = g; g = f; f = e; e = d + t1; d = c; c = b; b = a; a = t1 + t2;
    }
    st[0] += a; st[1] += b; st[2] += c; st[3] += d; st[4] += e; st[5] += f; st[6] += g; st[7] += h;
}

}  // namespace

void note(const uint8_t dest[16], const uint8_t pubAndName[74]) {
    uint8_t m[90];
    memcpy(m, dest, 16);
    memcpy(m + 16, pubAndName, 74);
    loadOnce();
    if (g_have && !memcmp(m, g_material, 90)) return;
    if (g_searching && !memcmp(m, g_searchFor, 90)) return;
    memcpy(g_searchFor, m, 90);
    for (size_t i = 0; i < kStampLen; i += 4) {     // a random start: two radios never search the same stamps
        const uint32_t r = esp_random();
        memcpy(g_cand + i, &r, kStampLen - i < 4 ? kStampLen - i : 4);
    }
    const uint32_t iv[8] = {0x6a09e667, 0xbb67ae85, 0x3c6ef372, 0xa54ff53a, 0x510e527f, 0x9b05688c, 0x1f83d9ab, 0x5be0cd19};
    memcpy(g_mid, iv, sizeof(g_mid));
    compress(g_mid, g_searchFor);                 // bytes 0..63: fixed
    g_tries = 0;
    g_startMs = millis();
    g_searching = true;
    Serial.println("[STAMP] searching for this radio's announce stamp (Reticulum 1.6), a little at a time");
}

void tick(uint32_t budgetUs) {
    if (!g_searching) return;
    uint8_t blk[64] = {};                         // bytes 64..103, then 0x80, zeros, length 832 bits
    memcpy(blk, g_searchFor + 64, 26);
    blk[40] = 0x80;
    blk[62] = (uint8_t)(832 >> 8);
    blk[63] = (uint8_t)(832 & 0xff);
    const uint32_t t0 = micros();
    for (int n = 0;; n++) {
        for (int i = kStampLen - 1; i >= 0 && ++g_cand[i] == 0; i--) {}   // next candidate
        memcpy(blk + 26, g_cand, kStampLen);
        uint32_t s[8];
        memcpy(s, g_mid, sizeof(s));
        compress(s, blk);
        g_tries++;
        if ((s[0] >> 8) == 0 && good(g_searchFor, g_cand)) {             // 24 zero bits, then checked
            g_tookMs = millis() - g_startMs;
            keep(g_searchFor, g_cand);
            Serial.printf("[STAMP] found after %lu tries in %lu s: announces carry it from now on\n",
                          (unsigned long)g_tries, (unsigned long)(g_tookMs / 1000));
            return;
        }
        if ((n & 31) == 31 && micros() - t0 >= budgetUs) return;
    }
}

bool ext(const uint8_t dest[16], uint8_t out[kExtLen]) {
    loadOnce();
    if (!g_have || memcmp(dest, g_material, 16)) return false;
    out[0] = 0xC1;                                // EXTPAYLOADMARKER
    out[1] = 0x00;                                // ext flags
    memcpy(out + 2, g_stamp, kStampLen);
    out[16] = 0x00;                               // link cost, fraction
    out[17] = 0x00;                               // link cost, integer (top bit reserved)
    return true;
}

bool material(uint8_t out[90]) {
    loadOnce();
    if (g_searching) { memcpy(out, g_searchFor, 90); return true; }
    if (g_have) { memcpy(out, g_material, 90); return true; }
    return false;
}

bool set(const uint8_t stamp[kStampLen]) {
    loadOnce();
    const uint8_t* m = g_searching ? g_searchFor : g_have ? g_material : nullptr;
    if (!m || !good(m, stamp)) return false;
    uint8_t copy[90];
    memcpy(copy, m, 90);
    keep(copy, stamp);
    g_set = true;
    return true;
}

void status(char* out, size_t cap) {
    loadOnce();
    if (g_have)
        snprintf(out, cap, "[STAMP] have one for %02x%02x%02x%02x (%u zero bits)%s", g_material[0], g_material[1],
                 g_material[2], g_material[3], (unsigned)kZeroBits,
                 g_set ? " (given by a PC)" : g_tookMs ? "" : " (stored)");
    else if (g_searching)
        snprintf(out, cap, "[STAMP] searching: %lu tries in %lu s", (unsigned long)g_tries,
                 (unsigned long)((millis() - g_startMs) / 1000));
    else
        snprintf(out, cap, "[STAMP] none yet (the next announce starts the search)");
}

void forget() {
    g_have = false;
    g_searching = false;
    g_loaded = true;
    Preferences p;
    if (p.begin("rs_stamp", false)) { p.clear(); p.end(); }
}

}  // namespace annstamp
