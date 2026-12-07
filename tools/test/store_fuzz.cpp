// Fuzz test of the message store's readers: what comes from the air or from a damaged flash.
//
//   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=all -I src/core/storage \
//       -I src/core/protocol tools/test/store_fuzz.cpp src/core/storage/MsgLog.cpp \
//       src/core/storage/PackedLog.cpp src/core/storage/TextPack.cpp -o store_fuzz -lpthread
//   ./store_fuzz [air|log|all] [rounds] [seed]
//
//   air  over-air compressed text (protocol/WireText.h): random texts round trip exactly; then
//        damaged packed contents (bytes changed, cut short, made longer, a wrong length field),
//        each in a heap block of exactly its size, unpacked into a block of exactly the size the
//        caller gives. TextPack itself also gets pure noise.
//   log  the packed message log (storage/MsgLog.cpp over PackedLog.cpp): a real history is
//        written, then records with a correct checksum but made-up or damaged payloads of every
//        kind are added (what a bug, or flash that changed under a still-correct checksum, could
//        leave), plus changed bytes, cut segments and missing segments. The store is opened
//        again and everything is used: every entry read with buffers of exactly the stored
//        sizes, sizes, updates, single deletes, making room, new messages.
// Any memory error or undefined operation stops the run (sanitizers); a few checks of our own
// too. Exit 0 = clean.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>

#include "MsgLog.h"
#include "TextPack.h"
#include "WireText.h"

static long g_round = 0;
#define MUST(c) do { if (!(c)) { fprintf(stderr, "CHECK FAILED line %d: %s (round %ld)\n", __LINE__, #c, g_round); abort(); } } while (0)
static uint64_t g_r = 1;
static uint32_t rnd(uint32_t n) {
    g_r ^= g_r << 13; g_r ^= g_r >> 7; g_r ^= g_r << 17;
    return n ? uint32_t(g_r >> 11) % n : 0;
}

static const char* kWords[] = {"ok", "on my way", "where are you", "at the gate", "home safe", "call me",
                               "need water", "see you at 7", "Loc: 43.1, -70.2", "battery 41%", "copy",
                               "SOS", "\xc3\xa9t\xc3\xa9", "marker Camp 2"};
static std::string text(size_t maxLen = 1100) {
    std::string s;
    switch (rnd(5)) {
    case 0: for (uint32_t i = rnd(maxLen); i; i--) s.push_back(char(rnd(256))); break;
    case 1: for (uint32_t i = rnd(maxLen); i; i--) s.push_back(char('a' + rnd(3))); break;
    default:
        for (uint32_t i = 1 + rnd(30); i && s.size() < maxLen; i--) { if (!s.empty()) s += " "; s += kWords[rnd(14)]; }
    }
    if (s.size() > maxLen) s.resize(maxLen);
    return s;
}

// A heap block of exactly n bytes (n may be 0: still a block, so a read is caught).
static uint8_t* block(const void* d, size_t n) {
    uint8_t* b = (uint8_t*)malloc(n ? n : 1);
    if (d && n) memcpy(b, d, n);
    return b;
}

