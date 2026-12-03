#pragma once
// Announce stamps for Reticulum 1.6 networks (owner 2026-12-03).
//
// From Reticulum 1.6 on, a node drops an announce that carries no "stamp" by default (Transport
// STAMPS_ENFORCED): RatSpeak radios were invisible to Sideband, NomadNet and other 1.6 nodes. A
// stamp is proof of work tied to the destination, not to one announce:
//     SHA-256(destination hash 16 | public key 64 | name hash 10 | stamp 14) <= target(cost)
// (RNS Stamps.py stamp_valid, work block = the material itself), so a radio searches once,
// keeps it (NVS "rs_stamp") and puts it at the end of every announce's app_data, signed with it:
//     C1 | ext flags 00 | stamp (14) | link cost: fraction, integer (00 00: no stamp asked of links)
// (RNS Destination.announce). Nodes ask 23.5 by default; a stamp whose hash starts with 24 zero
// bits is below that target (about 2^24 tries). The search runs in the main loop a few ms at a
// time (tick); a PC can find it in seconds and give it ("stamp set", tools/stamp_for.py). Until
// then the radio announces as before, without one.
#include <stddef.h>
#include <stdint.h>

namespace annstamp {

constexpr size_t kStampLen = 14;
constexpr size_t kExtLen = 18;
constexpr uint8_t kZeroBits = 24;

// After an announce was built: its destination and the first 74 bytes of the announce data
// (public key 64, name hash 10). Starts the search when this destination has no stamp yet.
void note(const uint8_t dest[16], const uint8_t pubAndName[74]);

// A slice of the search (main loop): at most budgetUs microseconds.
void tick(uint32_t budgetUs);

// The block to append to the app_data of dest's announce, when its stamp is known.
bool ext(const uint8_t dest[16], uint8_t out[kExtLen]);

// The 90 bytes a stamp is searched for (console "stamp material", for tools/stamp_for.py).
bool material(uint8_t out[90]);

// A stamp found elsewhere: taken (and kept) only if it is good for this radio's material.
bool set(const uint8_t stamp[kStampLen]);

// One line for the console ("stamp").
void status(char* out, size_t cap);

// Test hook: forget the stored stamp (the next announce starts a new search).
void forget();

}  // namespace annstamp
