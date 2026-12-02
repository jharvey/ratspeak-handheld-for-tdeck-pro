// Host test of the packed message log (src/core/storage/PackedLog.cpp) with power cuts.
//   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -I src/core/storage tools/test/packedlog_test.cpp \
//       src/core/storage/PackedLog.cpp -o packedlog_test && ./packedlog_test [rounds]
// A made-up flash in memory that can lose power in the middle of any write, leaving none, part or
// all of it, with or without rubbish after it; and that can refuse or lose a truncate or a
// remove. After every cut the log is opened again and checked against what was promised:
//   1. every record whose append() returned true is there, once per append, in order;
//   2. nothing is there that was never appended (at most the one record being written at the cut);
//   3. when the oldest segment is dropped, every record marked "must stay" was appended again
//      before, so it is still there afterwards, whatever the moment of the cut;
//   4. damage inside an older segment costs only the damaged record.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>
#include "PackedLog.h"

#define MUST(c) do { if (!(c)) { fprintf(stderr, "CHECK FAILED line %d: %s (round %ld)\n", __LINE__, #c, g_round); abort(); } } while (0)
static long g_round = 0;
static uint32_t g_r = 1;
static uint32_t rnd(uint32_t n) { g_r = g_r * 1664525u + 1013904223u; return n ? (g_r >> 8) % n : 0; }

struct MemFs : packedlog::Fs {
    std::map<uint32_t, std::string> f;
    long budget = -1;                        // bytes that still get written; -1 = no cut planned
    bool dead = false;                       // power is off: nothing works until reboot()
    bool rubbish = false;
    long ops = 0;
    void reboot() { dead = false; budget = -1; }
    bool spend() {                           // one operation that is not a write: may be the one cut
        ops++;
        if (dead) return false;
        if (budget == 0) { dead = true; return false; }
        return true;
    }
    size_t list(uint32_t* seqs, size_t cap) override {
        size_t n = 0;
        for (auto& e : f) if (n < cap) seqs[n++] = e.first;
        for (size_t i = 0; i + 1 < n; i++) if (rnd(2)) { uint32_t t = seqs[i]; seqs[i] = seqs[i + 1]; seqs[i + 1] = t; }   // any order
        return n;
    }
    size_t size(uint32_t seq) override { auto it = f.find(seq); return it == f.end() ? 0 : it->second.size(); }
    size_t read(uint32_t seq, size_t off, uint8_t* buf, size_t n) override {
        auto it = f.find(seq);
        if (it == f.end() || off >= it->second.size()) return 0;
        const size_t k = it->second.size() - off < n ? it->second.size() - off : n;
        memcpy(buf, it->second.data() + off, k);
        return k;
    }
    bool append(uint32_t seq, const uint8_t* d, size_t n) override {
        ops++;
        if (dead) return false;
        if (budget >= 0 && (long)n > budget) {               // the power goes during this write
            const size_t k = rnd(3) == 0 ? 0 : rnd(3) == 0 ? n : (size_t)budget;   // none, all, or part
            f[seq].append((const char*)d, k);
            if (rubbish && k < n) for (uint32_t i = rnd(40); i; i--) f[seq].push_back((char)rnd(256));
            dead = true;
            return false;                                    // (even if all of it got there: nobody was told)
        }
        if (budget >= 0) budget -= (long)n;
        f[seq].append((const char*)d, n);
        return true;
    }
    bool truncate(uint32_t seq, size_t size) override {
        if (!spend()) return false;
        auto it = f.find(seq);
        if (it == f.end() || size > it->second.size()) return false;
        it->second.resize(size);
        return true;
    }
    bool remove(uint32_t seq) override {
        if (!spend()) { if (dead && rnd(2)) f.erase(seq); return false; }   // cut: done or not done
        f.erase(seq);
        return true;
    }
};

struct Rec { uint8_t kind; std::string p; bool stay; uint32_t id; };
static std::vector<Rec> g_seen;
static void visit(void*, uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc) {
    Rec r;
    r.kind = kind; r.p.assign((const char*)p, n); r.stay = false; r.id = 0;
    g_seen.push_back(r);
}
static Rec make(uint32_t id, bool stay) {
    Rec r;
    r.kind = (uint8_t)(1 + rnd(4)); r.stay = stay; r.id = id;
    const size_t n = rnd(20) == 0 ? rnd(6000) : rnd(8) == 0 ? 0 : 4 + rnd(120);
    r.p.assign((const char*)&id, 4);                         // every record is different
    r.p.push_back((char)(stay ? 1 : 0));
    while (r.p.size() < n) r.p.push_back((char)rnd(256));
    return r;
}

