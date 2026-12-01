// Encryption of the stored data: see DataCrypt.h.
#include "DataCrypt.h"

#if !defined(SIMULATOR)
#include <Arduino.h>
#include <esp_heap_caps.h>
#include <esp_ota_ops.h>
#include <esp_partition.h>
#include <esp_random.h>
#include <esp_rom_crc.h>
#include <freertos/semphr.h>
#include <mbedtls/aes.h>
#include <mbedtls/base64.h>
#include <mbedtls/gcm.h>
#include <mbedtls/platform_util.h>
#include <mbedtls/sha256.h>
#include <nvs.h>
#include <string.h>
#include "SealedNs.h"

extern "C" {
esp_err_t __real_esp_partition_read(const esp_partition_t*, size_t, void*, size_t);
esp_err_t __real_esp_partition_write(const esp_partition_t*, size_t, const void*, size_t);
esp_err_t __real_nvs_open(const char*, nvs_open_mode_t, nvs_handle_t*);
void __real_nvs_close(nvs_handle_t);
esp_err_t __real_nvs_get_blob(nvs_handle_t, const char*, void*, size_t*);
esp_err_t __real_nvs_set_blob(nvs_handle_t, const char*, const void*, size_t);
esp_err_t __real_nvs_get_str(nvs_handle_t, const char*, char*, size_t*);
esp_err_t __real_nvs_set_str(nvs_handle_t, const char*, const char*);
}

namespace datacrypt {
namespace {

constexpr size_t kUnit = 128;                        // LittleFS reads and writes 128 bytes at a time
constexpr size_t kSector = 4096, kPiece = 8 * kSector;

const esp_partition_t* g_part = nullptr;             // the data partition
bool g_on = false;                                   // reads and writes go through the cipher
uint8_t g_state = 0;                                 // vault::Enc at boot
bool g_haveKey = false, g_sealNew = false;           // NVS: key known; new values are sealed
uint8_t g_nvsKey[32];
mbedtls_aes_context g_enc, g_dec, g_twk;             // static: no heap, always there
SemaphoreHandle_t g_mtx = nullptr;

const esp_partition_t* findPart() {
    const esp_partition_t* p = esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "littlefs");
    return p ? p : esp_partition_find_first(ESP_PARTITION_TYPE_DATA, ESP_PARTITION_SUBTYPE_ANY, "spiffs");
}

struct Lock {
    Lock() { xSemaphoreTake(g_mtx, portMAX_DELAY); }
    ~Lock() { xSemaphoreGive(g_mtx); }
};

// One 128-byte unit in place (buf 4-byte aligned, internal RAM).
void unit(bool encrypt, uint32_t index, uint8_t* buf) {
    uint8_t t[16] = {}, x[16];
    memcpy(t, &index, sizeof(index));
    mbedtls_aes_crypt_ecb(&g_twk, MBEDTLS_AES_ENCRYPT, t, t);
    for (size_t o = 0; o < kUnit; o += 16) {
        for (int i = 0; i < 16; i++) x[i] = buf[o + i] ^ t[i];
        mbedtls_aes_crypt_ecb(encrypt ? &g_enc : &g_dec, encrypt ? MBEDTLS_AES_ENCRYPT : MBEDTLS_AES_DECRYPT, x, x);
        for (int i = 0; i < 16; i++) buf[o + i] = x[i] ^ t[i];
        uint8_t carry = 0;                           // t *= alpha
        for (int i = 0; i < 16; i++) {
            const uint8_t c = t[i] >> 7;
            t[i] = (uint8_t)(t[i] << 1 | carry);
            carry = c;
        }
        if (carry) t[0] ^= 0x87;
    }
}

// ---- settings --------------------------------------------------------------------------------
struct Open { nvs_handle_t h; char ns[16]; };
Open g_open[24];
portMUX_TYPE g_openMux = portMUX_INITIALIZER_UNLOCKED;

// The "If found" lines are for whoever finds the radio: they stay readable.
bool openKey(const char* ns, const char* key) { return !strcmp(ns, "rs_ui") && !strncmp(key, "fnd", 3); }

bool sealedNs(const char* ns) {
    for (const char* s : kSealedNs) if (!strcmp(s, ns)) return true;
    return false;
}

// The namespace of an open handle, if it is a private one.
bool nsOf(nvs_handle_t h, const char* key, char out[16]) {
    if (!g_state && !g_haveKey) return false;        // encryption is off: nothing to do
    bool ok = false;
    portENTER_CRITICAL(&g_openMux);
    for (const auto& o : g_open) if (o.ns[0] && o.h == h) { memcpy(out, o.ns, 16); ok = true; break; }
    portEXIT_CRITICAL(&g_openMux);
    return ok && key && !openKey(out, key);
}

constexpr char kMagic[4] = {'R', 'S', 'n', '1'};
constexpr size_t kOver = 4 + 12 + 16;                // magic, nonce, tag
constexpr char kStrMagic[] = "RSn1:";

void aadOf(const char* ns, const char* key, char out[40]) { snprintf(out, 40, "%s|%s", ns, key); }

// out: kOver + n bytes.
bool sealValue(const char* ns, const char* key, const uint8_t* d, size_t n, uint8_t* out) {
    char aad[40];
    aadOf(ns, key, aad);
    memcpy(out, kMagic, 4);
    esp_fill_random(out + 4, 12);
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, g_nvsKey, 256);
    if (rc == 0) rc = mbedtls_gcm_crypt_and_tag(&g, MBEDTLS_GCM_ENCRYPT, n, out + 4, 12, (const uint8_t*)aad, strlen(aad),
                                                d, out + 16, 16, out + 16 + n);
    mbedtls_gcm_free(&g);
    return rc == 0;
}

