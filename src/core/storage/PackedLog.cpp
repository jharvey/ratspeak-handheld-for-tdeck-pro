// Packed message storage, the lowest layer: see PackedLog.h.
#include "PackedLog.h"

#include <stdlib.h>
#include <string.h>

#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
#include <esp_heap_caps.h>
#endif

namespace packedlog {
namespace {

const uint8_t kSegMagic[5] = {'R', 'S', 'M', 'L', 1};

void* big(size_t n) {
#if defined(ESP_PLATFORM) && !defined(SIMULATOR)
    if (void* p = heap_caps_malloc(n, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)) return p;
#endif
    return malloc(n);
}

void putHead(uint8_t* h, uint8_t kind, const uint8_t* payload, size_t n) {
    h[0] = (uint8_t)n;
    h[1] = (uint8_t)(n >> 8);
    h[2] = kind;
    uint32_t c = Log::crc32(0, &kind, 1);
    c = Log::crc32(c, payload, n);
    h[3] = (uint8_t)c; h[4] = (uint8_t)(c >> 8); h[5] = (uint8_t)(c >> 16); h[6] = (uint8_t)(c >> 24);
}

}  // namespace

uint32_t Log::crc32(uint32_t crc, const uint8_t* d, size_t n) {
    crc = ~crc;
    for (size_t i = 0; i < n; i++) {
        crc ^= d[i];
        for (int k = 0; k < 8; k++) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1u)));
    }
    return ~crc;
}

Log::~Log() {
    free(segs_);
    free(buf_);
}

// The record at off of a segment of `size` bytes, into buf_ (head + payload). Its whole length
// (head + payload); 0 = nothing that checks out starts there.
static size_t recordAt(Fs& fs, uint32_t seq, size_t size, size_t off, uint8_t* buf) {
    if (off + kHead > size) return 0;
    if (fs.read(seq, off, buf, kHead) != kHead) return 0;
    const size_t n = (size_t)buf[0] | (size_t)buf[1] << 8;
    if (n > kMaxPayload || off + kHead + n > size) return 0;
    if (n && fs.read(seq, off + kHead, buf + kHead, n) != n) return 0;
    uint32_t c = Log::crc32(0, buf + 2, 1);
    c = Log::crc32(c, buf + kHead, n);
    const uint32_t want = (uint32_t)buf[3] | (uint32_t)buf[4] << 8 | (uint32_t)buf[5] << 16 | (uint32_t)buf[6] << 24;
    return c == want ? kHead + n : 0;
}

bool Log::scan(uint32_t seq, bool last, Visit visit, void* ctx) {
    const size_t size = fs_.size(seq);
    size_t off = 0, good = 0;                // good: the end of the last record that checked out
    bool lost = false;
    while (off < size) {
        const size_t len = recordAt(fs_, seq, size, off, buf_);
        if (!len) {                          // look for the next record that checks out
            if (!lost) { lost = true; st_.damaged++; }
            off++;
            continue;
        }
        if (lost) { st_.skippedBytes += (uint32_t)(off - good); lost = false; }
        else if (off != good) st_.skippedBytes += (uint32_t)(off - good);
        st_.records++;
        if (visit && buf_[2] != kKindSegment) visit(ctx, buf_[2], buf_ + kHead, len - kHead, Loc{seq, (uint32_t)off});
        off += len;
        good = off;
    }
    if (good < size) {                       // an end that does not check out
        if (last) {                          // torn by a power cut: off with it
            st_.tornBytes += (uint32_t)(size - good);
            if (lost) st_.damaged--;
            if (!fs_.truncate(seq, good)) full_ = true;      // cannot cut: leave it, write elsewhere
        } else {
            st_.skippedBytes += (uint32_t)(size - good);
        }
    }
    st_.bytes += (uint32_t)(last && !full_ ? good : size);
    if (last) tail_ = (uint32_t)(full_ ? size : good);
    return true;
}

