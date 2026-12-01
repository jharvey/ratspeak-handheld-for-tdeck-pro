#include "security/SecretVault.h"

#include <Preferences.h>
#include <esp_partition.h>
#include <esp_system.h>
#include <string.h>
#include "mbedtls/gcm.h"
#include "mbedtls/md.h"
#include "mbedtls/pkcs5.h"
#include "mbedtls/platform_util.h"
#include "mbedtls/sha256.h"

namespace vault {
namespace {

// Built-in password used until the user sets one. It is public (open source);
// its value comes from being combined with the per-device salt + chip MAC.
constexpr const char* kDefaultPassword = "ratspeak-tdeck-pro-default-v1";
constexpr const char* kNs = "rs_vault";
constexpr uint32_t kIterations = 10000;       // the built-in password (public anyway)
constexpr uint32_t kIterCustom = 40000;       // the owner's: ~1 s a try on the S3, as much offline
constexpr size_t kSaltLen = 16, kKeyLen = 32, kNonceLen = 12, kTagLen = 16;

uint8_t  g_key[kKeyLen];
bool     g_unlocked = false;
bool     g_custom = false;
bool     g_ready = false;
uint8_t  g_dataKey[64];
bool     g_haveDataKey = false;

// Everything about the password in one record, so a power cut leaves the old one or the new one,
// never half of each. Two copies: NVS ("rs_vault" / "rec") and the last 4 KB of the core dump
// partition (a dump is never that long). The newer good one wins, so blanking the settings over
// USB does not take the lock away, and the data key is not lost with a damaged NVS.
struct Rec {
    uint32_t magic;                       // kRecMagic
    uint32_t seq;                         // counts up with every change
    uint8_t  custom;                      // the owner's password (else the built-in one)
    uint8_t  enc;                         // Enc: state of the encrypted data partition
    uint8_t  pad[2];
    uint32_t iter;
    uint8_t  salt[kSaltLen];
    uint8_t  ver[32];
    uint8_t  dkNonce[kNonceLen];          // the data key, sealed with a key from the password
    uint8_t  dkCt[64];
    uint8_t  dkTag[kTagLen];
    uint8_t  sum[8];                      // first 8 bytes of SHA-256 over the rest
};
constexpr uint32_t kRecMagic = 0x31525652;                  // "RVR1"
Rec g_rec = {};

void recSum(const Rec& r, uint8_t out[8]) {
    uint8_t h[32];
    mbedtls_sha256((const uint8_t*)&r, offsetof(Rec, sum), h, 0);
    memcpy(out, h, 8);
}

bool recGood(const Rec& r) {
    uint8_t s[8];
    if (r.magic != kRecMagic || r.iter < 1000 || r.iter > 10000000 || r.enc > DECRYPTING) return false;
    recSum(r, s);
    return !memcmp(s, r.sum, 8);
}

#if !defined(SIMULATOR)
const esp_partition_t* sparePart() {
    return esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_DATA_COREDUMP, nullptr);
}
bool recReadSpare(Rec& r) {
    const esp_partition_t* p = sparePart();
    return p && p->size >= 0x2000 && esp_partition_read(p, p->size - 0x1000, &r, sizeof(r)) == ESP_OK && recGood(r);
}
bool recWriteSpare(const Rec& r) {
    const esp_partition_t* p = sparePart();
    return p && p->size >= 0x2000 && esp_partition_erase_range(p, p->size - 0x1000, 0x1000) == ESP_OK &&
           esp_partition_write(p, p->size - 0x1000, &r, sizeof(r)) == ESP_OK;
}
#else
bool recReadSpare(Rec& r) {                      // (a file of its own in the simulator's settings)
    Preferences p;
    if (!p.begin("sim_spare", true)) return false;
    const bool ok = p.getBytes("rec", &r, sizeof(r)) == sizeof(r) && recGood(r);
    p.end();
    return ok;
}
bool recWriteSpare(const Rec& r) {
    Preferences p;
    if (!p.begin("sim_spare", false)) return false;
    const bool ok = p.putBytes("rec", &r, sizeof(r)) == sizeof(r);
    p.end();
    return ok;
}
#endif

bool recReadNvs(Rec& r) {
    Preferences p;
    if (!p.begin(kNs, true)) return false;
    const bool ok = p.getBytes("rec", &r, sizeof(r)) == sizeof(r) && recGood(r);
    p.end();
    return ok;
}

bool recWriteNvs(const Rec& r) {
    Preferences p;
    if (!p.begin(kNs, false)) return false;
    const bool ok = p.putBytes("rec", &r, sizeof(r)) == sizeof(r);
    p.end();
    return ok;
}

// The new record becomes the valid one (NVS first). false: nothing changed.
bool recSave(Rec r) {
    r.magic = kRecMagic;
    r.seq = g_rec.seq + 1;
    recSum(r, r.sum);
    if (!recWriteNvs(r)) return false;
    if (!recWriteSpare(r)) Serial.println("[VAULT] second copy not written");
    g_rec = r;
    return true;
}

// Key that seals the data key, from the password's key.
void wrapKey(const uint8_t key[kKeyLen], uint8_t out[32]) {
    uint8_t in[kKeyLen + 8];
    memcpy(in, key, kKeyLen);
    memcpy(in + kKeyLen, "data-key", 8);
    mbedtls_sha256(in, sizeof(in), out, 0);
    mbedtls_platform_zeroize(in, sizeof(in));
}

bool dkSeal(Rec& r, const uint8_t key[kKeyLen], const uint8_t dk[64]) {
    uint8_t w[32];
    wrapKey(key, w);
    esp_fill_random(r.dkNonce, sizeof(r.dkNonce));
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, w, 256);
    if (rc == 0) rc = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, 64, r.dkNonce, kNonceLen, nullptr, 0,
                                                dk, r.dkCt, kTagLen, r.dkTag);
    mbedtls_gcm_free(&g);
    mbedtls_platform_zeroize(w, sizeof(w));
    return rc == 0;
}

