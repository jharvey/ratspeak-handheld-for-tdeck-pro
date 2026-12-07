// Encrypted SD backup: see BackupCrypt.h.
#include "BackupCrypt.h"
#include "voice/ChaChaPoly.h"
#include "hal/SharedSPIBus.h"

#include <esp_heap_caps.h>
#include <esp_random.h>
#include <esp_system.h>
#include <string.h>
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"
#if defined(SIMULATOR)
#include "miniz.h"                    // sim/third_party/miniz (MIT)
#else
#include <esp32s3/rom/miniz.h>        // deflate and inflate from the ESP32-S3's ROM
#endif

namespace backupcrypt {
namespace {

constexpr uint32_t kIter = 40000;
constexpr char kMagic[4] = {'R', 'S', 'B', '1'};
constexpr size_t kHeader = 4 + 16 + 4 + 16;
constexpr size_t kBuf = 3 * kChunk + 19;     // plain, packed, sealed
constexpr uint8_t kLast = 1, kPacked = 2;

uint8_t* alloc(size_t n) {
    void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    return (uint8_t*)(p ? p : malloc(n));
}

// Tag of an empty record under a nonce no data record uses.
void checkOf(const uint8_t key[32], uint8_t out[16]) {
    uint8_t nonce[12];
    memset(nonce, 0xFF, sizeof(nonce));
    chachapoly::seal(key, nonce, nullptr, 0, nullptr, 0, out);
}

bool writeAll(File* f, const uint8_t* d, size_t n) {
    SharedSPILock l;
    return f->write(d, n) == n;
}

bool readAll(File* f, uint8_t* d, size_t n) {
    SharedSPILock l;
    while (n) {
        const size_t r = f->read(d, n);
        if (!r || r > n) return false;
        d += r;
        n -= r;
    }
    return true;
}

}  // namespace

bool deriveKey(const char* pw, const uint8_t salt[16], uint32_t iter, uint8_t key[32]) {
    mbedtls_md_context_t md;
    mbedtls_md_init(&md);
    int rc = mbedtls_md_setup(&md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    if (rc == 0) rc = mbedtls_pkcs5_pbkdf2_hmac(&md, (const unsigned char*)pw, strlen(pw), salt, 16, iter, 32, key);
    mbedtls_md_free(&md);
    return rc == 0;
}

// ---- Writer -------------------------------------------------------------------------------------
bool Writer::begin(File* f, const char* pw) {
    f_ = f;
    n_ = 0;
    have_ = 0;
    buf_ = alloc(kBuf);
    if (!buf_) return false;
    z_ = alloc(sizeof(tdefl_compressor));        // without it the backup is simply not packed
    uint8_t h[kHeader];
    memcpy(h, kMagic, 4);
    esp_fill_random(h + 4, 16);
    const uint32_t it = kIter;
    memcpy(h + 20, &it, 4);
    if (!deriveKey(pw, h + 4, it, key_)) return false;
    checkOf(key_, h + 24);
    return writeAll(f_, h, sizeof(h));
}

bool Writer::flush(bool last) {
    uint8_t* out = buf_ + 2 * kChunk;
    const uint8_t* data = buf_;
    size_t len = have_;
    uint8_t flags = last ? kLast : 0;
    if (z_ && have_ >= 64) {                     // packed, if that is smaller
        tdefl_compressor* z = (tdefl_compressor*)z_;
        uint8_t* packed = buf_ + kChunk;
        size_t in = have_, got = have_ - 1;
        if (tdefl_init(z, nullptr, nullptr, 128) == TDEFL_STATUS_OKAY &&
            tdefl_compress(z, buf_, &in, packed, &got, TDEFL_FINISH) == TDEFL_STATUS_DONE && in == have_ && got < have_) {
            data = packed;
            len = got;
            flags |= kPacked;
        }
    }
    out[0] = (uint8_t)(len >> 8);
    out[1] = (uint8_t)len;
    out[2] = flags;
    uint8_t nonce[12];
    chachapoly::noiseNonce(n_++, nonce);
    chachapoly::seal(key_, nonce, out, 3, data, len, out + 3);
    const size_t n = 3 + len + 16;
    have_ = 0;
    return writeAll(f_, out, n);
}

bool Writer::put(const void* d, size_t n) {
    const uint8_t* p = (const uint8_t*)d;
    while (n) {
        if (have_ == kChunk && !flush(false)) return false;
        const size_t k = kChunk - have_ < n ? kChunk - have_ : n;
        memcpy(buf_ + have_, p, k);
        have_ += k;
        p += k;
        n -= k;
    }
    return true;
}

bool Writer::end() { return flush(true); }

Writer::~Writer() {
    mbedtls_platform_zeroize(key_, sizeof(key_));
    if (buf_) mbedtls_platform_zeroize(buf_, kBuf);
    if (z_) mbedtls_platform_zeroize(z_, sizeof(tdefl_compressor));
    free(buf_);
    free(z_);
}

// ---- Reader -------------------------------------------------------------------------------------
bool Reader::begin(File* f) {
    f_ = f;
    uint8_t h[kHeader];
    if (!readAll(f_, h, sizeof(h)) || memcmp(h, kMagic, 4)) return false;
    memcpy(salt_, h + 4, 16);
    memcpy(&iter_, h + 20, 4);
    memcpy(check_, h + 24, 16);
    if (iter_ < 1000 || iter_ > 1000000) return false;       // a made-up header must not hang the radio
    buf_ = alloc(kBuf);
    z_ = alloc(sizeof(tinfl_decompressor));
    return buf_ != nullptr && z_ != nullptr;
}

bool Reader::checkKey(const uint8_t key[32]) const {
    uint8_t c[16], d = 0;
    checkOf(key, c);
    for (int i = 0; i < 16; i++) d |= (uint8_t)(c[i] ^ check_[i]);
    return d == 0;
}

bool Reader::keyFromPassword(const char* pw, uint8_t key[32]) const {
    return deriveKey(pw, salt_, iter_, key) && checkKey(key);
}

bool Reader::rewind() {
    SharedSPILock l;
    n_ = 0;
    have_ = at_ = 0;
    last_ = false;
    return f_->seek(kHeader);
}

void Reader::useKey(const uint8_t key[32]) {
    memcpy(key_, key, 32);
    rewind();
}

bool Reader::next() {
    if (last_) return false;
    uint8_t h[3];
    uint8_t* sealed = buf_ + 2 * kChunk;
    if (!readAll(f_, h, 3)) return false;
    const size_t n = (size_t)h[0] << 8 | h[1];
    if (n > kChunk || h[2] > (kLast | kPacked) || (!n && !(h[2] & kLast))) return false;
    if (!readAll(f_, sealed, n + 16)) return false;
    uint8_t nonce[12];
    chachapoly::noiseNonce(n_++, nonce);
    const bool packed = (h[2] & kPacked) != 0;
    uint8_t* opened = packed ? buf_ + kChunk : buf_;
    if (!chachapoly::open(key_, nonce, h, 3, sealed, n, opened)) return false;
    size_t len = n;
    if (packed) {                                // (after the tag checked out: these bytes are the writer's)
        tinfl_decompressor* z = (tinfl_decompressor*)z_;
        tinfl_init(z);
        size_t in = n, out = kChunk;
        if (tinfl_decompress(z, opened, &in, buf_, buf_, &out, TINFL_FLAG_USING_NON_WRAPPING_OUTPUT_BUF) != TINFL_STATUS_DONE ||
            in != n || !out)
            return false;
        len = out;
    }
    have_ = len;
    at_ = 0;
    last_ = (h[2] & kLast) != 0;
    return true;
}

bool Reader::get(void* d, size_t n) {
    uint8_t* p = (uint8_t*)d;
    while (n) {
        if (at_ == have_ && !next()) return false;
        const size_t k = have_ - at_ < n ? have_ - at_ : n;
        if (p) { memcpy(p, buf_ + at_, k); p += k; }
        at_ += k;
        n -= k;
    }
    return true;
}

bool Reader::atEnd() {
    if (at_ == have_ && !last_) next();                      // a last record may be empty
    return last_ && at_ == have_;
}

bool Reader::verify() {
    if (!rewind()) return false;
    while (!last_) {
        if (!next()) return false;
        yield();
    }
    return rewind();
}

Reader::~Reader() {
    mbedtls_platform_zeroize(key_, sizeof(key_));
    if (buf_) mbedtls_platform_zeroize(buf_, kBuf);
    if (z_) mbedtls_platform_zeroize(z_, sizeof(tinfl_decompressor));
    free(buf_);
    free(z_);
}

}  // namespace backupcrypt
