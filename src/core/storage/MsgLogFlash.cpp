// The packed message log's files on the radio's flash: see MsgLogFlash.h.
#include "MsgLogFlash.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

namespace msglog {

void FlashSegFs::path(uint32_t seq, char out[40]) const {
    snprintf(out, 40, "%s/%08lu.seg", dir_, (unsigned long)seq);
}

void FlashSegFs::close() {
    file_.close();
    fileSeq_ = 0;
}

bool FlashSegFs::open(uint32_t seq) {
    if (file_ && fileSeq_ == seq) return true;
    close();
    char p[40];
    path(seq, p);
    if (flash_.openRecord(p, file_) != 0) return false;
    fileSeq_ = seq;
    return true;
}

size_t FlashSegFs::list(uint32_t* seqs, size_t cap) {
    FlashStore::NameScan scan;
    if (flash_.openNames(dir_, scan) != 0) return 0;
    size_t n = 0;
    char name[64];
    bool isDir = false;
    int err = 0;
    while (flash_.nextName(scan, name, sizeof(name), isDir, err)) {
        if (isDir || strlen(name) != 12 || strcmp(name + 8, ".seg")) continue;
        bool digits = true;
        for (int i = 0; i < 8; i++) digits = digits && name[i] >= '0' && name[i] <= '9';
        if (!digits) continue;
        const unsigned long v = strtoul(name, nullptr, 10);
        if (v && n < cap) seqs[n++] = (uint32_t)v;
    }
    return n;
}

size_t FlashSegFs::size(uint32_t seq) { return open(seq) ? file_.size() : 0; }

size_t FlashSegFs::read(uint32_t seq, size_t off, uint8_t* buf, size_t n) {
    if (!open(seq) || off >= file_.size()) return 0;
    if (file_.position() != off && !file_.seek((uint32_t)off)) return 0;
    return file_.read(buf, n);
}

bool FlashSegFs::append(uint32_t seq, const uint8_t* d, size_t n) {
    if (fileSeq_ == seq) close();            // its size is about to change
    char p[40];
    path(seq, p);
    if (!flash_.ensureDir(dir_)) return false;
    return flash_.appendSync(p, d, n);
}

bool FlashSegFs::truncate(uint32_t seq, size_t size) {
    if (fileSeq_ == seq) close();
    char p[40];
    path(seq, p);
    return flash_.truncateTo(p, size);
}

bool FlashSegFs::remove(uint32_t seq) {
    if (fileSeq_ == seq) close();
    char p[40];
    path(seq, p);
    return !flash_.exists(p) || flash_.remove(p);
}

}  // namespace msglog