bool dkOpen(const Rec& r, const uint8_t key[kKeyLen], uint8_t dk[64]) {
    uint8_t w[32];
    wrapKey(key, w);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, w, 256);
    if (rc == 0) rc = mbedtls_gcm_auth_decrypt(&g, 64, r.dkNonce, kNonceLen, nullptr, 0, r.dkTag, kTagLen, r.dkCt, dk);
    mbedtls_gcm_free(&g);
    mbedtls_platform_zeroize(w, sizeof(w));
    return rc == 0;
}

// out = key[32] | verifier seed[32]
bool derive(const char* pw, const uint8_t* salt, uint32_t iter, uint8_t out[64]) {
    uint8_t mac[6] = {};
    esp_efuse_mac_get_default(mac);
    const size_t pwLen = strlen(pw);
    const size_t inLen = pwLen + 1 + sizeof(mac);
    uint8_t* in = (uint8_t*)malloc(inLen);
    if (!in) return false;
    memcpy(in, pw, pwLen);
    in[pwLen] = 0;                          // separator
    memcpy(in + pwLen + 1, mac, sizeof(mac));

    mbedtls_md_context_t md;
    mbedtls_md_init(&md);
    int rc = mbedtls_md_setup(&md, mbedtls_md_info_from_type(MBEDTLS_MD_SHA256), 1);
    if (rc == 0) rc = mbedtls_pkcs5_pbkdf2_hmac(&md, in, inLen, salt, kSaltLen, iter, 64, out);
    mbedtls_md_free(&md);
    mbedtls_platform_zeroize(in, inLen);
    free(in);
    return rc == 0;
}

void verifierOf(const uint8_t seed[32], uint8_t ver[32]) {
    mbedtls_sha256(seed, 32, ver, 0);
}

bool ctEqual(const uint8_t* a, const uint8_t* b, size_t n) {
    uint8_t d = 0;
    for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
    return d == 0;
}

bool tryPassword(const char* pw, bool keepKey) {
    uint8_t dk[64], ver[32];
    if (!derive(pw, g_rec.salt, g_rec.iter, dk)) return false;
    verifierOf(dk + 32, ver);
    const bool ok = ctEqual(ver, g_rec.ver, sizeof(ver));
    if (ok && keepKey) {
        memcpy(g_key, dk, kKeyLen);
        g_unlocked = true;
        if (g_rec.enc != ENC_OFF && !g_haveDataKey) {
            g_haveDataKey = dkOpen(g_rec, g_key, g_dataKey);
            if (!g_haveDataKey) Serial.println("[VAULT] the data key cannot be opened");
        }
    }
    mbedtls_platform_zeroize(dk, sizeof(dk));
    return ok;
}