// in: kOver + n bytes; out: n bytes.
bool openValue(const char* ns, const char* key, const uint8_t* in, size_t len, uint8_t* out) {
    if (len < kOver || !g_haveKey) return false;
    char aad[40];
    aadOf(ns, key, aad);
    const size_t n = len - kOver;
    mbedtls_gcm_context g;
    mbedtls_gcm_init(&g);
    int rc = mbedtls_gcm_setkey(&g, MBEDTLS_CIPHER_ID_AES, g_nvsKey, 256);
    if (rc == 0) rc = mbedtls_gcm_auth_decrypt(&g, n, in + 4, 12, (const uint8_t*)aad, strlen(aad), in + 16 + n, 16, in + 16, out);
    mbedtls_gcm_free(&g);
    return rc == 0;
}

uint8_t* tempBuf(size_t n) {
    return (uint8_t*)heap_caps_malloc_prefer(n ? n : 1, 2, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT, MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
}

void freeBuf(uint8_t* p, size_t n) {
    if (p) mbedtls_platform_zeroize(p, n);
    free(p);
}

}  // namespace

bool supported() { return findPart() != nullptr; }

void boot(uint8_t state) {
    if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
    g_part = findPart();
    g_state = state;
}

void setKey(const uint8_t* key) {
    if (!g_mtx) g_mtx = xSemaphoreCreateMutex();
    Lock l;
    if (!key) {
        g_on = g_haveKey = g_sealNew = false;
        g_state = 0;
        mbedtls_platform_zeroize(g_nvsKey, sizeof(g_nvsKey));
        return;
    }
    mbedtls_aes_init(&g_enc);
    mbedtls_aes_init(&g_dec);
    mbedtls_aes_init(&g_twk);
    mbedtls_aes_setkey_enc(&g_enc, key, 256);
    mbedtls_aes_setkey_dec(&g_dec, key, 256);
    mbedtls_aes_setkey_enc(&g_twk, key + 32, 256);
    uint8_t in[64 + 8];                              // a key of its own for the settings
    memcpy(in, key, 64);
    memcpy(in + 64, "settings", 8);
    mbedtls_sha256(in, sizeof(in), g_nvsKey, 0);
    mbedtls_platform_zeroize(in, sizeof(in));
    g_haveKey = g_sealNew = true;
    g_on = true;
}

// ---- converting the partition ----------------------------------------------------------------
// The end of the app slot that is not running: two sectors of notes, then a 32 KB copy of the
// piece being changed. A note is 8 bytes: piece (2), what (1: copy is good, 2: piece is done), 0,
// CRC of the copy (4) - appended, so no note is ever rewritten.
namespace {
struct Note { uint16_t piece; uint8_t what, zero; uint32_t crc; };
constexpr uint8_t COPIED = 1, DONE = 2, START = 3;

bool rawErase(const esp_partition_t* p, size_t off, size_t n) { return esp_partition_erase_range(p, off, n) == ESP_OK; }
}  // namespace