// ---------------------------------------------------------------- air
static void fuzzAir(long rounds) {
    long packed = 0, damaged = 0, accepted = 0;
    for (g_round = 0; g_round < rounds; g_round++) {
        const std::string t = text();
        uint8_t* in = block(t.data(), t.size());
        const size_t cap = rnd(4) ? wiretext::kHead + textpack::bound(t.size()) : rnd(t.size() + 8);
        uint8_t* out = block(nullptr, cap);
        const size_t n = wiretext::pack(in, t.size(), out, cap);
        MUST(n <= cap);
        if (n) {
            packed++;
            MUST(wiretext::isPacked(out, n) && n < t.size());
            uint8_t* exact = block(out, n);
            uint8_t* back = block(nullptr, t.size());
            MUST(wiretext::unpack(exact, n, back, t.size()) == t.size());
            MUST(!memcmp(back, t.data(), t.size()));
            free(back);
            // damaged copies
            for (int k = 0; k < 6; k++) {
                std::string d((const char*)out, n);
                switch (rnd(5)) {
                case 0: for (uint32_t i = 1 + rnd(4); i; i--) d[rnd(d.size())] = char(rnd(256)); break;
                case 1: d.resize(rnd(d.size() + 1)); break;
                case 2: for (uint32_t i = rnd(200); i; i--) d.push_back(char(rnd(256))); break;
                case 3: if (d.size() >= 5) { d[3] = char(rnd(256)); d[4] = char(rnd(256)); } break;
                default: if (d.size() > 6) d.erase(5 + rnd(d.size() - 5), 1 + rnd(8));
                }
                uint8_t* dm = block(d.data(), d.size());
                const size_t want = rnd(3) ? 1024 : rnd(1100);
                uint8_t* o = block(nullptr, want);
                const size_t got = wiretext::unpack(dm, d.size(), o, want);
                MUST(got <= want && got <= wiretext::kMaxText);
                damaged++;
                if (got) accepted++;
                free(o); free(dm);
            }
            free(exact);
        }
        // pure noise straight into TextPack, any declared length
        {
            const size_t nn = rnd(300);
            std::string z; for (size_t i = 0; i < nn; i++) z.push_back(char(rnd(256)));
            uint8_t* zb = block(z.data(), nn);
            const size_t ol = rnd(1100);
            uint8_t* o = block(nullptr, ol);
            textpack::unpack(zb, nn, o, ol);
            free(o); free(zb);
        }
        // the receiving side's own buffer (RustIncomingDelivery: 1024 bytes, length from the head)
        {
            uint8_t raw[5 + 64] = {0xFF, 0x5A, textpack::kVersion, uint8_t(rnd(256)), uint8_t(rnd(256))};
            for (size_t i = 5; i < sizeof(raw); i++) raw[i] = uint8_t(rnd(256));
            const size_t rn = 5 + rnd(64);
            uint8_t* rb = block(raw, rn);
            uint8_t* o = block(nullptr, 1024);
            MUST(wiretext::unpack(rb, rn, o, 1024) <= 1024);
            free(o); free(rb);
        }
        free(out); free(in);
        if (g_round % 2000 == 0) { printf("air %ld: packed %ld, damaged %ld (unpacked anyway %ld)\n", g_round, packed, damaged, accepted); fflush(stdout); }
    }
    printf("air done: %ld rounds, packed %ld, damaged %ld (unpacked anyway %ld, garbage text but no harm)\n",
           rounds, packed, damaged, accepted);
}

// ---------------------------------------------------------------- log
struct MemFs : packedlog::Fs {
    std::map<uint32_t, std::string> f;
    size_t list(uint32_t* seqs, size_t cap) override { size_t n = 0; for (auto& e : f) if (n < cap) seqs[n++] = e.first; return n; }
    size_t size(uint32_t seq) override { auto it = f.find(seq); return it == f.end() ? 0 : it->second.size(); }
    size_t read(uint32_t seq, size_t off, uint8_t* buf, size_t n) override {
        auto it = f.find(seq);
        if (it == f.end() || off >= it->second.size()) return 0;
        const size_t k = it->second.size() - off < n ? it->second.size() - off : n;
        memcpy(buf, it->second.data() + off, k);
        return k;
    }
    bool append(uint32_t seq, const uint8_t* d, size_t n) override { f[seq].append((const char*)d, n); return true; }
    bool truncate(uint32_t seq, size_t size) override {
        auto it = f.find(seq);
        if (it == f.end() || size > it->second.size()) return false;
        it->second.resize(size);
        return true;
    }
    bool remove(uint32_t seq) override { f.erase(seq); return true; }
};

static void peerOf(int n, uint8_t out[16]) { for (int i = 0; i < 16; i++) out[i] = uint8_t(n * 37 + i * 11 + 5); }

static msglog::Head head(int peer, uint64_t counter, const std::string& title, const std::string& content,
                         const std::string& fields) {
    msglog::Head h;
    peerOf(peer, h.key.peer);
    h.key.counter = counter;
    h.key.incoming = rnd(2);
    peerOf(100 + int(rnd(3)), h.self);
    h.ts = 1.7e9 + rnd(1000000);
    h.status = uint8_t(rnd(8));
    h.read = rnd(2); h.keep = rnd(4) == 0; h.hasId = rnd(2);
    for (int i = 0; i < 32; i++) h.msgid[i] = uint8_t(rnd(256));
    h.revision = 1 + rnd(5);
    h.titleLen = uint32_t(title.size()); h.contentLen = uint32_t(content.size()); h.fieldsLen = uint32_t(fields.size());
    return h;
}

static bool anyStay(void*, const msglog::Entry& e) { return (e.counter & 3) == 0; }

static void writeVarint(std::string& s, uint64_t v) { while (v >= 0x80) { s.push_back(char(v | 0x80)); v >>= 7; } s.push_back(char(v)); }

