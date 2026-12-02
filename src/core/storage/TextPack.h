#pragma once
// Heavy compression for short texts (stored messages): a context-mixing coder (orders 1 to 5
// and a word model, mixed, binary arithmetic coded: the family of lpaq), started for every text
// from the same trained state. The training text (TextPackPrime.inc) holds what radios send
// each other: the firmware's own message forms (location, battery, marker, cards, SOS, ATAK),
// quick replies and everyday phrases. So a 50-character message, which a general compressor
// cannot shrink at all, comes out at about a third; the firmware's own forms at a fifth or less.
//
// Speed is not the aim (data on the unit is): a text costs one copy of the trained state
// (~450 KB, PSRAM) and a few microseconds per bit on the radio.
//
// THE FORMAT IS FROZEN BY kVersion. Anything that changes a single coded bit (the training
// text, a table size, a constant of the model) needs a new version number, and the old version
// must stay decodable for as long as stored messages may carry it. All integer arithmetic: the
// radio and the simulator code the same bits.
#include <stddef.h>
#include <stdint.h>

namespace textpack {

constexpr uint8_t kVersion = 1;

// Memory for the model (two copies of the state, ~900 KB) and its training. false = no memory.
// Called by pack / unpack on first use; call it early to do the work at a quiet moment.
bool begin();
void end();                                  // gives the memory back

// Upper bound of what pack() may write for n bytes.
constexpr size_t bound(size_t n) { return n + n / 8 + 16; }

// Compresses in[0..n) into out. Bytes written; 0 = n is 0, no memory, or it did not fit in cap
// (bytes that are not text can grow: the caller then stores them as they are).
// The length n is not stored: the caller keeps it.
size_t pack(const uint8_t* in, size_t n, uint8_t* out, size_t cap);

// The inverse: exactly outLen bytes into out. false = no memory (damage cannot be told from
// the bits alone: the caller's checksum over the record does that).
bool unpack(const uint8_t* in, size_t n, uint8_t* out, size_t outLen);

}  // namespace textpack
