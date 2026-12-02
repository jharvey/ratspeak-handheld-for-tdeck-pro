// Host test of the message text compressor (src/core/storage/TextPack.cpp).
//   g++ -std=c++17 -O2 -fsanitize=address,undefined -I src/core/storage tools/test/textpack_test.cpp \
//       src/core/storage/TextPack.cpp -o textpack_test && ./textpack_test [rounds]
// Round trips: sample messages (none of them in the training text), then random and damaged
// input. Prints the sizes, and a checksum of everything coded: the same number must come out on
// the PC, on Linux and on the radio (console "textpack"), or stored messages would not be
// readable after an update built with another compiler.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <string>
#include <vector>
#include "TextPack.h"

static const char* kSamples[] = {
    // everyday, about 50 characters and less
    "Running about 15 minutes late, start without me",
    "Did you feed the dog before you left?",
    "Picked up the kids, heading home now",
    "Can you grab milk and bread on the way back",
    "The truck is parked behind the red barn",
    "Tell grandma we will be there by noon tomorrow",
    "Found the trail marker, turning north at the creek",
    "Generator is running, we have power in the kitchen",
    "ok see you at 7",
    "No, wait until I get there",
    "who has the spare keys?",
    "I left my phone at home, use the radio",
    "Bridge on county road 12 is flooded, go around",
    "Meeting moved to the fire station at 6 pm",
    "everything fine here, how about you",
    "Zwei Bier bitte, und die Rechnung",
    "Llegamos en diez minutos, espera en la puerta",
    // the firmware's own forms, other numbers than the training text
    "My location: 30.50828, -97.67890 (+-7 m, 16:44). Battery 66%",
    "Loc: 32.77657, -96.79699 05:12 Bat 88%",
    "Bat: 42% 11:29",
    "Marker: water at 31.96860, -99.90181 (stock tank, needs filter)",
    "SOS! Mom needs help. 30.26715, -97.74306 Bat 54%",
    "Contact card: Uncle Bob\n5b2e91c04f7da83612c9e07b3fa648d1",
    "[marker] camp 2.4 km SW of you: by the big oak",
    // longer
    "We made it to the cabin around four. The road past the second gate is washed out so park at the gate and "
    "walk in, it is about ten minutes. Bring the blue cooler and the extra propane if you have room.",
};

static uint32_t fnv(uint32_t h, const uint8_t* d, size_t n) {
    for (size_t i = 0; i < n; i++) h = (h ^ d[i]) * 16777619u;
    return h;
}

int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 3000;
    if (!textpack::begin()) { puts("no memory"); return 1; }
    size_t in = 0, out = 0, shortIn = 0, shortOut = 0;
    uint32_t sum = 2166136261u;
    for (const char* s : kSamples) {
        const size_t n = strlen(s);
        std::vector<uint8_t> p(textpack::bound(n)), back(n);
        const size_t k = textpack::pack((const uint8_t*)s, n, p.data(), p.size());
        if (!k || !textpack::unpack(p.data(), k, back.data(), n) || memcmp(back.data(), s, n)) {
            printf("ROUND TRIP FAILED: %s\n", s);
            return 1;
        }
        // exactly as long as said: one byte less must still not read past the end
        uint8_t* exact = (uint8_t*)malloc(k);
        memcpy(exact, p.data(), k);
        textpack::unpack(exact, k, back.data(), n);
        free(exact);
        sum = fnv(sum, p.data(), k);
        printf("%4zu -> %4zu  %3zu%%  %.60s\n", n, k, 100 * k / n, s);
        in += n; out += k;
        if (n <= 64) { shortIn += n; shortOut += k; }
    }
    printf("samples: %zu -> %zu bytes (%zu%%); the short ones %zu -> %zu (%zu%%, %.2f bits per character)\n", in, out,
           100 * out / in, shortIn, shortOut, 100 * shortOut / shortIn, 8.0 * shortOut / shortIn);
    // random bytes, random text, every length; and damaged packed data must only give wrong text
    uint32_t r = 12345;
    auto rnd = [&]() { r = r * 1664525u + 1013904223u; return r >> 8; };
    size_t worst = 0;
    long raw = 0;
    for (long i = 0; i < rounds; i++) {
        const size_t n = 1 + rnd() % (i % 50 ? 200 : 3659);
        std::vector<uint8_t> a(n);
        const int kind = rnd() % 3;
        for (auto& c : a) c = kind == 0 ? (uint8_t)rnd() : kind == 1 ? (uint8_t)(32 + rnd() % 95) : (uint8_t)"etaoin shrdlu.,0123456789\n"[rnd() % 26];
        std::vector<uint8_t> p(textpack::bound(n)), back(n);
        const size_t k = textpack::pack(a.data(), n, p.data(), p.size());
        if (!k) { raw++; continue; }                         // grew past the bound: the caller stores it as it is
        if (!textpack::unpack(p.data(), k, back.data(), n) || back != a) { printf("ROUND TRIP FAILED at round %ld (n %zu)\n", i, n); return 1; }
        if (k > n && k - n > worst) worst = k - n;
        sum = fnv(sum, p.data(), k);
        uint8_t* bad = (uint8_t*)malloc(k);                  // damaged: any answer, no crash
        memcpy(bad, p.data(), k);
        bad[rnd() % k] ^= (uint8_t)(1 << (rnd() % 8));
        textpack::unpack(bad, rnd() % (k + 1), back.data(), n);
        free(bad);
    }
    printf("random: %ld rounds, all read back (%ld grew too much: stored as they are); the worst growth %zu bytes\n", rounds, raw, worst);
    printf("checksum of everything coded: %08x\n", sum);
    textpack::end();
    return 0;
}