// A payload for a record kind: sometimes shaped like the real thing, sometimes noise.
static std::string madeUp(uint8_t kind, const std::vector<std::string>& real) {
    std::string p;
    if (!real.empty() && rnd(2)) {                   // a real payload, damaged
        p = real[rnd(real.size())];
        switch (rnd(4)) {
        case 0: for (uint32_t i = 1 + rnd(6); i && !p.empty(); i--) p[rnd(p.size())] = char(rnd(256)); break;
        case 1: p.resize(rnd(p.size() + 1)); break;
        case 2: for (uint32_t i = rnd(40); i; i--) p.push_back(char(rnd(256))); break;
        default: if (!p.empty()) p[rnd(p.size())] = char(0xFF);
        }
        return p;
    }
    if (rnd(3) == 0) { for (uint32_t i = rnd(400); i; i--) p.push_back(char(rnd(256))); return p; }
    // varints of awkward sizes in the places the reader expects numbers
    for (uint32_t i = 1 + rnd(12); i; i--) {
        switch (rnd(6)) {
        case 0: writeVarint(p, rnd(4)); break;
        case 1: writeVarint(p, 0xFFFFFFFFull + rnd(4)); break;
        case 2: writeVarint(p, ~0ull - rnd(3)); break;
        case 3: for (int k = 0; k < 11; k++) p.push_back(char(0x80 | rnd(128))); break;   // never ends
        case 4: for (int k = 0; k < 16; k++) p.push_back(char(rnd(256))); break;           // an address
        default: writeVarint(p, rnd(70000));
        }
    }
    (void)kind;
    return p;
}

struct Collect { std::vector<std::string> byKind[8]; };
static void collect(void* ctx, uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc) {
    if (kind < 8) ((Collect*)ctx)->byKind[kind].push_back(std::string((const char*)p, n));
}

static void useAll(msglog::Store& st) {
    for (size_t i = 0; i < st.count(); i++) {
        const msglog::Entry e = st.at(i);
        msglog::Key k;
        const uint8_t* pp = st.peerOf(e.peer);
        if (!pp) continue;
        memcpy(k.peer, pp, 16); k.counter = e.counter; k.incoming = e.flags & 1;
        static const uint8_t zero[16] = {};
        // (a message of an index whose PEER record was lost reads as the all-zero address, shared
        // by every such index: it may not be found by key. Harmless; it goes with its segment.)
        if (!st.find(k) && memcmp(pp, zero, 16)) {
            fprintf(stderr, "entry %zu of %zu: peer index %u, address's index %d, counter %llu, flags %02x, peers %zu\n", i,
                    st.count(), e.peer, st.peerIndex(pp), (unsigned long long)e.counter, e.flags, st.peerCount());
            MUST(st.find(k) != nullptr);
        }
        (void)st.sizeOf(e);
        msglog::Head h;
        if (!st.get(k, &h, nullptr, 0, nullptr, 0, nullptr, 0)) continue;
        // exactly the sizes it says, and sometimes less (the caller's caps)
        const bool small = rnd(4) == 0;
        const size_t tc = small ? rnd(h.titleLen + 1) : h.titleLen, cc = small ? rnd(h.contentLen + 1) : h.contentLen,
                     fc = small ? rnd(h.fieldsLen + 1) : h.fieldsLen;
        if (tc > 200000 || cc > 200000 || fc > 200000) continue;     // (a damaged head; get() must refuse it anyway)
        uint8_t* t = block(nullptr, tc); uint8_t* c = block(nullptr, cc); uint8_t* f = block(nullptr, fc);
        st.get(k, &h, t, tc, c, cc, f, fc);
        free(t); free(c); free(f);
    }
}

