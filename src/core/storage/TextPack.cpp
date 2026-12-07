// Heavy compression for short texts: see TextPack.h. Integer arithmetic only.
// (Right shifts of negative numbers are arithmetic on every compiler this is built with: GCC for
// the ESP32-S3, for Windows and for Linux. The host test compares the three.)
#include "TextPack.h"

#include <stdlib.h>
#include <string.h>
#include <mutex>

#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
#include <esp_heap_caps.h>
#endif

namespace textpack {
namespace {
std::mutex& lockOf() { static std::mutex m; return m; }   // the store task and the main loop share the model

const char kPrime[] =
#include "TextPackPrime.inc"
    ;

constexpr int kHashed = 5;                   // orders 2, 3, 4, 5 and the word
constexpr int kHashBits = 15;
constexpr int kIn = kHashed + 2;             // + order 1 + a constant
constexpr int kLimit = 12;                   // a count stops growing here: keeps adapting to the text
constexpr int kMixRate = 6;

// One prediction: 12 bits chance of a 1, 4 bits how often it was used.
struct State {
    uint16_t o1[65536];                      // last byte, bits of this byte so far
    uint16_t h[kHashed][1 << kHashBits];
    int32_t w[256][kIn];                     // mixer weights, by the bits of this byte so far
};

State* g_base = nullptr;                     // after the training text
State* g_cur = nullptr;                      // the copy a text is coded with
int16_t* g_stretch = nullptr;                // 4096 entries, in the big memory: the radio's internal RAM is short
bool g_tables = false;

int squash(int d) {                          // 4096 / (1 + e^(-d/256))
    static const int16_t t[33] = {1, 2, 3, 6, 10, 16, 27, 45, 73, 120, 194, 310, 488, 747, 1101, 1546, 2047,
                                  2549, 2994, 3348, 3607, 3785, 3901, 3975, 4022, 4050, 4068, 4079, 4085, 4089,
                                  4092, 4093, 4094};
    if (d > 2047) return 4095;
    if (d < -2047) return 1;
    const int w = d & 127;
    d = (d >> 7) + 16;
    const int v = (t[d] * (128 - w) + t[d + 1] * w + 64) >> 7;
    return v < 1 ? 1 : v > 4095 ? 4095 : v;
}

void* big(size_t n);
bool tables() {
    if (g_tables) return true;
    if (!g_stretch) g_stretch = (int16_t*)big(4096 * sizeof(int16_t));
    if (!g_stretch) return false;
    int pi = 0;
    for (int x = -2047; x <= 2047; x++) {    // stretch = the inverse of squash
        const int v = squash(x);
        for (int i = pi; i <= v && i < 4096; i++) g_stretch[i] = (int16_t)x;
        pi = v + 1;
    }
    for (int i = pi; i < 4096; i++) g_stretch[i] = 2047;
    g_tables = true;
    return true;
}

void* big(size_t n) {
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
    if (void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
    return malloc(n);
}

void update(uint16_t& v, int y) {
    static const uint16_t rate[kLimit + 1] = {43690, 26214, 18724, 14563, 11915, 10082, 8738, 7710, 6898, 6241, 5698, 5242, 4854};
    int p = v >> 4;
    const int n = v & 15;
    if (y) p += ((4096 - p) * rate[n]) >> 16;
    else p -= (p * rate[n]) >> 16;
    if (p < 1) p = 1;
    if (p > 4095) p = 4095;
    v = (uint16_t)(p << 4 | (n < kLimit ? n + 1 : n));
}

// The model: what the next bit will be, from the bytes before.
struct Model {
    State* s;
    uint32_t c0 = 1;                         // the bits of this byte so far, after a leading 1
    uint32_t c4 = '\n', c5 = 0;              // the last bytes: every text starts as after a new line
    uint32_t word = 0;
    uint32_t hx[kHashed] = {};
    uint16_t* slot[kHashed + 1];
    int st[kIn];
    int32_t* wv = nullptr;
    int pr = 2048;

    explicit Model(State* state) : s(state) { hashes(); }

    void hashes() {
        hx[0] = (c4 & 0xffff) * 0x9E3779B1u + 0x2;
        hx[1] = (c4 & 0xffffff) * 0x85EBCA6Bu + 0x3;
        hx[2] = c4 * 0xC2B2AE35u + 0x4;
        hx[3] = (c4 * 0x27D4EB2Fu) ^ (c5 * 0x165667B1u) ^ 0x5;
        hx[4] = word * 0x9E3779B1u + 0x6;
    }
    int predict() {
        slot[0] = &s->o1[(c4 & 0xff) << 8 | c0];
        st[0] = g_stretch[*slot[0] >> 4];
        for (int i = 0; i < kHashed; i++) {
            const uint32_t k = (hx[i] + c0 * 0x2545F491u) * 0x2C9277B5u;
            slot[i + 1] = &s->h[i][k >> (32 - kHashBits)];
            st[i + 1] = g_stretch[*slot[i + 1] >> 4];
        }
        st[kIn - 1] = 256;
        wv = s->w[c0];
        int64_t dot = 0;
        for (int i = 0; i < kIn; i++) dot += (int64_t)st[i] * wv[i];
        pr = squash((int)(dot >> 16));
        return pr;
    }
    void learn(int y) {
        const int err = ((y << 12) - pr) * kMixRate;
        for (int i = 0; i < kIn; i++) wv[i] += (st[i] * err + 0x8000) >> 16;
        for (int i = 0; i <= kHashed; i++) update(*slot[i], y);
        c0 = c0 << 1 | (uint32_t)y;
        if (c0 < 256) return;
        const uint32_t c = c0 & 255;         // a whole byte
        c0 = 1;
        if (c == '\n') { c4 = '\n'; c5 = 0; word = 0; }   // a new line starts like a new text
        else {
            c5 = c4 >> 24;
            c4 = c4 << 8 | c;
            const uint32_t l = c | 32;
            word = (l >= 'a' && l <= 'z') ? (word + l + 1) * 0x2F0B3A55u : 0;
        }
        hashes();
    }
};

}  // namespace

bool begin() {
    if (g_base && g_cur) return true;
    if (!tables()) return false;
    if (!g_base) g_base = (State*)big(sizeof(State));
    if (!g_cur) g_cur = (State*)big(sizeof(State));
    if (!g_base || !g_cur) { end(); return false; }
    for (auto& v : g_base->o1) v = 2048 << 4;
    for (auto& t : g_base->h)
        for (auto& v : t) v = 2048 << 4;
    for (auto& set : g_base->w)
        for (auto& v : set) v = 13107;       // 0.2 each
    Model m(g_base);                         // the training text, as if coded
    for (size_t i = 0; i + 1 < sizeof(kPrime); i++)
        for (int b = 7; b >= 0; b--) {
            m.predict();
            m.learn(((uint8_t)kPrime[i] >> b) & 1);
        }
    return true;
}

void end() {
    free(g_base);
    free(g_cur);
    g_base = g_cur = nullptr;
}

size_t pack(const uint8_t* in, size_t n, uint8_t* out, size_t cap) {
    std::lock_guard<std::mutex> hold(lockOf());
    if (!n || !begin()) return 0;
    memcpy(g_cur, g_base, sizeof(State));
    Model m(g_cur);
    uint32_t x1 = 0, x2 = 0xffffffffu;
    size_t o = 0;
    for (size_t i = 0; i < n; i++) {
        for (int b = 7; b >= 0; b--) {
            const int y = (in[i] >> b) & 1;
            const uint32_t mid = x1 + (uint32_t)(((uint64_t)(x2 - x1) * (uint32_t)m.predict()) >> 12);
            if (y) x2 = mid; else x1 = mid + 1;
            m.learn(y);
            while (((x1 ^ x2) & 0xff000000u) == 0) {
                if (o >= cap) return 0;
                out[o++] = (uint8_t)(x2 >> 24);
                x1 <<= 8;
                x2 = x2 << 8 | 255;
            }
        }
    }
    if (o >= cap) return 0;
    out[o++] = (uint8_t)(x1 >> 24);          // enough: the reader fills up with 0xFF, which is inside x1..x2
    return o;
}

bool unpack(const uint8_t* in, size_t n, uint8_t* out, size_t outLen) {
    std::lock_guard<std::mutex> hold(lockOf());
    if (!begin()) return false;
    memcpy(g_cur, g_base, sizeof(State));
    Model m(g_cur);
    uint32_t x1 = 0, x2 = 0xffffffffu, x = 0;
    size_t at = 0;
    for (int i = 0; i < 4; i++) x = x << 8 | (at < n ? in[at++] : 255);
    for (size_t i = 0; i < outLen; i++) {
        uint32_t c = 0;
        for (int b = 0; b < 8; b++) {
            const uint32_t mid = x1 + (uint32_t)(((uint64_t)(x2 - x1) * (uint32_t)m.predict()) >> 12);
            const int y = x <= mid;
            if (y) x2 = mid; else x1 = mid + 1;
            m.learn(y);
            c = c << 1 | (uint32_t)y;
            while (((x1 ^ x2) & 0xff000000u) == 0) {
                x1 <<= 8;
                x2 = x2 << 8 | 255;
                x = x << 8 | (at < n ? in[at++] : 255);
            }
        }
        out[i] = (uint8_t)c;
    }
    return true;
}

}  // namespace textpack
