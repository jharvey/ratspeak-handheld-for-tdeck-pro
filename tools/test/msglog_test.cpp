// Host test of the message records in the packed log (src/core/storage/MsgLog.cpp).
//   g++ -std=c++17 -O1 -g -fsanitize=address,undefined -I src/core/storage tools/test/msglog_test.cpp \
//       src/core/storage/MsgLog.cpp src/core/storage/PackedLog.cpp src/core/storage/TextPack.cpp -o msglog_test
//   ./msglog_test [rounds]
// Random histories (store, change status / read / keep, delete a conversation, make room) on a
// made-up flash that loses power in the middle of any write. After every cut the store is opened
// again and compared with a model:
//   * every message that was confirmed and must still be there (marked keep, or one of the 3
//     newest of its peer) is there, with the same text, fields, id and time;
//   * its status / read / keep are the last confirmed ones (or those of the change being written
//     at the cut);
//   * nothing is there that was never stored; a deleted conversation stays deleted;
//   * the journal: a notice of a lost message only when one was being stored at the cut, naming
//     that message; and never twice.
// Also prints how much flash the messages take.
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <map>
#include <string>
#include <vector>
#include "MsgLog.h"

static long g_round = 0;
#define MUST(c) do { if (!(c)) { fprintf(stderr, "CHECK FAILED line %d: %s (round %ld)\n", __LINE__, #c, g_round); abort(); } } while (0)
static uint32_t g_r = 1;
static uint32_t rnd(uint32_t n) { g_r = g_r * 1664525u + 1013904223u; return n ? (g_r >> 8) % n : 0; }

