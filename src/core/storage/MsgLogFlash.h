#pragma once
// The packed message log's files on the radio's flash: /msglog/<8 digits>.seg (see PackedLog.h).
#include "FlashStore.h"
#include "PackedLog.h"

namespace msglog {

class FlashSegFs final : public packedlog::Fs {
public:
    explicit FlashSegFs(FlashStore& flash, const char* dir = kDir) : flash_(flash), dir_(dir) {}
    size_t list(uint32_t* seqs, size_t cap) override;
    size_t size(uint32_t seq) override;
    size_t read(uint32_t seq, size_t off, uint8_t* buf, size_t n) override;
    bool append(uint32_t seq, const uint8_t* d, size_t n) override;
    bool truncate(uint32_t seq, size_t size) override;
    bool remove(uint32_t seq) override;
    void close();                            // the segment kept open for reading

    static constexpr const char* kDir = "/msglog";

private:
    void path(uint32_t seq, char out[40]) const;
    bool open(uint32_t seq);

    FlashStore& flash_;
    const char* dir_;
    FlashStore::RecordFile file_;            // the segment read last, kept open (a fresh open walks the folder)
    uint32_t fileSeq_ = 0;
};

}  // namespace msglog
