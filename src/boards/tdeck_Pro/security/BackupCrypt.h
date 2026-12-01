#pragma once
// An SD backup as one encrypted file (S.11.5 Back up now with a password): data.rsb.
//
//   "RSB1", salt (16), iterations (u32), check (16: the tag of an empty record, tells a wrong
//   password), then records: length (u16), last (u8), ChaCha20-Poly1305 ciphertext + tag. The
//   nonce counts up, "last" is authenticated, so a changed, missing or cut-off record shows.
//   Key: PBKDF2-HMAC-SHA256 of the password. It works on any radio that knows the password.
// Inside: entries  F <path len u16> <path> <size u32> <bytes>   a file of the flash
//                  S <len u16> <text>                           a line of nvs.txt
//                  E                                            the end
#include <Arduino.h>
#include <FS.h>
#include <stdint.h>

namespace backupcrypt {

constexpr size_t kChunk = 4096;
constexpr size_t kMinPass = 8;

// Key for a backup's header. ~1 s.
bool deriveKey(const char* pw, const uint8_t salt[16], uint32_t iter, uint8_t key[32]);

class Writer {
public:
    bool begin(File* f, const char* pw);
    bool put(const void* d, size_t n);
    bool end();                              // the last record
    ~Writer();
private:
    bool flush(bool last);
    File* f_ = nullptr;
    uint8_t key_[32];
    uint64_t n_ = 0;
    uint8_t* buf_ = nullptr;                 // kChunk plain + kChunk + 19 sealed
    size_t have_ = 0;
};

class Reader {
public:
    // Reads the header. false: not a backup file.
    bool begin(File* f);
    bool keyFromPassword(const char* pw, uint8_t key[32]) const;   // false: wrong password
    bool checkKey(const uint8_t key[32]) const;
    void useKey(const uint8_t key[32]);      // from the first record
    bool get(void* d, size_t n);             // exactly n bytes; false: damaged or over
    bool atEnd();                            // everything read, and the last record was there
    bool verify();                           // the whole file, from the first record
    ~Reader();
private:
    bool rewind();
    bool next();
    File* f_ = nullptr;
    uint8_t salt_[16], check_[16], key_[32];
    uint32_t iter_ = 0;
    uint64_t n_ = 0;
    uint8_t* buf_ = nullptr;
    size_t have_ = 0, at_ = 0;
    bool last_ = false;
};

}  // namespace backupcrypt
