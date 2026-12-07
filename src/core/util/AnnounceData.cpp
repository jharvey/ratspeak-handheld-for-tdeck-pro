#include "AnnounceData.h"
#include "DisplayName.h"

// LXMF announce app_data:
//   [display_name(bin), stamp_cost(nil|uint), supported_functionality(array)]
// Always emit fixarray(3) so Python LXMF doesn't default auto_compress=True for
// our destinations. stamp_cost=nil means no inbound stamp is required. Empty
// supported_functionality list = we do NOT support SF_COMPRESSION (bz2). The one number in it,
// 0xD5 (wiretext::kSupportedFunction), says "this radio reads over-air packed text" (RatSpeak
// only; LXMF's own SF_* values are small numbers and other apps ignore one they do not know).
rs::Bytes encodeAnnounceName(const String& name) {
    const size_t nameLen = handheld::displayNamePrefix(name.c_str(), name.length(), 31);
    uint8_t buf[7 + 31];
    size_t i = 0;
    buf[i++] = 0x93;                   // fixarray(3)
    buf[i++] = 0xC4;                   // bin 8
    buf[i++] = (uint8_t)nameLen;
    if (nameLen) { memcpy(buf + i, name.c_str(), nameLen); i += nameLen; }
    buf[i++] = 0xC0;                   // stamp_cost = nil (no stamp required)
    buf[i++] = 0x91;                   // fixarray(1): no SF_* of LXMF, our own one
    buf[i++] = 0xCC;                   // uint 8
    buf[i++] = 0xD5;                   // wiretext::kSupportedFunction
    return rs::Bytes(buf, i);
}
