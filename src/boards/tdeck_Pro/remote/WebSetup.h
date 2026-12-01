#pragma once
// Setup page for a phone or a PC (Settings > Identity > Phone / PC setup page; console "web").
//
// A very small HTTP server that runs only while that screen is open: it serves one page
// (WebPage.inc, no outside files) and a handful of POST calls the page makes. It knows nothing
// about contacts or groups: the app gives it a handler (StandaloneApp.cpp "Setup page").
//
// Who gets in, and what others on the WiFi see:
//   * a random 8-digit code per opening, shown on the radio's screen. It is in the QR code's link
//     after '#', which a browser never sends; on a PC it is typed.
//   * each browser session starts with a key exchange (X25519); the shared secret with the code
//     mixed in keys ChaCha20-Poly1305 for every call and answer, with a counter (nothing can be
//     replayed). So listening in gives nothing, and without the code no record opens. Only the
//     page itself, which says nothing about anybody, goes in the clear.
//   * 5 records that do not open (a wrong code) = blown() and the app closes the page;
//   * a new login ends the older one; the Host header must be the address the radio shows; calls
//     need a header a plain form of another web site cannot send.
// Not covered: someone who can change what the phone receives (a rogue access point) could send a
// changed page. On the radio's own hotspot that is not possible without its WPA2 password.
// Everything runs in the main loop (tick()), never blocking.
#include <stddef.h>
#include <stdint.h>

namespace websetup {

// The fields of a POST body (application/x-www-form-urlencoded).
struct Form {
    const char* body = "";
    size_t len = 0;
    // Value of a field, decoded; false = not there. Cut to cap - 1. Zero bytes are dropped.
    bool get(const char* key, char* out, size_t cap) const;
};

struct Handler {
    // The whole state as JSON into out; bytes, 0 = did not fit.
    size_t (*state)(char* out, size_t cap);
    // A change ("contact", "contactdel", "group", "groupdel", "name", "close").
    // nullptr = done, else the reason it was refused (shown on the page).
    const char* (*act)(const char* what, const Form& f);
};

constexpr uint16_t kPort = 80;

bool start(const Handler& h, const char* host);   // host: "192.168.1.5", as the browser will send it
void stop();
bool running();
void tick();
const char* code();           // "12345678"
bool loggedIn();
bool blown();                 // 5 wrong codes: close the page
uint32_t lastUseMs();         // millis() of the last good call (or start)
uint32_t changes();           // counts up with each login, for redrawing the screen

// One request, complete in req (tests call this directly). Fills the answer's head; a body in
// *body (flash or scratch). Bytes of the head; 0 = the request is not complete yet.
size_t answer(const char* req, size_t n, char* head, size_t headCap, const char** body, size_t* bodyLen,
              char* scratch, size_t scratchCap);

}  // namespace websetup
