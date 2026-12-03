#pragma once

#include "FlashStore.h"
#include "SDStore.h"
#include "WriteQueue.h"
#include "MessageRecord.h"
#include "StorageLease.h"
#include "ConversationView.h"
#include "MsgLog.h"
#include "MsgLogFlash.h"
#include <vector>
#include <string>
#include <utility>

namespace handheld::storage {

// Storage-only semantic executor. All record reads, revisions, counters and
// medium selection happen under one filesystem lease on the executor task.
class MessageTransactions final : public WriteQueue::Executor {
public:
    bool begin(FlashStore* flash, SDStore* sd, bool external, bool deferred);
    void execute(const Request&, uint8_t*, size_t length, size_t capacity, Result&) override;
    void setExternal(bool enabled) { _external = enabled; clearSummaries(); } // owner, quiescent only
    bool external() const { return _external; }

    struct Cursor {
        File directory;
        FlashStore::NameScan names;   // flash records: name-only scan of one shard folder
        FlashStore::NameScan shards;  // flash peer folder: its shard subfolders
        char shardName[12] = {};      // shard folder currently open in `names`
        uint8_t peer[16] = {};
        uint32_t cutoff = 0;
        uint8_t medium = 0;
        size_t logAt = 0;             // packed store: the next entry (records) or peer (peers) to look at
        bool opened = false;
        bool flashBackups = false;    // a shard visited so far holds a .bak record copy (sticky)
        bool namesOnly = false;       // caller never loads records: skip the .bak pre-pass
        Error error = Error::None;
    };
    // Caller holds an explicit filesystem lease. No retained filename vector.
    void beginRecords(Cursor&, const uint8_t peer[16], MessageDocument* scratch = nullptr);
    bool nextRecord(Cursor&, RecordKey&);
    bool nextPeer(Cursor&, char peerHex[33]); // unordered unique peers, one pass per root
    bool nextPeer(const char* afterHex, char peerHex[33], Error&);
    Error load(const RecordKey&, MessageDocument&, StoredRecordHeader&);
    uint32_t deletedThrough(const uint8_t peer[16]);
    uint32_t nextCounter() const { return _nextCounter; }
    uint64_t mutationEpoch() const { return _mutationEpoch; } // caller holds lease
    using RecentIds = std::vector<std::pair<uint32_t, std::string>>;
    // Shared aggregate semantics. Optional bounded startup hints
    // run on the boot owner only; ordinary queries pass no heap-owning outputs.
    Error summarize(const uint8_t peer[16], ConversationView&, ConversationSelector&,
        RecentIds* recent = nullptr, size_t recentCapacity = 0, uint32_t* latestRevision = nullptr);
    // Boot metadata pass (owner, before the worker starts): while open, summarize() also
    // collects the pending outgoing keys and seeds the duplicate-ID index, so outgoing
    // recovery and the first incoming save do not re-read every record.
    void beginStartupScan();
    void endStartupScan(bool complete);
    int pendingCached();   // pending outgoing keys held, -1 when the cache is not valid
    // Where flash record reads spend their time (microseconds, cumulative since boot).
    struct ReadProfile { uint32_t opens = 0; uint64_t openUs = 0, parseUs = 0, closeUs = 0, listUs = 0; };
    static ReadProfile& readProfile() { static ReadProfile p; return p; }
    // Flash space upkeep (create path): from SpaceHighPct used, the oldest messages are
    // removed until SpaceLowPct; at SpaceRefusePct new messages are refused so the rest of
    // the flash (identity, ratchets, contacts, settings) keeps room to write.
    static constexpr uint8_t SpaceHighPct = 85, SpaceLowPct = 80, SpaceRefusePct = 92;
    // Usage is read (it walks the whole FS: seconds) only when the creates since the last
    // reading could have filled the room left below SpaceHighPct. A create costs about one
    // 4 KB block (a small record lives in its folder's block; a new shard folder adds two).
    static constexpr uint32_t SpaceCreateCost = 4096;
    static constexpr uint32_t KeepPerConversation = 10;  // newest records never removed for space
    static constexpr uint32_t SpaceEvictBatch = 12;      // oldest records removed in one pass (~1 s each)
    // capBytes: bench/stress-test override (RAM only): message upkeep treats the flash as
    // this size, so removal and refusal happen after ~100 messages instead of ~1,600.
    struct SpaceStats { uint8_t usedPct = 0; bool full = false; uint16_t sinceCheck = 0, checkEvery = 0;
                        uint32_t removed = 0, passes = 0; uint64_t capBytes = 0;
                        uint64_t usedEst = 0;      // flash bytes used: last reading + creates - removals
                        uint16_t holdOff = 0;      // creates to skip before the next removal pass
                        uint32_t packedBudget = 0; // packed store: bytes it may take (0 = PackedBudget); tests (msgbudget)
                        uint64_t flashUsedAt = 0;  // packed store: the flash's use at the last reading
                        uint16_t sinceFlash = 0;   // packed store: creates since that reading
                        int64_t budget = 0;        // worst-case bytes creates may still use before the next reading
                        uint64_t effectiveTotal(uint64_t real) const { return capBytes && capBytes < real ? capBytes : real; } };
    // Who the owner knows (saved contacts, group members): hashes, 16 bytes each, sorted. From the
    // main loop, whenever the list changed; read by the storage task. To make room, messages of
    // everybody else go first, all of them, oldest first: a flood from made-up senders can push
    // out only strangers' messages, and never fills the flash for good. (A conversation the
    // owner wrote in counts as known too.)
    static void setKnownPeers(const uint8_t* hashes, size_t count);
    static SpaceStats& spaceStats() { static SpaceStats s; return s; }