static void fuzzLog(long rounds) {
    long opened = 0, entries = 0, damagedSeen = 0;
    for (g_round = 0; g_round < rounds; g_round++) {
        MemFs fs;
        Collect real;
        {
            msglog::Store st(fs);
            MUST(st.open());
            st.setSegTarget(1024 + rnd(4096));
            uint64_t counter = 1;
            for (uint32_t i = 5 + rnd(60); i; i--) {
                const int peer = int(rnd(6));
                const std::string ti = rnd(3) ? "" : text(40), co = text(rnd(4) ? 300 : 1100), fi = rnd(2) ? "" : text(200);
                msglog::Head h = head(peer, counter++, ti, co, fi);
                st.put(h, (const uint8_t*)ti.data(), (const uint8_t*)co.data(), (const uint8_t*)fi.data(), rnd(2));
                if (rnd(5) == 0 && st.count()) {
                    const msglog::Entry& e = st.at(rnd(st.count()));
                    msglog::Key k; memcpy(k.peer, st.peerOf(e.peer), 16); k.counter = e.counter; k.incoming = e.flags & 1;
                    switch (rnd(3)) {
                    case 0: st.update(k, uint8_t(rnd(8)), rnd(2), rnd(2), e.revision + 1); break;
                    case 1: st.eraseOne(k); break;
                    default: { uint8_t p[16]; peerOf(int(rnd(6)), p); st.erasePeer(p, rnd(uint32_t(counter))); }
                    }
                }
                if (rnd(10) == 0) st.makeRoom(2000 + rnd(20000), anyStay, nullptr);
            }
        }
        {   // collect real payloads by kind
            packedlog::Log lg(fs);
            lg.open(collect, &real);
        }
        // damage
        const uint32_t how = rnd(5);
        if (how <= 2) {                                  // records with a good checksum, bad contents
            packedlog::Log lg(fs);
            Collect skip;
            lg.open(collect, &skip);
            for (uint32_t i = 1 + rnd(12); i; i--) {
                const uint8_t kind = uint8_t(rnd(10) == 0 ? rnd(256) : 1 + rnd(7));
                const std::string p = madeUp(kind, kind < 8 ? real.byKind[kind] : std::vector<std::string>());
                if (p.size() <= packedlog::kMaxPayload) lg.append(kind, (const uint8_t*)p.data(), p.size());
                if (rnd(6) == 0) lg.closeSegment();
            }
        }
        if (how >= 2) {                                  // bytes changed / cut / gone
            for (auto& e : fs.f) {
                if (rnd(3) == 0 && !e.second.empty()) for (uint32_t i = 1 + rnd(5); i; i--) e.second[rnd(e.second.size())] = char(rnd(256));
                if (rnd(5) == 0) e.second.resize(rnd(e.second.size() + 1));
            }
            if (rnd(4) == 0 && fs.f.size() > 1) { auto it = fs.f.begin(); std::advance(it, rnd(fs.f.size())); fs.f.erase(it); }
            if (rnd(8) == 0) fs.f[(fs.f.empty() ? 1 : fs.f.rbegin()->first) + 1 + rnd(3)] = text(300);   // a segment of junk
        }
        // open and use everything, twice (the second open sees what the first one repaired)
        for (int pass = 0; pass < 2; pass++) {
            msglog::Store st(fs);
            if (!st.open()) continue;
            opened++;
            entries += long(st.count());
            if (st.stats().damaged) damagedSeen++;
            useAll(st);
            if (st.lost().any) st.lostReported();
            for (uint32_t i = rnd(6); i; i--) {
                if (st.count() && rnd(2)) {
                    const msglog::Entry& e = st.at(rnd(st.count()));
                    const uint8_t* pp = st.peerOf(e.peer);
                    if (!pp) continue;
                    msglog::Key k; memcpy(k.peer, pp, 16); k.counter = e.counter; k.incoming = e.flags & 1;
                    if (rnd(2)) st.update(k, uint8_t(rnd(8)), rnd(2), rnd(2), e.revision + 1); else st.eraseOne(k);
                } else {
                    const std::string co = text(300);
                    msglog::Head h = head(int(rnd(8)), 1000000 + rnd(1000), "", co, "");
                    st.put(h, nullptr, (const uint8_t*)co.data(), nullptr);
                }
            }
            if (rnd(3) == 0) { st.setLowBattery(rnd(2)); st.makeRoom(1000 + rnd(30000), anyStay, nullptr); }
            useAll(st);
        }
        if (g_round % 200 == 0) { printf("log %ld: opened %ld, entries %ld, damage found %ld\n", g_round, opened, entries, damagedSeen); fflush(stdout); }
    }
    printf("log done: %ld rounds, opened %ld times, %ld entries read, damage found in %ld\n", rounds, opened, entries, damagedSeen);
}

int main(int argc, char** argv) {
    const std::string what = argc > 1 ? argv[1] : "all";
    const long rounds = argc > 2 ? atol(argv[2]) : 2000;
    g_r = argc > 3 ? strtoull(argv[3], nullptr, 10) * 2 + 1 : 0x9E3779B97F4A7C15ull;
    MUST(textpack::begin());
    if (what == "air" || what == "all") fuzzAir(rounds * 10);
    if (what == "log" || what == "all") fuzzLog(rounds);
    puts("CLEAN");
    return 0;
}