bool convert(bool encrypt, void (*progress)(int)) {
    const esp_partition_t* part = g_part;
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (!part || !slot || slot->size < 0x100000 || !g_haveKey) return false;
    const size_t pieces = (part->size + kPiece - 1) / kPiece;
    const size_t notesAt = slot->size - kPiece - 2 * kSector, copyAt = slot->size - kPiece;
    const size_t maxNotes = 2 * kSector / sizeof(Note);
    if (pieces * 2 + 1 > maxNotes) return false;
    uint8_t* buf = (uint8_t*)heap_caps_malloc(kPiece, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!buf) return false;
    g_on = false;                                    // raw access below
    // This run: the key (a new one each time it is switched on) and the direction.
    const uint32_t id = esp_rom_crc32_le(encrypt ? 1 : 2, g_nvsKey, sizeof(g_nvsKey));

    // Where did the last run stop?
    size_t notes = 0, next = 0;
    bool redo = false;
    uint32_t redoCrc = 0;
    Note n;
    if (__real_esp_partition_read(slot, notesAt, &n, sizeof(n)) == ESP_OK && n.what == START && n.zero == 0 &&
        n.crc == id) {
        for (notes = 1; notes < maxNotes; notes++) {
            if (__real_esp_partition_read(slot, notesAt + notes * sizeof(Note), &n, sizeof(n)) != ESP_OK) break;
            if (n.piece == 0xFFFF && n.what == 0xFF) break;
            if (n.what == COPIED) { redo = true; next = n.piece; redoCrc = n.crc; }
            else if (n.what == DONE) { redo = false; next = n.piece + 1u; }
            else break;
        }
        Serial.printf("[CRYPT] carrying on at piece %u of %u%s\n", (unsigned)next, (unsigned)pieces, redo ? " (again)" : "");
    } else {
        bool ok = rawErase(slot, notesAt, 2 * kSector + kPiece);
        Note s{0, START, 0, id};
        ok = ok && __real_esp_partition_write(slot, notesAt, &s, sizeof(s)) == ESP_OK;
        if (!ok) { free(buf); return false; }
        notes = 1;
    }

    bool ok = true;
    for (size_t k = next; ok && k < pieces; k++) {
        const size_t off = k * kPiece;
        const size_t len = part->size - off < kPiece ? part->size - off : kPiece;
        if (redo) {
            ok = __real_esp_partition_read(slot, copyAt, buf, len) == ESP_OK && esp_rom_crc32_le(0, buf, len) == redoCrc;
            redo = false;
            if (!ok) { Serial.println("[CRYPT] the saved piece is damaged"); break; }
        } else {
            ok = __real_esp_partition_read(part, off, buf, len) == ESP_OK && rawErase(slot, copyAt, kPiece) &&
                 __real_esp_partition_write(slot, copyAt, buf, len) == ESP_OK;
            Note c{(uint16_t)k, COPIED, 0, esp_rom_crc32_le(0, buf, len)};
            ok = ok && __real_esp_partition_write(slot, notesAt + notes++ * sizeof(Note), &c, sizeof(c)) == ESP_OK;
        }
        if (ok) {
            uint8_t u[kUnit] __attribute__((aligned(4)));
            for (size_t o = 0; o < len; o += kUnit) {
                memcpy(u, buf + o, kUnit);
                unit(encrypt, (uint32_t)((off + o) / kUnit), u);
                memcpy(buf + o, u, kUnit);
            }
            ok = rawErase(part, off, len) && __real_esp_partition_write(part, off, buf, len) == ESP_OK;
            Note d{(uint16_t)k, DONE, 0, 0};
            ok = ok && __real_esp_partition_write(slot, notesAt + notes++ * sizeof(Note), &d, sizeof(d)) == ESP_OK;
        }
        if (progress && (k % 8 == 0 || k + 1 == pieces)) progress((int)((k + 1) * 100 / pieces));
        vTaskDelay(1);
    }
    freeBuf(buf, kPiece);
    if (!ok) { Serial.println("[CRYPT] stopped: flash error"); return false; }
    g_on = encrypt;
    return true;
}