    // Record index: every flash record's header (counter, direction, status, read flag,
    // revision, timestamp, message-ID prefix) in RAM, kept current by every write, and
    // saved to flash (/msgindex.bin) after a quiet spell. Boot then reads one file instead
    // of opening every record (~36 ms each on the unit), once the record names listed at
    // boot match the saved index. The file is removed before the first change after it was
    // saved, so a power cut leaves either a current index or none (then a full scan).
    // Off while the SD archive is on (flash is then only a cache of the card).
    bool startupFromIndex(uint32_t& conversations, int& unread, RecentIds& recent);
    bool saveIndexIfIdle(uint32_t quietMs);   // owner; true when it wrote the file
    // millis() of the last key / touch, set by the board's main loop (0 = never). The index
    // save stalls the main loop for 1-4 s, so it waits until the user has been away 20 s.
    static uint32_t& userActiveAtMs() { static uint32_t value = 0; return value; }
    struct IndexStats { uint32_t entries = 0, saves = 0, loadMs = 0; bool valid = false, onDisk = false, used = false; };
    IndexStats indexStats();
    bool indexVerify(uint32_t& checked, uint32_t& mismatches);   // owner; stress tests

    // The packed message store (MsgLog.h): since 2026-12 the flash keeps messages in a few
    // log files (/msglog) instead of one JSON file each. Everything above this class is as it
    // was: records are still handed around as the same JSON documents, built from the log when
    // read and taken apart when written. Messages of older firmware (/messages/<peer>/<shard>/
    // *.json) are moved in at the first start; the per-conversation ".deleted" markers stay
    // where they are. With the SD archive on, the card keeps its JSON files as before.
    bool packed() const { return _packed; }
    static bool packedOn() { return _packed; }
    msglog::Store* packedLog() { return _log; }
    // Bytes the packed store may take before the oldest messages go (flashcap overrides: tests).
    static constexpr uint32_t PackedBudget = 1024UL * 1024UL;
    struct PackedStats {
        uint32_t moved = 0, moveMs = 0, skipped = 0; bool moveStopped = false;
        // The journal at the start (MsgLog lost()): a message was being stored when the power
        // went or the radio reset, and was lost. lostKnown: the journal says whose.
        bool lost = false, lostKnown = false, lostIncoming = false;
        uint8_t lostPeer[16] = {}; uint32_t lostCounter = 0;
    };
    static PackedStats& packedStats() { static PackedStats s; return s; }
    // Kept messages ("keep forever"): at most this many, so they can never fill the store.
    // (owner 2026-12-02: "keep like 2000"), and at most KeepMaxBytes of the store's 1 MB, so
    // voice messages cannot take it all; the rest stays for the newest messages.
    static constexpr uint32_t KeepMax = 2000;
    static constexpr uint32_t KeepMaxBytes = 600UL * 1024;
    // Conversations kept as a whole: their new messages are kept as they arrive (the app's list).
    static bool (*keepPeer)(const uint8_t peer[16]);
    // Low battery: the store moves no records to make room (a store that needs room is refused).
    static void setLowBattery(bool on);
    static uint32_t keptCount();
    static uint32_t keptBytes();                  // flash bytes of the kept messages (cached)

private:
    struct Summary {
        ConversationView row;
        uint32_t counter = 0, revision = 0, used = 0;
        bool incoming = false;
    };
    static_assert(sizeof(Summary) == Budget::ConversationSummaryBytes, "Review summary retention budget");
    static constexpr size_t SummaryCapacity = Budget::conversationSummaryCapacity(WriteQueue::CompactProfile);
    void clearSummaries();
    void invalidateSummary(const uint8_t peer[16]);
    Summary* findSummary(const uint8_t peer[16]);
    void rememberSummary(const ConversationView&, const ConversationSelector&, uint32_t revision);
    void checkSummaryMedia();
    // Incoming message-ID index for the duplicate check on create. Without it every
    // incoming create loads every earlier incoming record of that peer. Entries are
    // (first 4 ID bytes << 32 | counter); a prefix hit is confirmed by loading that one
    // record, so the index only has to be complete, never exact. Built by the first
    // full scan, appended by later creates, dropped by any other kind of change.
    // Kept out of line (idIndexState()) so the inline executor stays within its byte budget.
    struct IdIndex {
        uint8_t peer[16] = {};
        std::vector<uint64_t> ids;
        uint32_t used = 0;
        bool valid = false, hasRecords = false;
    };
    static constexpr size_t IdIndexPeers = 4, IdIndexMax = 1024;   // <= 8 KB per conversation
    // Sorted (counter, peer) keys of outgoing records with status 1/2, complete only
    // while valid. Recovery's ReadPending answers from it with one load per query.
    static constexpr size_t PendingMax = 256;
    struct IdIndexState {
        const MessageTransactions* owner = nullptr;
        IdIndex slots[IdIndexPeers];
        uint32_t clock = 0;
        std::vector<RecordKey> pending;
        bool pendingValid = false, startup = false, pendingOverflow = false;
    };
    void dropPending();
    void notePending(const RecordKey&, bool isPending);
    IdIndexState& idIndexState();
    IdIndex* findIdIndex(const uint8_t peer[16], bool touch);
    void dropIdIndex(const uint8_t* peer);   // nullptr drops every peer
    void installIdIndex(const uint8_t peer[16], std::vector<uint64_t>&& ids, bool hasRecords);
    static uint64_t idEntry(const uint8_t id[32], uint32_t counter) {
        uint32_t prefix; memcpy(&prefix, id, 4); return (uint64_t(prefix) << 32) | counter;
    }
    struct Medium {
        FlashStore* flash = nullptr;
        SDStore* sd = nullptr;
        bool isReady() const { return flash ? flash->isReady() : sd && sd->isReady(); }
        bool exists(const char* path) { return flash ? flash->exists(path) : sd && sd->exists(path); }
        bool remove(const char* path) { return flash ? flash->remove(path) : sd && sd->remove(path); }
        bool rename(const char* from, const char* to) { return flash ? flash->rename(from, to) : sd && sd->rename(from, to); }
        bool ensureDir(const char* path) { return flash ? flash->ensureDir(path) : sd && sd->ensureDir(path); }
        File open(const char* path, const char* mode = "r") { return flash ? flash->openFile(path, mode) : sd ? sd->openFile(path, mode) : File(); }
        Error write(const char* path, const AtomicSource& source) { return flash ? flash->writeAtomic(path, source) : sd ? sd->writeAtomic(path, source) : Error::Unavailable; }
    };
    Medium medium(unsigned index) const { return index == 0 ? Medium{_flash, nullptr} : Medium{nullptr, _external ? _sd : nullptr}; }
    void path(const RecordKey&, unsigned medium, char output[128], const char* suffix = "") const;
    void directory(const uint8_t peer[16], unsigned medium, char output[96]) const;
    // Flash records live in /messages/<peer>/<shard>/, shard = counter / ShardSpan
    // (8 decimal digits, so names sort by counter). LittleFS walks a whole folder
    // for every lookup; small folders keep each open cheap. SD keeps the flat layout.
    static constexpr uint32_t ShardSpan = 64;
    static bool shardName(const char* name);
    void recordDirectory(const RecordKey&, unsigned medium, char output[128]) const;
    bool migrateFlatLayout();          // older flat flash folders -> shards (idempotent)
    bool eraseFlashPeer(const char* parent);   // every record + shard; keeps .deleted markers
    Error openDirectory(unsigned medium, const char* path, bool required, File&);
    bool nextFlashRecord(Cursor&, RecordKey&);
    bool nextFlashRecordTimed(Cursor&, RecordKey&);
    // load() for a key the cursor just produced, in the same lease: reuses the cursor's
    // delete cutoff and skips the flash .bak probe when the directory has none.
    Error load(const RecordKey&, MessageDocument&, StoredRecordHeader&, const Cursor* scan);
    static bool filename(const char*, uint32_t&, bool&);
    Error inspect(const RecordKey&, unsigned medium, const char* suffix, MessageDocument&, StoredRecordHeader&,
                  bool* parsed = nullptr,
                  bool* missing = nullptr);
    Error commit(const RecordKey&, MessageDocument&, bool creating, Result&);
    void create(const Request&, uint8_t*, Result&);
    void update(const Request&, Result&);
    void markRead(const Request&, Result&);
    void setKeep(const Request&, Result&);
    void kept(const Request&, uint8_t* bytes, size_t capacity, Result&);
    void deleteRecord(const Request&, Result&);
    void erase(const Request&, Result&);
    void read(const Request&, uint8_t*, size_t, Result&);
    void history(const Request&, uint8_t*, size_t, Result&);
    void pending(const Request&, uint8_t*, size_t, Result&);
    void conversationPage(const Request&, uint8_t*, size_t, Result&);
    void conversation(const Request&, uint8_t*, size_t, Result&);
    void trim(const Request&, Result&);
    bool makeRoom(int32_t& unreadDelta, bool newConversation);   // false = flash full, refuse the create
    uint64_t evictOldest(uint64_t bytes, int32_t& unreadDelta);   // returns bytes freed (estimate)
    bool reserveCounter(uint32_t&);
    bool retainedCopy(const RecordKey&, unsigned medium, MessageDocument&);
    bool initializeCounter();
    struct RecordIndex;
    static RecordIndex& recordIndex();
    void indexUpsert(const RecordKey&, const StoredRecordHeader&);
    void indexRemove(const RecordKey&);
    void indexDropPeer(const uint8_t peer[16]);
    void indexInvalidate(const char* why);
    void indexNoteRecent(uint32_t counter, const uint8_t id[32]);
    bool indexUsable() const;
    Error summaryFromIndex(const uint8_t peer[16], ConversationView&, ConversationSelector&, uint32_t* latestRevision);
    void indexBeforeMutation();
    uint32_t deletedThrough(const uint8_t peer[16], MessageDocument&, uint8_t* markerState = nullptr,
                            Error* markerError = nullptr);
    bool packedBegin();
    bool convertLegacy();
    bool packedPut(const RecordKey&, MessageDocument&, const StoredRecordHeader&, bool journal);
    Error packedInspect(const RecordKey&, MessageDocument&, StoredRecordHeader&, bool* parsed, bool* missing);
    Error packedCommit(const RecordKey&, MessageDocument&, bool creating);
    bool makeRoomPacked(int32_t& unreadDelta);
    bool indexFromLog();
    bool peerInLog(const uint8_t peer[16]) const;
    bool startupTail(uint32_t& conversations, int& unread, RecentIds& recent, uint32_t started);
    // Static: there is one message store, and this object lives in a buffer of a fixed size
    // inside MessageStore (see the static_assert in MessageStoreTransactions.cpp).
    static msglog::FlashSegFs* _segFs;
    static msglog::Store* _log;
    static bool _packed;
    FlashStore* _flash = nullptr;
    SDStore* _sd = nullptr;
    bool _external = false, _deferred = false;
    uint8_t _blockedMedia = 0, _preferBackup = 0;
    uint32_t _nextCounter = 1, _reservedThrough = 0;
    uint64_t _mutationEpoch = 1;
    uint32_t _summaryClock = 0;
    uint8_t _summaryMedia = 0;
    Summary _summaries[SummaryCapacity];
};

} // namespace handheld::storage
