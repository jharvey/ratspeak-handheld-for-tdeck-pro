#pragma once
// X25519 (RFC 7748), portable (after TweetNaCl, public domain): the same code on the radio and in
// the simulator. Used by the setup page's key exchange (remote/WebSetup.cpp).
#include <stdint.h>

// out = clamp(scalar) * u. All 32 bytes, little endian.
void x25519(uint8_t out[32], const uint8_t scalar[32], const uint8_t u[32]);