void toHex(const uint8_t* b, size_t n, String& out) {
    static const char* hx = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) { out += hx[b[i] >> 4]; out += hx[b[i] & 15]; }
}

int hexVal(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    return -1;
}

bool fromHex(const char* s, size_t len, uint8_t* out) {
    for (size_t i = 0; i < len / 2; i++) {
        const int h = hexVal(s[2 * i]), l = hexVal(s[2 * i + 1]);
        if (h < 0 || l < 0) return false;
        out[i] = (uint8_t)((h << 4) | l);
    }
    return true;
}

}  // namespace

bool setPassword(const char* pw) {
    const bool custom = pw && *pw;
    // Encrypted data needs the owner's password, and the data key in hand to seal it again.
    if (g_rec.enc != ENC_OFF && (!custom || !g_haveDataKey)) return false;
    Rec r = g_rec;
    uint8_t dk[64];
    r.custom = custom ? 1 : 0;
    r.iter = custom ? kIterCustom : kIterations;
    esp_fill_random(r.salt, sizeof(r.salt));
    if (!derive(custom ? pw : kDefaultPassword, r.salt, r.iter, dk)) return false;
    verifierOf(dk + 32, r.ver);
    bool ok = g_rec.enc == ENC_OFF || dkSeal(r, dk, g_dataKey);
    ok = ok && recSave(r);
    if (ok) {
        memcpy(g_key, dk, kKeyLen);
        g_custom = custom;
        g_unlocked = true;
        g_ready = true;
        Serial.printf("[VAULT] new %s key\n", custom ? "custom" : "default");
    }
    mbedtls_platform_zeroize(dk, sizeof(dk));
    return ok;
}

bool g_loaded = false, g_have = false;

void load() {
    if (g_loaded) return;
    g_loaded = true;
    Rec nvs = {}, spare = {};
    const bool inNvs = recReadNvs(nvs), inSpare = recReadSpare(spare);
    bool& have = g_have;
    have = inNvs || inSpare;
    if (inNvs && (!inSpare || nvs.seq >= spare.seq)) {
        g_rec = nvs;
        if (!inSpare || spare.seq != nvs.seq) recWriteSpare(nvs);
    } else if (inSpare) {
        g_rec = spare;
        Serial.println("[VAULT] settings copy missing or older: taken from the second copy");
        recWriteNvs(spare);
    } else {                                         // before 2026-12: four separate settings
        Preferences p;
        if (p.begin(kNs, true)) {
            Rec r = {};
            have = p.getBytes("salt", r.salt, kSaltLen) == kSaltLen && p.getBytes("ver", r.ver, sizeof(r.ver)) == sizeof(r.ver);
            r.iter = p.getUInt("it", kIterations);
            r.custom = p.getUChar("custom", 0) != 0;
            p.end();
            if (have) have = recSave(r);
        }
        if (have && p.begin(kNs, false)) {
            for (const char* k : {"salt", "ver", "it", "custom"}) p.remove(k);
            p.end();
            Serial.println("[VAULT] password settings moved into one record");
        }
    }
    g_custom = have && g_rec.custom;
}

bool begin() {
    const uint32_t t0 = millis();
    load();
    if (!g_have) {
        g_rec = Rec{};
        if (!setPassword(nullptr)) { Serial.println("[VAULT] init failed"); return false; }
    } else if (g_custom) {
        g_ready = true;                       // waits for unlock(pw)
        Serial.println("[VAULT] custom password set: locked until unlock");
        return true;
    } else if (!tryPassword(kDefaultPassword, true)) {
        // Default changed or vault data damaged: old secrets are unreadable either way.
        Serial.println("[VAULT] default key mismatch, re-initialising (saved secrets lost)");
        g_rec.enc = ENC_OFF;
        if (!setPassword(nullptr)) return false;
    }
    g_ready = true;
    Serial.printf("[VAULT] unlocked (default password) in %u ms\n", (unsigned)(millis() - t0));
    return true;
}

uint8_t encState() { return g_rec.enc; }
const uint8_t* dataKey() { return g_haveDataKey ? g_dataKey : nullptr; }

