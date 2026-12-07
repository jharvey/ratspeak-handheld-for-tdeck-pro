#pragma once
// Remote console over WiFi (Settings > WiFi > Remote console; console "netcon").
//
// While on and WiFi is connected, the unit dials out to a relay (tools/netcon/relay.py,
// normally on the build VM) and carries the serial console both ways: everything the
// firmware prints is copied to the relay, and lines the relay sends are run like lines
// typed on the USB console (the lock rules still apply). Off by default; settings in NVS
// "rs_ncon" (on, host, port, key).
//
// The unit makes the connection, so nothing on the PC or the phone has to accept one.
// Two relay addresses: the home one (plain TCP on the home network, tried first) and an
// internet one (TLS, checked against the Let's Encrypt roots: Tailscale Funnel on the relay
// machine), tried when the home one does not answer, e.g. on a phone hotspot.
// Both ends prove they know the shared key (HMAC-SHA256 over two random nonces) before
// any console data flows.
//
//   unit  -> relay   RSCON2 <name> <dest> <nonceU> <build>
//   relay -> unit    AUTH2 <nonceR> <hmac(key, "relay|RSCON2|" name "|" dest "|" build "|" nonceU "|" nonceR)>
//   unit  -> relay   OK <hmac(key, "unit|RSCON2|" name "|" dest "|" build "|" nonceR "|" nonceU)>
//   then the console, both ways, as text lines inside encrypted records (Rec in NetConsole.cpp).
// (Until 2026-12-01: "RSCON1", only the key check, no encryption. Not spoken any more.)
//
// Output is kept in a 64 KB ring (PSRAM) while the setting is on, so a new connection
// starts with the most recent console lines.
//
// Firmware update over WiFi (console "fwnet", sent by tools/fw_update.py through the relay):
// a second connection with the same key check, greeting "RSFW2 ..." instead of "RSCON2".
//   relay -> unit    IMG <size> <sha256 hex>   then <size> bytes   (or "NOIMG <why>")
//   unit  -> relay   DONE ok | FAIL <why>
// The image goes to the other app slot (hal/SysImage, the same path as the SD card update):
// checked for the app header, the RatSpeak marker and the SHA-256, then by the bootloader.
// The new firmware confirms itself 10 s after boot; if it crashes before that the old one
// starts again. Runs in its own task, so the radio keeps working during the download.
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

// Writes bytes to the console so the WiFi copy gets them too. A plain Serial.write() on
// the Serial object is bound by the compiler straight to HWCDC::write (the object's type
// is known), skipping the output copy; going through a pointer the compiler cannot see
// through keeps the call virtual. printf / print / println are not affected.
#if defined(SIMULATOR)
#define consoleWrite(b, n) Serial.write((b), (n))
#else
#include <Arduino.h>
inline void consoleWrite(const uint8_t* b, size_t n) {
    Print* volatile p = &Serial;
    p->write(b, n);
}
#endif

namespace netcon {

constexpr uint16_t kDefaultPort = 4404;

struct Cfg {
    bool on = false;
    char host[64] = "";
    uint16_t port = kDefaultPort;
    char key[48] = "";
    char pub[64] = "";          // internet relay, "host[:port]" (port 443 if left out); TLS
};

// Maps over WiFi (relay: tools/netcon/relay.py, greeting RSMAP3, own key only). The task asks
// the relay for a set's file list, the main loop (mapnetTick in StandaloneApp.cpp: the SD card is
// only used from there) marks the files the card does not have yet, the task fetches them one
// at a time into PSRAM and checks each one's CRC-32, the main loop writes it to the card. A
// relay serving another radio answers BUSY. Stopping keeps nothing half done: a file is written
// to a temporary name and renamed when complete.
struct MapEntry { uint32_t x, y, size, crc; uint8_t z, need; };
enum MapPhase { MAP_IDLE, MAP_LISTING, MAP_CHECK, MAP_GETTING, MAP_DONE, MAP_FAILED };
struct MapFile { const MapEntry* e; const uint8_t* data; size_t len; volatile int state; };   // 1 full, 2 written, 3 failed

#if defined(SIMULATOR)
inline bool mapStart(const char*) { return false; }
inline void mapStop() {}
inline void mapStatus(char* out, size_t cap) { snprintf(out, cap, "[MAPNET] not in simulator"); }
inline MapPhase mapPhase() { return MAP_IDLE; }
inline MapEntry* mapEntries(size_t* n) { *n = 0; return nullptr; }
inline void mapChecked(uint32_t, uint64_t) {}
inline MapFile* mapFile() { return nullptr; }
inline void load() {}
inline Cfg cfg() { return Cfg(); }
inline void set(const Cfg&) {}
inline void tick(bool, const char*, const char*) {}
inline int read() { return -1; }
inline const char* status() { return "not in simulator"; }
inline const char* lastError() { return ""; }
inline uint32_t sentKb() { return 0; }
inline uint32_t connects() { return 0; }
enum FwState { FW_IDLE, FW_RUNNING, FW_DONE, FW_FAILED };
inline bool fwStart(const char*) { return false; }
inline FwState fwState() { return FW_IDLE; }
inline const char* fwWhy() { return "not in simulator"; }
#else
void load();                    // NVS -> settings; installs the output copy when on
Cfg cfg();                      // current settings (copy)
void set(const Cfg& c);         // save to NVS and apply (reconnects)
// Main loop: WiFi state and this unit's name / address (sent in the greeting).
void tick(bool wifiUp, const char* name, const char* dest);
int read();                     // next byte the relay sent, -1 = none
const char* status();           // short status for the settings page / console
const char* lastError();        // why the last connection attempt failed
uint32_t sentKb();              // console KB sent since boot
uint32_t connects();            // connections made since boot
// Firmware over WiFi (see above). fwStart: false when it cannot start (fwWhy says why).
// FW_DONE = the new image is written and set to boot: the caller restarts the unit.
enum FwState { FW_IDLE, FW_RUNNING, FW_DONE, FW_FAILED };
bool fwStart(const char* marker);   // marker: text every RatSpeak build contains
FwState fwState();
const char* fwWhy();                // progress or the reason it failed
bool mapStart(const char* set);     // false: not now (mapStatus says why)
void mapStop();
void mapStatus(char* out, size_t cap);
MapPhase mapPhase();
MapEntry* mapEntries(size_t* n);    // in MAP_CHECK: the list, for the main loop to mark .need
void mapChecked(uint32_t files, uint64_t bytes);   // main loop: marking done (what is needed)
MapFile* mapFile();                 // in MAP_GETTING: a file to write when state == 1
#endif

}  // namespace netcon