void convertDone() {                                 // the notes, and the copy of the last piece
    const esp_partition_t* slot = esp_ota_get_next_update_partition(nullptr);
    if (slot) rawErase(slot, slot->size - kPiece - 2 * kSector, kPiece + 2 * kSector);
}

// Old values stay readable in NVS pages until those are recycled, and NVS recycles the page with the
// most dead entries first. So: fill it to the last entry with random values; on the way every page
// with dead entries is copied and erased. Then the filling goes.
static bool purgeSettings() {
    nvs_handle_t h;
    if (__real_nvs_open("rs_junk", NVS_READWRITE, &h) != ESP_OK) return false;
    nvs_erase_all(h);                                // of a run that was cut off
    nvs_commit(h);
    static const size_t kSizes[] = {1500, 400, 100, 8};
    uint8_t b[1500];
    int made = 0;
    for (const size_t n : kSizes) {
        for (int i = 0; i < 700; i++) {
            char key[12];
            snprintf(key, sizeof(key), "j%d", made);
            esp_fill_random(b, n);
            uint64_t v;
            memcpy(&v, b, 8);
            const esp_err_t e = n == 8 ? nvs_set_u64(h, key, v) : __real_nvs_set_blob(h, key, b, n);
            if (e != ESP_OK) break;
            nvs_commit(h);
            made++;
            if (made % 20 == 0) vTaskDelay(1);
        }
    }
    nvs_stats_t st = {};
    nvs_get_stats(nullptr, &st);
    Serial.printf("[CRYPT] settings store filled with %d values (%u of %u entries used), emptied again\n", made,
                  (unsigned)st.used_entries, (unsigned)st.total_entries);
    const bool ok = nvs_erase_all(h) == ESP_OK && nvs_commit(h) == ESP_OK;
    nvs_close(h);
    nvs_get_stats(nullptr, &st);
    Serial.printf("[CRYPT] settings store: %u of %u entries used\n", (unsigned)st.used_entries, (unsigned)st.total_entries);
    return ok;
}

bool convertSettings(bool toSealed) {
    // Read each value the normal way (opened if it is sealed), write it the normal way.
    g_sealNew = toSealed;
    bool ok = true;
    int n = 0;
    for (const char* ns : kSealedNs) {
        for (int pass = 0; pass < 2; pass++) {       // blobs, strings
            char keys[40][NVS_KEY_NAME_MAX_SIZE];
            int nk = 0;
            nvs_iterator_t it = nvs_entry_find(NVS_DEFAULT_PART_NAME, ns, pass ? NVS_TYPE_STR : NVS_TYPE_BLOB);
            while (it) {
                nvs_entry_info_t i;
                nvs_entry_info(it, &i);
                if (nk < 40) memcpy(keys[nk++], i.key, NVS_KEY_NAME_MAX_SIZE); else ok = false;
                it = nvs_entry_next(it);
            }
            nvs_handle_t h;
            if (!nk || nvs_open(ns, NVS_READWRITE, &h) != ESP_OK) continue;
            for (int k = 0; k < nk; k++) {
                size_t len = 0;
                esp_err_t e = pass ? nvs_get_str(h, keys[k], nullptr, &len) : nvs_get_blob(h, keys[k], nullptr, &len);
                uint8_t* b = e == ESP_OK ? tempBuf(len) : nullptr;
                if (b) e = pass ? nvs_get_str(h, keys[k], (char*)b, &len) : nvs_get_blob(h, keys[k], b, &len);
                if (b && e == ESP_OK) {
                    e = pass ? nvs_set_str(h, keys[k], (const char*)b) : nvs_set_blob(h, keys[k], b, len);
                    if (e == ESP_OK) e = nvs_commit(h);
                }
                if (b) freeBuf(b, len);
                if (e != ESP_OK) { ok = false; Serial.printf("[CRYPT] setting %s/%s: error 0x%x\n", ns, keys[k], (unsigned)e); }
                else n++;
            }
            nvs_close(h);
        }
    }
    if (toSealed) ok = purgeSettings() && ok;
    Serial.printf("[CRYPT] %d private settings %s%s\n", n, toSealed ? "sealed" : "opened", ok ? "" : ", with errors");
    return ok;
}

}  // namespace datacrypt

