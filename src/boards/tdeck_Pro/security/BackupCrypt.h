#pragma once
// An SD backup as one encrypted file (S.11.5 Back up now with a password): data.rsb.
//
//   "RSB1", salt (16), iterations (u32), check (16: the tag of an empty record, tells a wrong
//   password), then records: length (u16), flags (u8: bit 0 = the last record, bit 1 = packed),
//   ChaCha20-Poly1305 ciphertext + tag. The nonce counts up, the flags are authenticated, so a
//   changed, missing or cut-off record shows.
//   Packed (since 2026-12-02): the record's 4 KB of plain data were deflated before they were
//   encrypted, when that made them smaller (text and settings: to about a third). A backup made
//   before reads as before; one made now is not read by firmware older than that.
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
    uint8_t* buf_ = nullptr;                 // kChunk plain + kChunk packed + kChunk + 19 sealed
    void* z_ = nullptr;                      // the deflater's state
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
    void* z_ = nullptr;                      // the inflater's state
    size_t have_ = 0, at_ = 0;
    bool last_ = false;
};

}  // namespace backupcrypt