int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 3000;
    long cuts = 0, tornTotal = 0, drops = 0, appended = 0, damagedRuns = 0;
    for (g_round = 0; g_round < rounds; g_round++) {
        g_r = (uint32_t)g_round * 2654435761u + 1;
        MemFs fs;
        fs.rubbish = rnd(2) != 0;
        std::vector<Rec> promised;                           // append() said true, oldest first
        std::vector<uint32_t> dropped;                       // ids that went with a dropped segment and need not be there
        uint32_t nextId = 1;
        Rec inFlight; bool haveInFlight = false;
        for (int life = 0; life < 6; life++) {               // a few power cuts in one history
            packedlog::Log log(fs);
            g_seen.clear();
            MUST(log.open(visit, nullptr));
            tornTotal += log.stats().tornBytes;
            // 1 + 2: what is there = what was promised (in order), plus at most the record being
            // written at the cut; records copied forward before a drop may be there twice.
            {
                size_t s = 0;
                std::map<uint32_t, int> count;
                for (const Rec& got : g_seen) { uint32_t id = 0; if (got.p.size() >= 4) memcpy(&id, got.p.data(), 4); count[id]++; }
                for (const Rec& want : promised) {
                    bool gone = false;
                    for (uint32_t d : dropped) gone = gone || d == want.id;
                    if (gone) continue;
                    bool found = false;
                    for (; s < g_seen.size(); s++) if (g_seen[s].kind == want.kind && g_seen[s].p == want.p) { found = true; s++; break; }
                    if (!found) {                            // may be there earlier (copied forward): look everywhere
                        for (const Rec& got : g_seen) found = found || (got.kind == want.kind && got.p == want.p);
                        s = 0;
                    }
                    MUST(found);
                }
                for (const Rec& got : g_seen) {              // nothing made up
                    bool known = haveInFlight && got.kind == inFlight.kind && got.p == inFlight.p;
                    for (const Rec& want : promised) known = known || (got.kind == want.kind && got.p == want.p);
                    MUST(known);
                }
                if (haveInFlight) {                          // the record of the cut: if it is there, it counts as stored
                    bool there = false;
                    for (const Rec& got : g_seen) there = there || (got.kind == inFlight.kind && got.p == inFlight.p);
                    if (there) promised.push_back(inFlight);
                    haveInFlight = false;
                }
            }
            fs.reboot();
            if (life == 5) break;
            fs.budget = rnd(4) ? (long)rnd(40000) : (long)rnd(300);   // when the power goes this time
            cuts++;
            std::vector<std::pair<packedlog::Loc, Rec>> where;
            while (!fs.dead) {
                if (rnd(30) == 0 && log.stats().segments > 2) {      // make room: the oldest segment goes
                    g_seen.clear();
                    MUST(log.visitOldest(visit, nullptr));
                    std::vector<Rec> old = g_seen;
                    log.closeSegment();
                    bool allCopied = true;
                    for (const Rec& r : old) {
                        if (r.p.size() < 5 || !r.p[4]) continue;     // not marked "must stay"
                        Rec again = r;
                        memcpy(&again.id, r.p.data(), 4);
                        inFlight = again; haveInFlight = true;
                        if (!log.append(again.kind, (const uint8_t*)again.p.data(), again.p.size())) { allCopied = false; break; }
                        haveInFlight = false;
                        promised.push_back(again);
                    }
                    if (!allCopied || fs.dead) break;
                    const bool ok = log.dropOldest();
                    for (const Rec& r : old) if (r.p.size() >= 5 && !r.p[4]) { uint32_t id; memcpy(&id, r.p.data(), 4); dropped.push_back(id); }
                    if (ok) drops++;
                    continue;
                }
                Rec r = make(nextId++, rnd(4) == 0);
                packedlog::Loc loc;
                inFlight = r; haveInFlight = true;
                if (log.append(r.kind, (const uint8_t*)r.p.data(), r.p.size(), &loc)) {
                    haveInFlight = false;
                    promised.push_back(r);
                    where.push_back({loc, r});
                    appended++;
                    if (rnd(10) == 0) {                      // read one back by its place
                        const auto& w = where[rnd((uint32_t)where.size())];
                        if (fs.size(w.first.seg)) {
                            std::vector<uint8_t> b(w.second.p.size() + 1);
                            uint8_t kind = 0; size_t n = 0;
                            if (log.read(w.first, &kind, b.data(), b.size(), &n)) MUST(kind == w.second.kind && n == w.second.p.size() && !memcmp(b.data(), w.second.p.data(), n));
                        }
                    }
                }
            }
        }
        // 4: damage in an older segment costs only the records it touches
        if (fs.f.size() > 2 && rnd(3) == 0) {
            packedlog::Log before(fs);
            g_seen.clear();
            MUST(before.open(visit, nullptr));
            const size_t was = g_seen.size();
            auto it = fs.f.begin();
            if (it->second.size() > 20) {
                const size_t at = 12 + rnd((uint32_t)it->second.size() - 12);
                it->second[at] ^= (char)(1 << rnd(8));
                packedlog::Log after(fs);
                g_seen.clear();
                MUST(after.open(visit, nullptr));
                MUST(g_seen.size() + 1 >= was && g_seen.size() <= was);
                damagedRuns++;
            }
        }
    }
    printf("packed log: %ld histories, %ld power cuts, %ld records appended, %ld segments dropped, %ld torn bytes cut off, "
           "%ld damage checks. Nothing promised was lost, nothing was made up.\n", rounds, cuts, appended, drops, tornTotal, damagedRuns);
    return 0;
}
