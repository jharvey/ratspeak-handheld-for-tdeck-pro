#pragma once
// Packed message storage, the lowest layer: records appended one after another to a few
// segment files, instead of one small file per message (which cost ~2.5 KB of flash each).
//
//   segment file = record, record, ...          a new one is started at segTarget() bytes
//   record       = length (2), kind (1), CRC-32 of kind + payload (4), payload
//
// What a power cut can do, and what happens at the next start (open()):
//   * cut while a record is being appended: the end of the newest segment does not check out.
//     It is cut off there. Lost: that one record, which was never reported as stored.
//   * cut while the oldest segment is being dropped: the records that had to stay were already
//     appended again at the end (the caller does that first), so some records are there twice.
//     The caller keeps the later one. Nothing is lost.
//   * a damaged record in an older segment (worn flash): the records after it in that segment
//     are found again by searching for the next one that checks out; only the damaged one is lost.
// Nothing here is rewritten in place: a status change is a small record of its own.
//
// This layer knows nothing about messages. It is tested on a PC with power cuts at every byte
// (tools/test/packedlog_test.cpp).
#include <stddef.h>
#include <stdint.h>

namespace packedlog {

// The files, as this layer needs them. On the radio: LittleFS (append + sync). In the test: memory.
struct Fs {
    virtual ~Fs() {}
    virtual size_t list(uint32_t* seqs, size_t cap) = 0;            // segment numbers there are, any order
    virtual size_t size(uint32_t seq) = 0;
    virtual size_t read(uint32_t seq, size_t off, uint8_t* buf, size_t n) = 0;
    virtual bool append(uint32_t seq, const uint8_t* d, size_t n) = 0;   // makes the file; on the flash when it returns true
    virtual bool truncate(uint32_t seq, size_t size) = 0;
    virtual bool remove(uint32_t seq) = 0;
};

constexpr size_t kSegTarget = 16 * 1024;     // a segment is closed when it has reached this (default)
constexpr size_t kMaxPayload = 60000;
constexpr size_t kHead = 7;
constexpr size_t kMaxSegments = 1024;
constexpr uint8_t kKindSegment = 0;          // first record of every segment: "RSML", format version

struct Loc {
    uint32_t seg = 0;
    uint32_t off = 0;                        // of the record's head
    bool operator==(const Loc& o) const { return seg == o.seg && off == o.off; }
};

struct Stats {
    uint32_t segments = 0, records = 0;
    uint32_t bytes = 0;                      // of all segments
    uint32_t tornBytes = 0;                  // cut off the end of the newest segment at open()
    uint32_t damaged = 0;                    // places in older segments that did not check out
    uint32_t skippedBytes = 0;               // ... and the bytes passed over there
};

class Log {
public:
    explicit Log(Fs& fs) : fs_(fs) {}
    ~Log();

    // Every record that checks out, oldest first.
    using Visit = void (*)(void* ctx, uint8_t kind, const uint8_t* payload, size_t n, Loc loc);
    // Reads everything, repairs the end. false = no memory or the files cannot be read at all.
    bool open(Visit visit, void* ctx);

    // One record at the end. true = it is on the flash (and *loc says where).
    // false = not stored (the flash refused); the log is as before.
    bool append(uint8_t kind, const uint8_t* payload, size_t n, Loc* loc = nullptr);

    // A record's payload into buf (cap >= its length; *n = its length). false = not there or damaged.
    bool read(Loc loc, uint8_t* kind, uint8_t* buf, size_t cap, size_t* n);
    // A record's size on the flash (head + payload) from its head alone; 0 = not readable.
    size_t length(Loc loc);

    // Space: the oldest segment goes as a whole. The caller first appends again whatever in it
    // must stay (see closeSegment), then calls this.
    bool dropOldest();
    void closeSegment() { full_ = true; }    // the next append starts a new segment
    // The oldest segment's records (to decide what must stay). false = there is only one segment.
    bool visitOldest(Visit visit, void* ctx);

    uint32_t oldest() const { return n_ ? segs_[0] : 0; }
    uint32_t newest() const { return n_ ? segs_[n_ - 1] : 0; }
    const Stats& stats() const { return st_; }

    // The segment the next record will go into.
    // Room is made a whole segment at a time: a store with a small budget wants small segments.
    void setSegTarget(size_t bytes) { segTarget_ = bytes < 1024 ? 1024 : bytes > kSegTarget ? kSegTarget : bytes; }
    size_t segTarget() const { return segTarget_; }
    uint32_t nextSeg() const { return (full_ || tail_ >= segTarget_ || !n_) ? (n_ ? segs_[n_ - 1] + 1 : 1) : segs_[n_ - 1]; }
    size_t segmentSize(uint32_t seq) { return fs_.size(seq); }

    static uint32_t crc32(uint32_t crc, const uint8_t* d, size_t n);

private:
    bool scan(uint32_t seq, bool last, Visit visit, void* ctx);
    bool startSegment();

    Fs& fs_;
    uint32_t* segs_ = nullptr;               // ascending
    size_t n_ = 0;
    uint32_t tail_ = 0;                      // size of the newest segment
    bool full_ = false, open_ = false;
    size_t segTarget_ = kSegTarget;
    uint8_t* buf_ = nullptr;                 // kHead + kMaxPayload
    Stats st_;
};

}  // namespace packedlog
