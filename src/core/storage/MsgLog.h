#pragma once
// Messages in the packed log (PackedLog.h): what a record means, and the list of what is stored.
//
// Record kinds (payload, numbers as varints unless said):
//   PEER    index, 16-byte address. Written again in every segment that uses the index, so a
//           segment can be read (and an older one dropped) without the others.
//   INTENT  the journal: "about to store message <counter> of peer <index>". Written before the
//           message itself. If the next start finds an intent without its message, that message
//           was lost in a power cut or reset: lost() reports it once, for a notice to the owner.
//   MSG     peer index, own-address index, counter, flags (incoming, read, keep, has id, text
//           packed, status), revision, time (8 bytes), [message id 32 bytes], title / content /
//           fields lengths,
//           the text (title + content) packed with TextPack or as it is, the fields as they are.
//   UPD     a change of status / read / keep of a stored message: peer, counter, flags, revision.
//           The message itself is never rewritten.
//   DEL     a conversation deleted: peer, "everything up to counter N".
//   ACK     the lost message of an INTENT was reported: do not report it again.
//   DEL1    one message deleted: flags (incoming), peer, counter.
//
// Room: when the log is over its budget the oldest segment goes. First everything in it that
// must stay is appended again at the end: messages marked keep, and those the caller's rule
// keeps (the newest of a conversation, unsent ones). The rest of that segment is forgotten.
// In low-battery mode nothing is moved: a store that would need room is refused instead.
#include <stddef.h>
#include <stdint.h>

#include "PackedLog.h"

namespace msglog {

constexpr uint8_t kPeer = 1, kIntent = 2, kMsg = 3, kUpd = 4, kDel = 5, kAck = 6, kDelOne = 7;

struct Key {
    uint8_t peer[16];
    uint64_t counter = 0;
    bool incoming = false;
};

struct Head {
    Key key;
    uint8_t self[16] = {};                   // this radio's own address in the message (it has several identities)
    double ts = 0;
    uint8_t status = 0;                      // 0..7
    bool read = false, keep = false, hasId = false;
    uint32_t revision = 1;
    uint8_t msgid[32] = {};
    uint32_t titleLen = 0, contentLen = 0, fieldsLen = 0;
};

// One stored message, as kept in memory (28 bytes).
struct Entry {
    uint64_t counter;
    uint32_t idPrefix;                       // first 4 bytes of the message id (0 if none)
    uint32_t off;                            // where its MSG record is
    uint32_t revision;
    uint16_t seg;                            // segment number, low 16 bits are enough to tell them apart
    uint16_t peer;                           // index into the peer table
    uint8_t flags;                           // bit0 incoming, bit1 read, bit2 keep, bit3 has id, bits 5-7 status
    uint8_t spare;
    uint32_t ts;                             // whole seconds, for sorting (the exact time is in the record)
};

struct Lost {
    bool any = false;                        // a message was being stored when the power went
    bool known = false;                      // ... and the journal says which
    Key key;
};

class Store {
public:
    explicit Store(packedlog::Fs& fs) : log_(fs) {}
    ~Store();

    // Reads the log and builds the list. false = no memory or unreadable.
    bool open();

    // Stores a message: journal entry, then the message. true = on the flash.
    // journal = false: no journal entry first (old messages being moved in: they cannot be "lost
    // on arrival", and it halves the writes).
    bool put(const Head& h, const uint8_t* title, const uint8_t* content, const uint8_t* fields, bool journal = true);
    // Status, read and keep of a stored message (and its revision). false = not there / not stored.
    bool update(const Key& k, uint8_t status, bool read, bool keep, uint32_t revision);
    // Forgets a peer's messages with counter <= through.
    bool erasePeer(const uint8_t peer[16], uint64_t through);
    // Forgets one message.
    bool eraseOne(const Key& k);

    const Entry* find(const Key& k) const;
    // Bytes a stored message takes on the flash (its MSG record). 0 = not readable.
    size_t sizeOf(const Entry& e);
    // Head and bodies of a stored message. Buffers may be null (only the head); caps in bytes.
    bool get(const Key& k, Head* h, uint8_t* title, size_t titleCap, uint8_t* content, size_t contentCap,
             uint8_t* fields, size_t fieldsCap);

    size_t count() const { return n_; }
    size_t peerCount() const { return peers_; }
    const Entry& at(size_t i) const { return list_[i]; }          // in the order stored (oldest first)
    const uint8_t* peerOf(uint16_t index) const { return index < peers_ ? peer_[index] : nullptr; }
    int peerIndex(const uint8_t peer[16]) const;                  // -1 = no message of that peer

    // Room. budget: bytes the whole log may take. mustStay: the caller's rule for an entry that
    // is not marked keep (may be null). Drops oldest segments until under budget, or until
    // nothing more can go. false = still over (everything left must stay).
    // dropped: called for every message that goes with a dropped segment, before it is forgotten.
    using MustStay = bool (*)(void* ctx, const Entry& e);
    using Dropped = void (*)(void* ctx, const Entry& e);
    bool makeRoom(uint32_t budget, MustStay mustStay, void* ctx, Dropped dropped = nullptr);
    void setLowBattery(bool on) { lowBattery_ = on; }              // no moving of records while on
    void setSegTarget(size_t bytes) { log_.setSegTarget(bytes); }   // see packedlog::Log
    uint32_t bytes() const { return log_.stats().bytes; }
    const packedlog::Stats& stats() const { return log_.stats(); }

    // The journal's finding at open(), reported once: call lostReported() after telling the owner.
    const Lost& lost() const { return lost_; }
    void lostReported();
    // Called just before and just after a message is written (the radio keeps this in memory
    // that survives a reset, to tell a reset in between even when the flash shows nothing).
    void (*busy)(const Key* k) = nullptr;

private:
    static void visit(void* ctx, uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc loc);
    void apply(uint8_t kind, const uint8_t* p, size_t n, packedlog::Loc loc);
    int peerSlot(const uint8_t peer[16], bool make);
    bool declare(uint16_t index);
    Entry* findEntry(uint16_t peer, uint64_t counter, bool incoming);
    bool addEntry(const Entry& e);
    bool appendMsg(const Head& h, uint16_t peer, uint16_t self, const uint8_t* title, const uint8_t* content,
                   const uint8_t* fields, packedlog::Loc* loc);

    packedlog::Log log_;
    Entry* list_ = nullptr;
    size_t n_ = 0, cap_ = 0;
    uint8_t (*peer_)[16] = nullptr;          // by index
    uint16_t* declaredIn_ = nullptr;         // segment (low 16 bits) + 1 in which the index was last declared
    size_t peers_ = 0, peerCap_ = 0;
    uint8_t* work_ = nullptr;                // a record being built or read
    bool lowBattery_ = false;
    Lost lost_;
    bool intentOpen_ = false;                // while reading: an INTENT without its MSG so far
    Key intentKey_;
    uint32_t moveSeg_ = 0;                   // while making room: the segment being emptied
};

}  // namespace msglog