bool encBegin(const char* pw) {
    if (g_rec.enc != ENC_OFF || !g_custom || !pw || strlen(pw) < kEncPassMin) return false;
    uint8_t dk[64], ver[32];
    if (!derive(pw, g_rec.salt, g_rec.iter, dk)) return false;
    verifierOf(dk + 32, ver);
    bool ok = ctEqual(ver, g_rec.ver, sizeof(ver));
    if (ok) {
        Rec r = g_rec;
        uint8_t key[64];
        esp_fill_random(key, sizeof(key));
        r.enc = ENCRYPTING;
        ok = dkSeal(r, dk, key) && recSave(r);
        if (ok) { memcpy(g_dataKey, key, sizeof(key)); g_haveDataKey = true; }
        mbedtls_platform_zeroize(key, sizeof(key));
    }
    mbedtls_platform_zeroize(dk, sizeof(dk));
    return ok;
}

bool encSet(uint8_t state) {
    Rec r = g_rec;
    r.enc = state;
    if (state == ENC_OFF) {                          // the key is of no use any more
        memset(r.dkNonce, 0, sizeof(r.dkNonce));
        memset(r.dkCt, 0, sizeof(r.dkCt));
        memset(r.dkTag, 0, sizeof(r.dkTag));
    }
    return recSave(r);
}

bool unlocked() { return g_unlocked; }
bool usingDefaultPassword() { return !g_custom; }

bool checkPassword(const char* pw) {
    if (!g_ready || !pw) return false;
    return tryPassword(pw, false);
}

bool unlock(const char* pw) {
    if (!g_ready || !pw) return false;
    if (g_unlocked) return checkPassword(pw);
    return tryPassword(pw, true);
}

void lock() {
    if (!g_custom) return;                    // the default key would just re-derive
    // (The data key stays: the radio keeps receiving and storing while its screen is locked.)
    mbedtls_platform_zeroize(g_key, sizeof(g_key));
    g_unlocked = false;
}

bool isSealed(const char* stored) {
    return stored && strncmp(stored, "v1:", 3) == 0;
}

bool seal(const char* plain, const char* aad, String& out) {
    if (!g_unlocked || !plain) return false;
    const size_t n = strlen(plain);
    uint8_t nonce[kNonceLen], tag[kTagLen];
    uint8_t* ct = (uint8_t*)malloc(n ? n : 1);
    if (!ct) return false;
    esp_fill_random(nonce, sizeof(nonce));
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, g_key, kKeyLen * 8);
    const size_t aadLen = aad ? strlen(aad) : 0;
    if (rc == 0)
        rc = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, nonce, sizeof(nonce),
                                       (const uint8_t*)aad, aadLen,
                                       (const uint8_t*)plain, ct, sizeof(tag), tag);
    mbedtls_gcm_free(&g);
    if (rc == 0) {
        out = "v1:";
        out.reserve(3 + 2 * (kNonceLen + n + kTagLen));
        toHex(nonce, sizeof(nonce), out);
        toHex(ct, n, out);
        toHex(tag, sizeof(tag), out);
    }
    free(ct);
    return rc == 0;
}

bool unseal(const char* stored, const char* aad, char* out, size_t outCap) {
    if (!g_unlocked || !isSealed(stored) || !out || !outCap) return false;
    const char* hex = stored + 3;
    const size_t hexLen = strlen(hex);
    if (hexLen % 2 || hexLen < 2 * (kNonceLen + kTagLen)) return false;
    const size_t total = hexLen / 2, n = total - kNonceLen - kTagLen;
    if (n + 1 > outCap) return false;
    uint8_t* buf = (uint8_t*)malloc(total);
    if (!buf) return false;
    bool ok = fromHex(hex, hexLen, buf);
    if (ok) {
        mbedtls_gcm_context g;
        mbedtls_gcm_init(&g);
        int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, g_key, kKeyLen * 8);
        const size_t aadLen = aad ? strlen(aad) : 0;
        if (rc == 0)
            rc = mbedtls_gcm_auth_decrypt(&g, n, buf, kNonceLen, (const uint8_t*)aad, aadLen,
                                          buf + kNonceLen + n, kTagLen,
                                          buf + kNonceLen, (uint8_t*)out);
        mbedtls_gcm_free(&g);
        ok = rc == 0;
    }
    if (ok) out[n] = 0;
    else    mbedtls_platform_zeroize(out, outCap);
    mbedtls_platform_zeroize(buf, total);
    free(buf);
    return ok;
}

const char* status() {
    if (!g_ready)    return "unavailable";
    if (!g_unlocked) return "locked";
    return g_custom ? "custom password" : "default password";
}

}  // namespace vault
