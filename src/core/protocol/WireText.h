#pragma once
// Message text compressed on the air (an option, OFF by default; owner 2026-12-02).
//
// With it on, the text of an outgoing message goes over the radio packed with TextPack (the
// message store's coder), when that is shorter:
//     content = FF 5A <TextPack version> <length of the text, 2 bytes big endian> <packed bytes>
// FF never starts UTF-8 text, so no real message looks like this. Every radio with this firmware
// unpacks such a message before it stores it, whether its own option is on or not; the stored
// message (both sides) is always the plain text. Other LXMF apps (Sideband, NomadNet, MeshChat)
// cannot read it: that is why it is off by default. The message is signed as sent (packed), so
// its id and delivery proof work as before. A message sent again from the store after a restart
// goes out as it is stored (plain).
#include <stddef.h>
#include <stdint.h>
#include <atomic>

#include "storage/TextPack.h"

namespace wiretext {

constexpr uint8_t kMagic0 = 0xFF, kMagic1 = 0x5A;
constexpr size_t kHead = 5;
constexpr size_t kMaxText = 1024;            // longer texts are sent as they are

inline std::atomic<bool>& enabledFlag() { static std::atomic<bool> on{false}; return on; }
inline bool enabled() { return enabledFlag().load(std::memory_order_relaxed); }
inline void setEnabled(bool on) { enabledFlag().store(on, std::memory_order_relaxed); }

// Who can read it: every radio with this firmware says so in its announce (LXMF app_data, the
// supported_functionality list: kSupportedFunction, see util/AnnounceData.cpp; other LXMF apps
// skip numbers they do not know). The sender packs only for a destination that said so
// (peerTakes, set by the app from what announces told it); others get plain text even with the
// option on. Without a hook (tests): everyone.
constexpr uint8_t kSupportedFunction = 0xD5;
using PeerTakes = bool (*)(const uint8_t dest[16]);
inline PeerTakes& peerTakesHook() { static PeerTakes h = nullptr; return h; }
inline bool peerTakes(const uint8_t dest[16]) { return !peerTakesHook() || peerTakesHook()(dest); }

inline bool isPacked(const uint8_t* c, size_t n) {
    return c && n >= kHead && c[0] == kMagic0 && c[1] == kMagic1 && c[2] == textpack::kVersion;
}
inline size_t textLength(const uint8_t* c) { return size_t(c[3]) << 8 | c[4]; }

// The packed form of text into out (cap bytes); 0 = not worth it / no memory / does not fit.
inline size_t pack(const uint8_t* text, size_t n, uint8_t* out, size_t cap) {
    if (!n || n > kMaxText || cap <= kHead + 1 || isPacked(text, n)) return 0;
    const size_t room = (cap - kHead) < n ? cap - kHead : n;
    const size_t p = textpack::pack(text, n, out + kHead, room);
    if (!p || kHead + p >= n) return 0;
    out[0] = kMagic0; out[1] = kMagic1; out[2] = textpack::kVersion;
    out[3] = uint8_t(n >> 8); out[4] = uint8_t(n);
    return kHead + p;
}

// The text of a packed content into out (cap bytes). 0 = not packed / damaged / too long.
inline size_t unpack(const uint8_t* c, size_t n, uint8_t* out, size_t cap) {
    if (!isPacked(c, n)) return 0;
    const size_t len = textLength(c);
    if (!len || len > kMaxText || len > cap) return 0;
    return textpack::unpack(c + kHead, n - kHead, out, len) ? len : 0;
}

}  // namespace wiretext