struct MemFs : packedlog::Fs {
    std::map<uint32_t, std::string> f;
    long budget = -1;
    bool dead = false;
    void reboot() { dead = false; budget = -1; }
    bool spend() { if (dead) return false; if (budget == 0) { dead = true; return false; } return true; }
    size_t list(uint32_t* seqs, size_t cap) override { size_t n = 0; for (auto& e : f) if (n < cap) seqs[n++] = e.first; return n; }
    size_t size(uint32_t seq) override { auto it = f.find(seq); return it == f.end() ? 0 : it->second.size(); }
    size_t read(uint32_t seq, size_t off, uint8_t* buf, size_t n) override {
        auto it = f.find(seq);
        if (it == f.end() || off >= it->second.size()) return 0;
        const size_t k = it->second.size() - off < n ? it->second.size() - off : n;
        memcpy(buf, it->second.data() + off, k);
        return k;
    }
    bool append(uint32_t seq, const uint8_t* d, size_t n) override {
        if (dead) return false;
        if (budget >= 0 && (long)n > budget) {
            const size_t k = rnd(3) == 0 ? 0 : rnd(3) == 0 ? n : (size_t)budget;
            f[seq].append((const char*)d, k);
            if (k < n && rnd(2)) for (uint32_t i = rnd(30); i; i--) f[seq].push_back((char)rnd(256));
            dead = true;
            return false;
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
        if (!spend()) { if (dead && rnd(2)) f.erase(seq); return false; }
        f.erase(seq);
        return true;
    }
    size_t total() const { size_t t = 0; for (auto& e : f) t += e.second.size(); return t; }
};

struct Msg {
    msglog::Head h;
    std::string title, content, fields;
    bool maybe = false;                      // its last change was being written at a cut
    bool maybeGone = false;                  // its conversation was being deleted at a cut
    uint8_t altStatus = 0; bool altRead = false, altKeep = false;
};
typedef std::pair<std::pair<int, uint64_t>, bool> MKey;   // peer number, counter, incoming

static const char* kWords[] = {"ok", "on my way", "where are you", "at the gate", "home safe", "call me", "need water", "see you at 7",
                               "the road is closed", "battery low", "meet at the trailhead", "copy that", "wait for me", "leaving now"};
static std::string text() {
    std::string s;
    if (rnd(12) == 0) { for (uint32_t i = rnd(900); i; i--) s.push_back((char)rnd(256)); return s; }
    for (uint32_t i = 1 + rnd(4); i; i--) { if (!s.empty()) s += ", "; s += kWords[rnd(14)]; }
    if (rnd(5) == 0) { char b[64]; snprintf(b, sizeof(b), " Loc: %u.%05u, -%u.%05u %02u:%02u", rnd(90), rnd(100000), rnd(180), rnd(100000), rnd(24), rnd(60)); s += b; }
    return s;
}
static void peerOf(int n, uint8_t out[16]) { for (int i = 0; i < 16; i++) out[i] = (uint8_t)(n * 37 + i * 11 + 5); }

static std::map<MKey, Msg> g_model;
static bool mustStay(void*, const msglog::Entry& e);
static msglog::Store* g_store = nullptr;

// One of the 3 newest of its peer (by counter), from the model.
static bool newest3(int peer, uint64_t counter) {
    int newer = 0;
    for (auto& m : g_model) if (m.first.first.first == peer && m.first.first.second > counter) newer++;
    return newer < 3;
}
static bool mustStay(void*, const msglog::Entry& e) {
    const uint8_t* p = g_store->peerOf(e.peer);
    for (int n = 0; n < 12; n++) { uint8_t a[16]; peerOf(n, a); if (!memcmp(a, p, 16)) return newest3(n, e.counter); }
    return false;
}

int main(int argc, char** argv) {
    const long rounds = argc > 1 ? atol(argv[1]) : 400;
    long cuts = 0, puts_ = 0, lostSeen = 0, lostKnown = 0, inFlightLost = 0, evicted = 0;
    size_t sizeBytes = 0, sizeMsgs = 0, sizeChars = 0;
    for (g_round = 0; g_round < rounds; g_round++) {
        g_r = (uint32_t)g_round * 2654435761u + 7;
        MemFs fs;
        g_model.clear();
        uint64_t counter = 1 + rnd(1000);
        bool flightPut = false; MKey flightKey; Msg flightMsg;
        for (int life = 0; life < 6; life++) {
            if (rnd(4)) fs.reboot();             // (sometimes the flash still refuses everything while it is read)
            const bool flashWorks = !fs.dead;
            msglog::Store st(fs);
            g_store = &st;
            MUST(st.open());
            // ---- compare with the model ----
            if (flightPut) {                 // the message of the cut: there or not, both are right
                const msglog::Entry* e = st.find(flightMsg.h.key);
                if (e) g_model[flightKey] = flightMsg; else inFlightLost++;
                if (st.lost().any) {
                    lostSeen++;
                    if (st.lost().known) {
                        lostKnown++;
                        MUST(st.lost().key.counter == flightMsg.h.key.counter && !memcmp(st.lost().key.peer, flightMsg.h.key.peer, 16));
                        MUST(!e);
                    }
                }
            } else {
                MUST(!st.lost().known);      // (an end torn inside another kind of record may still say "any")
            }
            for (size_t i = 0; i < st.count(); i++) {        // nothing made up
                const msglog::Entry& e = st.at(i);
                bool known = false;
                for (auto& m : g_model) known = known || (m.second.h.key.counter == e.counter && !memcmp(m.second.h.key.peer, st.peerOf(e.peer), 16) &&
                                                         m.second.h.key.incoming == ((e.flags & 1) != 0));
                MUST(known);
            }
            for (auto it = g_model.begin(); it != g_model.end();) {
                Msg& m = it->second;
                msglog::Head h;
                std::vector<uint8_t> t(m.title.size() + 1), c(m.content.size() + 1), f(m.fields.size() + 1);
                const bool there = st.get(m.h.key, &h, t.data(), t.size(), c.data(), c.size(), f.data(), f.size());
                const bool required = m.h.keep ? !m.maybe || (m.altKeep && m.h.keep) : newest3(it->first.first.first, m.h.key.counter);
                if (!there) { MUST(!required || m.maybeGone); it = g_model.erase(it); evicted++; continue; }
                m.maybeGone = false;
                MUST(h.titleLen == m.title.size() && h.contentLen == m.content.size() && h.fieldsLen == m.fields.size());
                MUST(!memcmp(t.data(), m.title.data(), m.title.size()) && !memcmp(c.data(), m.content.data(), m.content.size()) &&
                     !memcmp(f.data(), m.fields.data(), m.fields.size()));
                MUST(!memcmp(h.self, m.h.self, 16));
                MUST(h.ts == m.h.ts && h.hasId == m.h.hasId && (!h.hasId || !memcmp(h.msgid, m.h.msgid, 32)));
                const bool asNow = h.status == m.h.status && h.read == m.h.read && h.keep == m.h.keep;
                const bool asAlt = m.maybe && h.status == m.altStatus && h.read == m.altRead && h.keep == m.altKeep;
                MUST(asNow || asAlt);
                m.h.status = h.status; m.h.read = h.read; m.h.keep = h.keep; m.h.revision = h.revision; m.maybe = false;
                ++it;
            }
            fs.reboot();
            if (!flashWorks) continue;           // read with a dead flash: nothing was repaired or noted, read again
            st.lostReported();
            MUST(!st.lost().any);
            flightPut = false;
            if (life == 5) {                 // how much flash it takes, on a quiet history
                sizeBytes += fs.total(); sizeMsgs += g_model.size();
                for (auto& m : g_model) sizeChars += m.second.title.size() + m.second.content.size();
                break;
            }
            fs.budget = rnd(3) ? (long)rnd(30000) : (long)rnd(400);
            cuts++;
            while (!fs.dead) {
                const uint32_t op = rnd(100);
                if (op < 60 || g_model.empty()) {            // a new message
                    Msg m;
                    const int peer = (int)rnd(8);
                    peerOf(peer, m.h.key.peer);
                    peerOf(100 + (int)rnd(2), m.h.self);     // one of this radio's own addresses
                    m.h.key.counter = counter++;
                    m.h.key.incoming = rnd(2) != 0;
                    m.h.ts = 1796200000.0 + (double)rnd(1000000) + rnd(1000) / 1000.0;
                    m.h.status = (uint8_t)rnd(7);
                    m.h.read = rnd(2) != 0;
                    m.h.keep = rnd(10) == 0;
                    m.h.hasId = m.h.key.incoming && rnd(4) != 0;
                    if (m.h.hasId) for (auto& b : m.h.msgid) b = (uint8_t)rnd(256);
                    m.title = rnd(5) ? "" : "note";
                    m.content = text();
                    if (rnd(6) == 0) for (uint32_t i = rnd(200); i; i--) m.fields.push_back((char)rnd(256));
                    m.h.titleLen = (uint32_t)m.title.size(); m.h.contentLen = (uint32_t)m.content.size(); m.h.fieldsLen = (uint32_t)m.fields.size();
                    const MKey k{{peer, m.h.key.counter}, m.h.key.incoming};
                    flightPut = true; flightKey = k; flightMsg = m;
                    if (st.put(m.h, (const uint8_t*)m.title.data(), (const uint8_t*)m.content.data(), (const uint8_t*)m.fields.data())) {
                        flightPut = false;
                        g_model[k] = m;
                        puts_++;
                    } else if (!fs.dead) flightPut = false;  // refused without a cut: simply not stored
                } else if (op < 85) {                        // status / read / keep of a stored one
                    auto it = g_model.begin();
                    std::advance(it, rnd((uint32_t)g_model.size()));
                    Msg& m = it->second;
                    const uint8_t s = (uint8_t)rnd(7); const bool rd = rnd(2) != 0, kp = rnd(8) == 0 ? !m.h.keep : m.h.keep;
                    m.maybe = true; m.altStatus = m.h.status; m.altRead = m.h.read; m.altKeep = m.h.keep;
                    const bool ok = st.update(m.h.key, s, rd, kp, m.h.revision + 1);
                    if (ok || fs.dead) { const uint8_t os = m.h.status; const bool orr = m.h.read, ok2 = m.h.keep; m.h.status = s; m.h.read = rd; m.h.keep = kp;
                                         m.altStatus = os; m.altRead = orr; m.altKeep = ok2; if (ok) { m.maybe = false; m.h.revision++; } }
                    else m.maybe = false;
                } else if (op < 88) {                        // one message deleted (the kept list's delete)
                    auto it = g_model.begin();
                    std::advance(it, rnd((uint32_t)g_model.size()));
                    const bool ok = st.eraseOne(it->second.h.key);
                    if (ok) g_model.erase(it);
                    else if (fs.dead) it->second.maybeGone = true;   // may or may not have happened
                } else if (op < 90) {                        // a conversation deleted
                    const int peer = (int)rnd(8);
                    uint8_t a[16]; peerOf(peer, a);
                    const bool ok = st.erasePeer(a, counter);
                    if (ok) { for (auto it = g_model.begin(); it != g_model.end();) it = it->first.first.first == peer ? g_model.erase(it) : std::next(it); }
                    else if (fs.dead) {                      // may or may not have happened: both fine, forget what we knew of them
                        for (auto& m : g_model) if (m.first.first.first == peer) m.second.maybeGone = true;
                    }
                } else {                                     // make room
                    st.setLowBattery(rnd(10) == 0);
                    st.makeRoom(rnd(2) ? 20000 + rnd(60000) : rnd(20000), mustStay, nullptr);
                    st.setLowBattery(false);
                }
            }
        }
    }
    printf("message log: %ld histories, %ld power cuts, %ld messages stored, %ld left by making room.\n", rounds, cuts, puts_, evicted);
    printf("  a message was being stored at a cut and is gone: %ld times; a notice was raised %ld times (%ld naming the message)\n",
           inFlightLost, lostSeen, lostKnown);
    if (sizeMsgs) printf("  flash used: %.0f bytes per message (texts of %.0f characters on average)\n", (double)sizeBytes / sizeMsgs, (double)sizeChars / sizeMsgs);
    return 0;
}
