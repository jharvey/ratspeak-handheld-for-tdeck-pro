// Messages in the packed log: see MsgLog.h.
#include "MsgLog.h"

#include <stdlib.h>
#include <string.h>

#include "TextPack.h"

#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
#include <esp_heap_caps.h>
#endif

namespace msglog {
namespace {

constexpr size_t kWork = packedlog::kMaxPayload;             // a record; the same again for text being packed
constexpr uint8_t fIncoming = 1, fRead = 2, fKeep = 4, fHasId = 8, fPacked = 16;
constexpr size_t kFixed = 13;                                // flags, revision (4), time (8)

void* big(size_t n) {
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
    if (void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
    return malloc(n);
}
void* bigAgain(void* old, size_t oldBytes, size_t n) {
    void* p = big(n);
    if (p && old) memcpy(p, old, oldBytes < n ? oldBytes : n);
    if (p) free(old);
    return p;
}

size_t putVar(uint8_t* p, uint64_t v) {
    size_t n = 0;
    while (v >= 0x80) { p[n++] = (uint8_t)(v | 0x80); v >>= 7; }
    p[n++] = (uint8_t)v;
    return n;
}
// A varint from p[at..n). false = cut off or too long.
bool getVar(const uint8_t* p, size_t n, size_t& at, uint64_t& v) {
    v = 0;
    for (int shift = 0; shift < 64; shift += 7) {
        if (at >= n) return false;
        const uint8_t b = p[at++];
        v |= (uint64_t)(b & 0x7f) << shift;
        if (!(b & 0x80)) return true;
    }
    return false;
}
void put32(uint8_t* p, uint32_t v) { p[0] = (uint8_t)v; p[1] = (uint8_t)(v >> 8); p[2] = (uint8_t)(v >> 16); p[3] = (uint8_t)(v >> 24); }
uint32_t get32(const uint8_t* p) { return (uint32_t)p[0] | (uint32_t)p[1] << 8 | (uint32_t)p[2] << 16 | (uint32_t)p[3] << 24; }

uint8_t flagsOf(const Head& h) {
    return (uint8_t)((h.key.incoming ? fIncoming : 0) | (h.read ? fRead : 0) | (h.keep ? fKeep : 0) | (h.hasId ? fHasId : 0) |
                     (h.status & 7) << 5);
}

// The parts of a MSG payload.
struct Parsed {
    uint8_t flags = 0;
    uint32_t revision = 0;
    double ts = 0;
    uint64_t peer = 0, self = 0, counter = 0, titleLen = 0, contentLen = 0, fieldsLen = 0, textLen = 0;
    const uint8_t* id = nullptr;
    const uint8_t* text = nullptr;
    const uint8_t* fields = nullptr;
};
bool parseMsg(const uint8_t* p, size_t n, Parsed& m) {
    if (n < kFixed) return false;
    m.flags = p[0];
    m.revision = get32(p + 1);
    memcpy(&m.ts, p + 5, 8);
    size_t at = kFixed;
    if (!getVar(p, n, at, m.peer) || !getVar(p, n, at, m.self) || !getVar(p, n, at, m.counter)) return false;
    if (m.flags & fHasId) {
        if (at + 32 > n) return false;
        m.id = p + at;
        at += 32;
    }
    if (!getVar(p, n, at, m.titleLen) || !getVar(p, n, at, m.contentLen) || !getVar(p, n, at, m.fieldsLen) ||
        !getVar(p, n, at, m.textLen))
        return false;
    if (m.peer > 0xffff || m.self > 0xffff || m.titleLen > kWork || m.contentLen > kWork || m.fieldsLen > kWork || m.textLen > kWork) return false;
    if (at + m.textLen + m.fieldsLen != n) return false;      // exactly this long, nothing over
    if (!(m.flags & fPacked) && m.textLen != m.titleLen + m.contentLen) return false;
    m.text = p + at;
    m.fields = p + at + m.textLen;
    return true;
}

}  // namespace

Store::~Store() {
    free(list_);
    free(peer_);
    free(declaredIn_);
    free(work_);
}

int Store::peerIndex(const uint8_t peer[16]) const {
    for (size_t i = 0; i < peers_; i++)
        if (!memcmp(peer_[i], peer, 16)) return (int)i;
    return -1;
}

int Store::peerSlot(const uint8_t peer[16], bool make) {
    const int have = peerIndex(peer);
    if (have >= 0 || !make) return have;
    if (peers_ >= 0xffff) return -1;
    if (peers_ == peerCap_) {
        const size_t cap = peerCap_ ? peerCap_ * 2 : 16;
        void* a = bigAgain(peer_, peers_ * 16, cap * 16);
        if (!a) return -1;
        peer_ = (uint8_t(*)[16])a;
        void* b = bigAgain(declaredIn_, peers_ * sizeof(uint16_t), cap * sizeof(uint16_t));
        if (!b) return -1;
        declaredIn_ = (uint16_t*)b;
        peerCap_ = cap;
    }
    memcpy(peer_[peers_], peer, 16);
    declaredIn_[peers_] = 0;
    return (int)peers_++;
}

// Makes sure the segment the next record goes into says who `index` is.
bool Store::declare(uint16_t index) {
    for (int tries = 0; tries < 3; tries++) {
        const uint32_t seg = log_.nextSeg();
        if (declaredIn_[index] == (uint16_t)((seg & 0x7fff) + 1)) return true;
        uint8_t p[3 + 16];
        size_t n = putVar(p, index);
        memcpy(p + n, peer_[index], 16);
        packedlog::Loc loc;
        if (!log_.append(kPeer, p, n + 16, &loc)) return false;
        declaredIn_[index] = (uint16_t)((loc.seg & 0x7fff) + 1);
    }
    return true;
}

Entry* Store::findEntry(uint16_t peer, uint64_t counter, bool incoming) {
    for (size_t i = n_; i-- > 0;)            // new ones are asked for most
        if (list_[i].counter == counter && list_[i].peer == peer && ((list_[i].flags & fIncoming) != 0) == incoming) return &list_[i];
    return nullptr;
}

const Entry* Store::find(const Key& k) const {
    const int p = peerIndex(k.peer);
    return p < 0 ? nullptr : const_cast<Store*>(this)->findEntry((uint16_t)p, k.counter, k.incoming);
}

bool Store::addEntry(const Entry& e) {
    if (n_ == cap_) {
        const size_t cap = cap_ ? cap_ * 2 : 256;
        void* a = bigAgain(list_, n_ * sizeof(Entry), cap * sizeof(Entry));
        if (!a) return false;
        list_ = (Entry*)a;
        cap_ = cap;
    }
    list_[n_++] = e;
    return true;
}

void Store::visit(void* ctx, uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc loc) {
    ((Store*)ctx)->apply(kind, p, n, loc);
}

void Store::apply(uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc loc) {
    size_t at = 0;
    uint64_t a = 0, b = 0;
    if (kind == kPeer) {
        if (!getVar(p, n, at, a) || a > 0xfffe || at + 16 != n) return;
        // One address has one index for good (peerSlot): a record that says otherwise (another
        // address for a known index, or a second index for a known address) can only be damage
        // under a good checksum. Ignored: else the messages of one index could not be found.
        static const uint8_t zero[16] = {};
        if (a < peers_ && memcmp(peer_[a], zero, 16) && memcmp(peer_[a], p + at, 16)) return;
        { const int known = peerIndex(p + at); if (known >= 0 && (uint64_t)known != a) return; }
        while (peers_ <= a) {                // (indexes are given out in order: no big jumps)
            static const uint8_t none[16] = {};
            const size_t before = peers_;
            if (peers_ == peerCap_) {
                const size_t cap = peerCap_ ? peerCap_ * 2 : 16;
                void* x = bigAgain(peer_, peers_ * 16, cap * 16);
                void* y = x ? bigAgain(declaredIn_, peers_ * sizeof(uint16_t), cap * sizeof(uint16_t)) : nullptr;
                if (x) peer_ = (uint8_t(*)[16])x;
                if (y) declaredIn_ = (uint16_t*)y;
                if (!x || !y) return;
                peerCap_ = cap;
            }
            memcpy(peer_[peers_], none, 16);
            declaredIn_[peers_++] = 0;
            if (peers_ == before) return;
        }
        memcpy(peer_[a], p + at, 16);
        declaredIn_[a] = (uint16_t)((loc.seg & 0x7fff) + 1);
        return;
    }
    if (kind == kIntent) {
        if (n < 1) return;
        at = 1;
        if (!getVar(p, n, at, a) || !getVar(p, n, at, b) || at != n) return;
        intentOpen_ = true;
        memset(&intentKey_, 0, sizeof(intentKey_));
        intentKey_.counter = b;
        intentKey_.incoming = (p[0] & fIncoming) != 0;
        intentKey_.peer[0] = (uint8_t)a;     // the index for now: the address is filled in at the end
        intentKey_.peer[1] = (uint8_t)(a >> 8);
        return;
    }
    if (kind == kAck) { intentOpen_ = false; return; }
    if (kind == kMsg) {
        Parsed m;
        if (!parseMsg(p, n, m)) return;
        Entry e;
        e.counter = m.counter;
        e.idPrefix = m.id ? get32(m.id) : 0;
        e.off = loc.off;
        e.revision = m.revision;
        e.seg = (uint16_t)loc.seg;
        e.peer = (uint16_t)m.peer;
        e.flags = (uint8_t)(m.flags & ~fPacked);
        e.spare = 0;
        e.ts = m.ts > 0 && m.ts < 4294967295.0 ? (uint32_t)m.ts : 0;
        const bool incoming = (m.flags & fIncoming) != 0;
        if (Entry* old = findEntry(e.peer, e.counter, incoming)) *old = e;      // the later copy counts
        else addEntry(e);
        if (intentOpen_ && intentKey_.counter == m.counter && intentKey_.incoming == incoming &&
            (uint16_t)(intentKey_.peer[0] | intentKey_.peer[1] << 8) == e.peer)
            intentOpen_ = false;
        return;
    }
    if (kind == kUpd) {
        if (n < 5) return;
        at = 5;
        if (!getVar(p, n, at, a) || !getVar(p, n, at, b) || at != n || a > 0xffff) return;
        if (Entry* e = findEntry((uint16_t)a, b, (p[0] & fIncoming) != 0)) {
            const uint32_t rev = get32(p + 1);
            if (rev >= e->revision) {
                e->flags = (uint8_t)((e->flags & fHasId) | (p[0] & (fIncoming | fRead | fKeep | 0xE0)));
                e->revision = rev;
            }
        }
        return;
    }
    if (kind == kDelOne) {
        if (n < 1) return;
        at = 1;
        if (!getVar(p, n, at, a) || !getVar(p, n, at, b) || at != n || a > 0xffff) return;
        if (Entry* e = findEntry((uint16_t)a, b, (p[0] & fIncoming) != 0)) {
            const size_t i = (size_t)(e - list_);
            memmove(list_ + i, list_ + i + 1, (n_ - i - 1) * sizeof(Entry));
            n_--;
        }
        return;
    }
    if (kind == kDel) {
        if (!getVar(p, n, at, a) || !getVar(p, n, at, b) || at != n) return;
        size_t w = 0;
        for (size_t i = 0; i < n_; i++)
            if (!(list_[i].peer == a && list_[i].counter <= b)) list_[w++] = list_[i];
        n_ = w;
    }
}

bool Store::open() {
    n_ = 0;
    peers_ = 0;
    intentOpen_ = false;
    lost_ = Lost{};
    if (!work_) work_ = (uint8_t*)big(2 * kWork);
    if (!work_) return false;
    if (!log_.open(visit, this)) return false;
    for (size_t i = 0; i < peers_; i++)      // only the newest segment's declarations still count
        if (declaredIn_[i] != (uint16_t)((log_.newest() & 0x7fff) + 1)) declaredIn_[i] = 0;
    if (intentOpen_ || log_.stats().tornBytes) {
        lost_.any = true;
        if (intentOpen_) {
            const uint16_t idx = (uint16_t)(intentKey_.peer[0] | intentKey_.peer[1] << 8);
            lost_.key = intentKey_;
            memset(lost_.key.peer, 0, 16);
            if (idx < peers_) { memcpy(lost_.key.peer, peer_[idx], 16); lost_.known = true; }
        }
    }
    return true;
}

void Store::lostReported() {
    if (!lost_.any) return;
    if (intentOpen_) log_.append(kAck, nullptr, 0);
    intentOpen_ = false;
    lost_ = Lost{};
}

bool Store::appendMsg(const Head& h, uint16_t peer, uint16_t self, const uint8_t* title, const uint8_t* content,
                      const uint8_t* fields, packedlog::Loc* loc) {
    const size_t textLen = (size_t)h.titleLen + h.contentLen;
    if (textLen > kWork / 2 || h.fieldsLen > kWork / 2) return false;
    uint8_t* p = work_;
    uint8_t* text = work_ + kWork;
    if (h.titleLen) memcpy(text, title, h.titleLen);
    if (h.contentLen) memcpy(text + h.titleLen, content, h.contentLen);
    uint8_t flags = flagsOf(h);
    put32(p + 1, h.revision);
    memcpy(p + 5, &h.ts, 8);
    size_t at = kFixed;
    at += putVar(p + at, peer);
    at += putVar(p + at, self);
    at += putVar(p + at, h.key.counter);
    if (h.hasId) { memcpy(p + at, h.msgid, 32); at += 32; }
    at += putVar(p + at, h.titleLen);
    at += putVar(p + at, h.contentLen);
    at += putVar(p + at, h.fieldsLen);
    // The text packed, if that is smaller (it is, for anything that reads as text).
    uint8_t* packed = text + textLen;        // room behind the text: kWork - textLen >= textLen
    size_t stored = textLen ? textpack::pack(text, textLen, packed, textLen) : 0;
    if (stored && stored < textLen) flags |= fPacked;
    else { stored = textLen; packed = text; }
    at += putVar(p + at, stored);
    if (at + stored + h.fieldsLen > packedlog::kMaxPayload) return false;
    memcpy(p + at, packed, stored);
    at += stored;
    if (h.fieldsLen) memcpy(p + at, fields, h.fieldsLen);
    at += h.fieldsLen;
    p[0] = flags;
    return log_.append(kMsg, p, at, loc);
}

bool Store::put(const Head& h, const uint8_t* title, const uint8_t* content, const uint8_t* fields, bool journal) {
    if (!work_) return false;
    const int slot = peerSlot(h.key.peer, true);
    if (slot < 0) return false;
    const uint16_t peer = (uint16_t)slot;
    const int selfSlot = peerSlot(h.self, true);
    if (selfSlot < 0) return false;
    const uint16_t self = (uint16_t)selfSlot;
    if (!declare(peer) || !declare(self)) return false;
    uint8_t j[1 + 3 + 10];                   // the journal entry
    j[0] = h.key.incoming ? fIncoming : 0;
    size_t jn = 1 + putVar(j + 1, peer);
    jn += putVar(j + jn, h.key.counter);
    if (busy) busy(&h.key);
    bool ok = (!journal || log_.append(kIntent, j, jn)) && declare(peer) && declare(self);
    packedlog::Loc loc;
    ok = ok && appendMsg(h, peer, self, title, content, fields, &loc);
    if (ok && (declaredIn_[peer] != (uint16_t)((loc.seg & 0x7fff) + 1) || declaredIn_[self] != (uint16_t)((loc.seg & 0x7fff) + 1)))
        ok = declare(peer) && declare(self);                 // it opened a new segment
    if (ok) {
        Entry e;
        e.counter = h.key.counter;
        e.idPrefix = h.hasId ? get32(h.msgid) : 0;
        e.off = loc.off;
        e.revision = h.revision;
        e.seg = (uint16_t)loc.seg;
        e.peer = peer;
        e.flags = flagsOf(h);
        e.spare = 0;
        e.ts = h.ts > 0 && h.ts < 4294967295.0 ? (uint32_t)h.ts : 0;
        if (Entry* old = findEntry(peer, e.counter, h.key.incoming)) *old = e;
        else ok = addEntry(e);
    } else if (journal) {
        log_.append(kAck, nullptr, 0);       // the flash said no (not a power cut): nothing to report later
    }
    if (busy) busy(nullptr);
    return ok;
}

bool Store::update(const Key& k, uint8_t status, bool read, bool keep, uint32_t revision) {
    const int slot = peerIndex(k.peer);
    Entry* e = slot < 0 ? nullptr : findEntry((uint16_t)slot, k.counter, k.incoming);
    if (!e) return false;
    if (!declare((uint16_t)slot)) return false;
    uint8_t p[5 + 3 + 10];
    p[0] = (uint8_t)((k.incoming ? fIncoming : 0) | (read ? fRead : 0) | (keep ? fKeep : 0) | (status & 7) << 5);
    put32(p + 1, revision);
    size_t n = 5 + putVar(p + 5, (uint64_t)slot);
    n += putVar(p + n, k.counter);
    if (!log_.append(kUpd, p, n)) return false;
    e->flags = (uint8_t)((e->flags & fHasId) | p[0]);
    e->revision = revision;
    return true;
}

bool Store::erasePeer(const uint8_t peer[16], uint64_t through) {
    const int slot = peerIndex(peer);
    if (slot < 0) return true;
    uint8_t p[3 + 10];
    size_t n = putVar(p, (uint64_t)slot);
    n += putVar(p + n, through);
    if (!log_.append(kDel, p, n)) return false;
    size_t w = 0;
    for (size_t i = 0; i < n_; i++)
        if (!(list_[i].peer == (uint16_t)slot && list_[i].counter <= through)) list_[w++] = list_[i];
    n_ = w;
    return true;
}

size_t Store::sizeOf(const Entry& e) {
    const uint32_t newest = log_.newest();
    packedlog::Loc loc;
    loc.seg = newest - ((newest - e.seg) & 0xffff);
    loc.off = e.off;
    return log_.length(loc);
}

bool Store::eraseOne(const Key& k) {
    const int slot = peerIndex(k.peer);
    Entry* e = slot < 0 ? nullptr : findEntry((uint16_t)slot, k.counter, k.incoming);
    if (!e) return true;
    if (!declare((uint16_t)slot)) return false;
    uint8_t p[1 + 3 + 10];
    p[0] = k.incoming ? fIncoming : 0;
    size_t n = 1 + putVar(p + 1, (uint64_t)slot);
    n += putVar(p + n, k.counter);
    if (!log_.append(kDelOne, p, n)) return false;
    e = findEntry((uint16_t)slot, k.counter, k.incoming);    // (declare may not move the list, but be sure)
    if (e) {
        const size_t i = (size_t)(e - list_);
        memmove(list_ + i, list_ + i + 1, (n_ - i - 1) * sizeof(Entry));
        n_--;
    }
    return true;
}

bool Store::get(const Key& k, Head* h, uint8_t* title, size_t titleCap, uint8_t* content, size_t contentCap,
                uint8_t* fields, size_t fieldsCap) {
    const Entry* e = find(k);
    if (!e || !work_) return false;
    const uint32_t newest = log_.newest();
    packedlog::Loc loc;
    loc.seg = newest - ((newest - e->seg) & 0xffff);
    loc.off = e->off;
    uint8_t kind = 0;
    size_t n = 0;
    if (!log_.read(loc, &kind, work_, kWork, &n) || kind != kMsg) return false;
    Parsed m;
    if (!parseMsg(work_, n, m) || m.counter != k.counter) return false;
    if (h) {
        h->key = k;
        if (m.self < peers_) memcpy(h->self, peer_[m.self], 16); else memset(h->self, 0, 16);
        h->ts = m.ts;
        h->status = (uint8_t)(e->flags >> 5);                // as changed since: the list knows
        h->read = (e->flags & fRead) != 0;
        h->keep = (e->flags & fKeep) != 0;
        h->hasId = m.id != nullptr;
        h->revision = e->revision;
        if (m.id) memcpy(h->msgid, m.id, 32); else memset(h->msgid, 0, 32);
        h->titleLen = (uint32_t)m.titleLen;
        h->contentLen = (uint32_t)m.contentLen;
        h->fieldsLen = (uint32_t)m.fieldsLen;
    }
    if (title || content) {
        const size_t textLen = (size_t)(m.titleLen + m.contentLen);
        if (textLen > kWork) return false;
        const uint8_t* text = m.text;
        if (m.flags & fPacked) {
            uint8_t* plain = work_ + kWork;
            if (!textpack::unpack(m.text, (size_t)m.textLen, plain, textLen)) return false;
            text = plain;
        }
        if (title) { if (m.titleLen > titleCap) return false; memcpy(title, text, (size_t)m.titleLen); }
        if (content) { if (m.contentLen > contentCap) return false; memcpy(content, text + m.titleLen, (size_t)m.contentLen); }
    }
    if (fields) { if (m.fieldsLen > fieldsCap) return false; memcpy(fields, m.fields, (size_t)m.fieldsLen); }
    return true;
}

// The oldest segment goes; what must stay in it is appended again first, as it is now.
bool Store::makeRoom(uint32_t budget, MustStay mustStay, void* ctx, Dropped dropped) {
    for (int pass = 0; pass < 2048 && log_.stats().bytes > budget; pass++) {
        if (log_.stats().segments < 2 || lowBattery_) return false;
        const uint32_t oldest = log_.oldest();
        const uint16_t old16 = (uint16_t)oldest;
        const uint32_t before = log_.stats().bytes;
        const size_t oldSize = log_.segmentSize(oldest);
        // Would moving free anything? What stays is written again in full.
        size_t stay = 0;
        for (size_t i = 0; i < n_; i++)
            if (list_[i].seg == old16 && ((list_[i].flags & fKeep) || (mustStay && mustStay(ctx, list_[i])))) stay++;
        for (size_t i = 0; i < n_; i++) {
            Entry& e = list_[i];
            if (e.seg != old16 || !((e.flags & fKeep) || (mustStay && mustStay(ctx, e)))) continue;
            packedlog::Loc loc{oldest, e.off};
            uint8_t kind = 0;
            size_t n = 0;
            if (!log_.read(loc, &kind, work_, kWork, &n) || kind != kMsg || n < kFixed) { e.seg = (uint16_t)(old16 - 1); continue; }   // damaged: goes
            work_[0] = (uint8_t)((work_[0] & (fPacked | fHasId)) | (e.flags & (fIncoming | fRead | fKeep | 0xE0)));
            put32(work_ + 1, e.revision);
            Parsed pm;                                       // (its own address has to be said in that segment too)
            const uint16_t self = parseMsg(work_, n, pm) && pm.self < peers_ ? (uint16_t)pm.self : e.peer;
            if (!declare(e.peer) || !declare(self)) return false;
            packedlog::Loc to;
            if (!log_.append(kMsg, work_, n, &to)) return false;
            const uint16_t mark = (uint16_t)((to.seg & 0x7fff) + 1);
            if ((declaredIn_[e.peer] != mark || declaredIn_[self] != mark) && !(declare(e.peer) && declare(self))) return false;
            e.seg = (uint16_t)to.seg;
            e.off = to.off;
        }
        size_t w = 0;                        // the rest of that segment is forgotten
        for (size_t i = 0; i < n_; i++) {
            if (list_[i].seg != old16 && list_[i].seg != (uint16_t)(old16 - 1)) { list_[w++] = list_[i]; continue; }
            if (dropped) dropped(ctx, list_[i]);
        }
        n_ = w;
        if (!log_.dropOldest()) return false;
        if (stay && log_.stats().bytes + oldSize / 8 > before) {
            // Nearly all of it had to stay: going on would only wear the flash. Enough when a
            // whole round over the segments has brought nothing.
            if (pass >= (int)log_.stats().segments) return log_.stats().bytes <= budget;
        }
    }
    return log_.stats().bytes <= budget;
}

}  // namespace msglog