using namespace datacrypt;

extern "C" {

esp_err_t __wrap_esp_partition_read(const esp_partition_t* p, size_t off, void* dst, size_t n) {
    if (!g_on || !p || p != g_part) return __real_esp_partition_read(p, off, dst, n);
    if (off > p->size || n > p->size - off) return ESP_ERR_INVALID_SIZE;
    Lock l;
    static uint8_t b[4 * kUnit] __attribute__((aligned(4)));      // internal RAM, under the lock
    uint8_t* out = (uint8_t*)dst;
    while (n) {
        const size_t start = off / kUnit * kUnit, skip = off - start;
        size_t get = (skip + n + kUnit - 1) / kUnit * kUnit;
        if (get > sizeof(b)) get = sizeof(b);
        if (get > p->size - start) get = p->size - start;
        const esp_err_t e = __real_esp_partition_read(p, start, b, get);
        if (e != ESP_OK) return e;
        for (size_t o = 0; o + kUnit <= get; o += kUnit) unit(false, (uint32_t)((start + o) / kUnit), b + o);
        const size_t take = get - skip < n ? get - skip : n;
        memcpy(out, b + skip, take);
        out += take;
        off += take;
        n -= take;
    }
    return ESP_OK;
}

esp_err_t __wrap_esp_partition_write(const esp_partition_t* p, size_t off, const void* src, size_t n) {
    if (!g_on || !p || p != g_part) return __real_esp_partition_write(p, off, src, n);
    if (off % kUnit || n % kUnit) return ESP_ERR_INVALID_SIZE;    // LittleFS never does
    Lock l;
    static uint8_t b[4 * kUnit] __attribute__((aligned(4)));
    const uint8_t* in = (const uint8_t*)src;
    while (n) {
        const size_t k = n < sizeof(b) ? n : sizeof(b);
        memcpy(b, in, k);
        for (size_t o = 0; o < k; o += kUnit) unit(true, (uint32_t)((off + o) / kUnit), b + o);
        const esp_err_t e = __real_esp_partition_write(p, off, b, k);
        if (e != ESP_OK) return e;
        in += k;
        off += k;
        n -= k;
    }
    return ESP_OK;
}

esp_err_t __wrap_nvs_open(const char* ns, nvs_open_mode_t mode, nvs_handle_t* h) {
    const esp_err_t e = __real_nvs_open(ns, mode, h);
    if (e == ESP_OK && ns && sealedNs(ns)) {
        bool put = false;
        portENTER_CRITICAL(&g_openMux);
        for (auto& o : g_open) if (!o.ns[0] || o.h == *h) { o.h = *h; strlcpy(o.ns, ns, sizeof(o.ns)); put = true; break; }
        portEXIT_CRITICAL(&g_openMux);
        if (!put) { __real_nvs_close(*h); return ESP_ERR_NO_MEM; }    // never by accident in the clear
    }
    return e;
}

void __wrap_nvs_close(nvs_handle_t h) {
    portENTER_CRITICAL(&g_openMux);
    for (auto& o : g_open) if (o.ns[0] && o.h == h) o.ns[0] = 0;
    portEXIT_CRITICAL(&g_openMux);
    __real_nvs_close(h);
}

esp_err_t __wrap_nvs_get_blob(nvs_handle_t h, const char* key, void* out, size_t* len) {
    char ns[16];
    if (!nsOf(h, key, ns)) return __real_nvs_get_blob(h, key, out, len);
    size_t n = 0;
    esp_err_t e = __real_nvs_get_blob(h, key, nullptr, &n);
    if (e != ESP_OK) return e;
    uint8_t* b = tempBuf(n);
    if (!b) return ESP_ERR_NO_MEM;
    e = __real_nvs_get_blob(h, key, b, &n);
    if (e == ESP_OK && n >= kOver && !memcmp(b, kMagic, 4)) {
        const size_t plain = n - kOver;
        if (!g_haveKey) e = ESP_ERR_NVS_NOT_FOUND;
        else if (!out) *len = plain;
        else if (*len < plain) { *len = plain; e = ESP_ERR_NVS_INVALID_LENGTH; }
        else if (!openValue(ns, key, b, n, (uint8_t*)out)) e = ESP_ERR_NVS_NOT_FOUND;
        else *len = plain;
    } else if (e == ESP_OK) {                        // still plain
        if (!out) *len = n;
        else if (*len < n) { *len = n; e = ESP_ERR_NVS_INVALID_LENGTH; }
        else { memcpy(out, b, n); *len = n; }
    }
    freeBuf(b, n);
    return e;
}

esp_err_t __wrap_nvs_set_blob(nvs_handle_t h, const char* key, const void* d, size_t n) {
    char ns[16];
    if (!nsOf(h, key, ns)) return __real_nvs_set_blob(h, key, d, n);
    if (!g_haveKey) return ESP_ERR_INVALID_STATE;    // before the password: nothing is overwritten
    if (!g_sealNew) return __real_nvs_set_blob(h, key, d, n);
    uint8_t* b = tempBuf(n + kOver);
    if (!b) return ESP_ERR_NO_MEM;
    const esp_err_t e = sealValue(ns, key, (const uint8_t*)d, n, b) ? __real_nvs_set_blob(h, key, b, n + kOver) : ESP_FAIL;
    free(b);
    return e;
}

esp_err_t __wrap_nvs_get_str(nvs_handle_t h, const char* key, char* out, size_t* len) {
    char ns[16];
    if (!nsOf(h, key, ns)) return __real_nvs_get_str(h, key, out, len);
    size_t n = 0;
    esp_err_t e = __real_nvs_get_str(h, key, nullptr, &n);
    if (e != ESP_OK) return e;
    char* b = (char*)tempBuf(n + 1);
    if (!b) return ESP_ERR_NO_MEM;
    e = __real_nvs_get_str(h, key, b, &n);
    b[n] = 0;
    const char* text = b;
    uint8_t *bin = nullptr, *plain = nullptr;
    size_t binN = 0, textN = n ? n - 1 : 0;
    if (e == ESP_OK && !strncmp(b, kStrMagic, 5)) {
        bin = tempBuf(n);
        plain = tempBuf(n);
        if (!bin || !plain) e = ESP_ERR_NO_MEM;
        else if (!g_haveKey || mbedtls_base64_decode(bin, n, &binN, (const uint8_t*)b + 5, strlen(b + 5)) != 0 ||
                 binN < kOver || !openValue(ns, key, bin, binN, plain)) e = ESP_ERR_NVS_NOT_FOUND;
        else { textN = binN - kOver; plain[textN] = 0; text = (const char*)plain; }
    }
    if (e == ESP_OK) {
        if (!out) *len = textN + 1;
        else if (*len < textN + 1) { *len = textN + 1; e = ESP_ERR_NVS_INVALID_LENGTH; }
        else { memcpy(out, text, textN); out[textN] = 0; *len = textN + 1; }
    }
    freeBuf(plain, n);
    freeBuf(bin, n);
    freeBuf((uint8_t*)b, n + 1);
    return e;
}

esp_err_t __wrap_nvs_set_str(nvs_handle_t h, const char* key, const char* s) {
    char ns[16];
    if (!nsOf(h, key, ns)) return __real_nvs_set_str(h, key, s);
    if (!g_haveKey) return ESP_ERR_INVALID_STATE;
    if (!g_sealNew) return __real_nvs_set_str(h, key, s);
    const size_t n = strlen(s), binN = n + kOver, cap = 5 + (binN + 2) / 3 * 4 + 1;
    uint8_t* bin = tempBuf(binN);
    char* b = (char*)tempBuf(cap);
    size_t w = 0;
    esp_err_t e = ESP_ERR_NO_MEM;
    if (bin && b) {
        e = ESP_FAIL;
        memcpy(b, kStrMagic, 5);
        if (sealValue(ns, key, (const uint8_t*)s, n, bin) &&
            mbedtls_base64_encode((uint8_t*)b + 5, cap - 5, &w, bin, binN) == 0) {
            b[5 + w] = 0;
            e = __real_nvs_set_str(h, key, b);
        }
    }
    free(bin);
    free(b);
    return e;
}

}  // extern "C"
#endif
