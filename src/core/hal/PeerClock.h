#pragma once
// Clock samples heard from other devices, for the T-Deck Pro check-in mode (devices that
// only listen a few minutes an hour must agree on the time to within a minute or so).
//
// Two sources, both free (no protocol change):
//   - Reticulum announces: random_hash = 5 random bytes || 5-byte big-endian wire time. A
//     sender whose clock is GPS/NTP synchronized puts its Unix time there (otherwise a small
//     logical counter, rejected by the plausibility checks of the consumer).
//   - LXMF messages: the sender's timestamp, set when the message is created.
// Writers run wherever frames are parsed; the app reads the newest sample with take().
//
// Every sample says who it came from (peer) and whether its signature was checked (verified).
// The raw announce frame is noted at once, unverified (anyone can send one); the same time is
// noted again, verified, when the node has checked that announce's signature and key
// (noteVerifiedAnnounce, within a few seconds). A message reaches note() only after it was
// validated. The app's "trust only saved contacts" option takes verified samples of saved
// contacts only; without it every sample counts, as before.
#include <Arduino.h>
#include <stdint.h>
#include <string.h>

#include <atomic>

namespace peerclock {

enum Source : uint8_t { NONE = 0, ANNOUNCE = 1, MESSAGE = 2 };

struct Sample {
    uint32_t senderSecs = 0;   // sender's Unix time
    uint32_t atMs = 0;         // millis() when it was heard
    uint8_t source = NONE;
    uint8_t peer[16] = {};     // the sender's destination (all zero: not known)
    bool verified = false;     // its signature was checked
};

namespace detail {
inline std::atomic<uint32_t> seq{0};
inline volatile uint32_t secs = 0, at = 0;
inline volatile uint8_t src = NONE;
inline uint8_t peer[16] = {};
inline volatile bool verified = false;
// The newest raw announce, until its signature is checked.
inline uint8_t pendPeer[16] = {};
inline volatile uint32_t pendSecs = 0, pendAt = 0;
}

inline void note(uint32_t senderSecs, Source s, const uint8_t* peer = nullptr, bool verified = false) {
    if (senderSecs < 1700000000u) return;           // logical counter / unset clock
    detail::seq.fetch_add(1, std::memory_order_acq_rel);   // odd: writing
    detail::secs = senderSecs;
    detail::at = millis();
    detail::src = s;
    if (peer) memcpy(detail::peer, peer, 16); else memset(detail::peer, 0, 16);
    detail::verified = verified;
    detail::seq.fetch_add(1, std::memory_order_acq_rel);   // even: stable
}

// A raw Reticulum packet as received from LoRa (RNode split header already removed).
// Only announces heard directly (hops == 0) count: a relayed one may be old.
inline void noteFrame(const uint8_t* p, size_t len) {
    if (!p || len < 2) return;
    const uint8_t flags = p[0];
    if ((flags & 0x03) != 0x01 || (flags & 0x80)) return;    // ANNOUNCE, no IFAC
    if (p[1] != 0) return;                                    // hops
    const size_t destAt = 2 + ((flags & 0x40) ? 16 : 0);     // [transport id] dest
    const size_t hdr = destAt + 16 + 1;                       // ... context
    const size_t off = hdr + 64 + 10 + 5;                     // pub, name_hash, rng half
    if (len < off + 5) return;
    uint64_t t = 0;
    for (int i = 0; i < 5; i++) t = (t << 8) | p[off + i];
    if (t >= 0xFFFFFFFFull) return;
    memcpy(detail::pendPeer, p + destAt, 16);
    detail::pendSecs = (uint32_t)t;
    detail::pendAt = millis();
    note((uint32_t)t, ANNOUNCE, p + destAt, false);
}

// The node accepted an announce of dest (signature and key checked): if it is the frame just
// noted, its time is noted again as verified, as heard then.
inline void noteVerifiedAnnounce(const uint8_t dest[16]) {
    if (!dest || !detail::pendAt || millis() - detail::pendAt > 5000 || memcmp(dest, detail::pendPeer, 16)) return;
    const uint32_t secs = detail::pendSecs, at = detail::pendAt;
    detail::pendAt = 0;
    note(secs, ANNOUNCE, dest, true);
    detail::at = at;                                  // (the time as it was on the air)
}

// Newest sample if it changed since lastSeq (lastSeq is updated).
inline bool take(uint32_t& lastSeq, Sample& out) {
    for (int tries = 0; tries < 4; tries++) {
        const uint32_t a = detail::seq.load(std::memory_order_acquire);
        if (a & 1) continue;
        if (a == lastSeq) return false;
        out.senderSecs = detail::secs;
        out.atMs = detail::at;
        out.source = detail::src;
        memcpy(out.peer, detail::peer, 16);
        out.verified = detail::verified;
        if (detail::seq.load(std::memory_order_acquire) == a) { lastSeq = a; return true; }
    }
    return false;
}

}  // namespace peerclock