bool Log::open(Visit visit, void* ctx) {
    st_ = Stats{};
    full_ = false;
    open_ = false;
    if (!segs_) segs_ = (uint32_t*)malloc(kMaxSegments * sizeof(uint32_t));
    if (!buf_) buf_ = (uint8_t*)big(kHead + kMaxPayload);
    if (!segs_ || !buf_) return false;
    n_ = fs_.list(segs_, kMaxSegments);
    for (size_t i = 1; i < n_; i++) {        // ascending (few of them)
        const uint32_t v = segs_[i];
        size_t j = i;
        while (j && segs_[j - 1] > v) { segs_[j] = segs_[j - 1]; j--; }
        segs_[j] = v;
    }
    for (size_t i = 0; i < n_; i++) scan(segs_[i], i + 1 == n_, visit, ctx);
    st_.segments = (uint32_t)n_;
    // An empty newest segment (cut right after it was made, or all of it torn) is as good as none.
    if (n_ && tail_ == 0 && !full_) { fs_.remove(segs_[n_ - 1]); n_--; st_.segments--; full_ = true; }
    if (!n_) full_ = true;
    open_ = true;
    return true;
}

bool Log::startSegment() {
    if (n_ >= kMaxSegments) return false;
    const uint32_t seq = n_ ? segs_[n_ - 1] + 1 : 1;
    uint8_t rec[kHead + sizeof(kSegMagic)];
    putHead(rec, kKindSegment, kSegMagic, sizeof(kSegMagic));
    memcpy(rec + kHead, kSegMagic, sizeof(kSegMagic));
    fs_.remove(seq);                         // a leftover that list() did not show (never the case on LittleFS)
    if (!fs_.append(seq, rec, sizeof(rec))) { fs_.remove(seq); return false; }
    segs_[n_++] = seq;
    tail_ = sizeof(rec);
    full_ = false;
    st_.segments = (uint32_t)n_;
    st_.bytes += sizeof(rec);
    st_.records++;
    return true;
}

bool Log::append(uint8_t kind, const uint8_t* payload, size_t n, Loc* loc) {
    if (!open_ || n > kMaxPayload || kind == kKindSegment) return false;
    if ((full_ || tail_ >= segTarget_) && !startSegment()) return false;
    putHead(buf_, kind, payload, n);
    if (n) memcpy(buf_ + kHead, payload, n);
    const uint32_t seq = segs_[n_ - 1];
    if (!fs_.append(seq, buf_, kHead + n)) {
        // Part of it may be there: cut it off again. If that fails too, this segment is left as
        // it is (its end is repaired at the next start) and the next record starts a new one.
        if (fs_.size(seq) != tail_ && !fs_.truncate(seq, tail_)) full_ = true;
        return false;
    }
    if (loc) *loc = Loc{seq, tail_};
    tail_ += (uint32_t)(kHead + n);
    st_.bytes += (uint32_t)(kHead + n);
    st_.records++;
    return true;
}

bool Log::read(Loc loc, uint8_t* kind, uint8_t* buf, size_t cap, size_t* n) {
    if (!open_) return false;
    const size_t len = recordAt(fs_, loc.seg, fs_.size(loc.seg), loc.off, buf_);
    if (!len || len - kHead > cap || buf_[2] == kKindSegment) return false;
    if (kind) *kind = buf_[2];
    if (len > kHead) memcpy(buf, buf_ + kHead, len - kHead);
    if (n) *n = len - kHead;
    return true;
}

size_t Log::length(Loc loc) {
    uint8_t h[kHead];
    const size_t size = fs_.size(loc.seg);
    if (!open_ || loc.off + kHead > size || fs_.read(loc.seg, loc.off, h, kHead) != kHead) return 0;
    const size_t n = (size_t)h[0] | (size_t)h[1] << 8;
    return n > kMaxPayload || loc.off + kHead + n > size ? 0 : kHead + n;
}

bool Log::visitOldest(Visit visit, void* ctx) {
    if (!open_ || n_ < 2) return false;
    const Stats keep = st_;
    const bool wasFull = full_;
    const uint32_t tail = tail_;
    scan(segs_[0], false, visit, ctx);
    st_ = keep;
    full_ = wasFull;
    tail_ = tail;
    return true;
}

bool Log::dropOldest() {
    if (!open_ || n_ < 2) return false;      // never the segment being written
    const size_t size = fs_.size(segs_[0]);
    if (!fs_.remove(segs_[0])) return false;
    memmove(segs_, segs_ + 1, (n_ - 1) * sizeof(uint32_t));
    n_--;
    st_.segments = (uint32_t)n_;
    st_.bytes -= (uint32_t)(size < st_.bytes ? size : st_.bytes);
    return true;
}

}  // namespace packedlog
