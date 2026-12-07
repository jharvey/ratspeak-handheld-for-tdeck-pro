#include "MessageTransactions.h"
#include "config/Config.h"
#include <Preferences.h>
#include <limits>
#include <string>
#include <vector>
#include <array>
#include <mutex>
#include <new>
#include <algorithm>
#include <cerrno>
#include <time.h>
#include <esp_timer.h>
#include "util/DisplayText.h"
#include "util/EventTrace.h"

namespace handheld::storage {

namespace {
constexpr const char* IndexPath = "/msgindex.bin";
constexpr const char* IndexTemp = "/msgindex.tmp";
constexpr uint32_t IndexMagic = 0x494D5352u;   // "RSMI"
constexpr uint16_t IndexVersion = 1;
constexpr size_t IndexRecentCap = 128;
constexpr size_t IndexMaxFile = 1u << 20;
uint64_t fnv64(const uint8_t* data, size_t length, uint64_t hash = 1469598103934665603ULL) {
    for (size_t i = 0; i < length; ++i) { hash ^= data[i]; hash *= 1099511628211ULL; }
    return hash;
}
uint64_t keyMix(uint32_t counter, bool incoming) {
    uint64_t x = (uint64_t(counter) << 1) | (incoming ? 1u : 0u);
    x ^= x >> 33; x *= 0xff51afd7ed558ccdULL; x ^= x >> 33; x *= 0xc4ceb9fe1a85ec53ULL; x ^= x >> 33;
    return x;
}
template <typename T> void put(std::vector<uint8_t>& out, const T& value) {
    const auto* bytes = reinterpret_cast<const uint8_t*>(&value); out.insert(out.end(), bytes, bytes + sizeof(T));
}
uint32_t s_keptBytes = 0;             // MessageTransactions::keptBytes()
bool s_keptBytesKnown = false;
msglog::Key logKey(const RecordKey& key) {       // a record's name in the packed store
    msglog::Key k;
    memcpy(k.peer, key.peer, 16);
    k.counter = key.counter;
    k.incoming = key.incoming;
    return k;
}
template <typename T> bool take(const std::vector<uint8_t>& in, size_t& at, T& value) {
    if (at > in.size() || in.size() - at < sizeof(T)) return false;
    memcpy(&value, in.data() + at, sizeof(T)); at += sizeof(T); return true;
}
}  // namespace

struct MessageTransactions::RecordIndex {
    // timestamp: as the firmware held it (the JSON copy can differ in the last digits); not
    // used for decisions, the newest record is always read for its own timestamp and preview.
    struct Entry { double timestamp; uint32_t counter, revision, idPrefix; uint16_t peer; uint8_t status, flags; };
    static_assert(sizeof(Entry) == 24, "index entry layout is the file format");
    enum : uint8_t { Incoming = 1, Read = 2, HasId = 4 };
    struct Print { std::array<uint8_t, 16> peer; uint32_t count; uint64_t hash;
                   bool operator==(const Print& o) const { return peer == o.peer && count == o.count && hash == o.hash; }
                   bool operator<(const Print& o) const { return peer < o.peer; } };
    using Id = std::array<uint8_t, 32>;
    std::vector<std::array<uint8_t, 16>> peers;
    std::vector<Entry> entries;
    std::vector<std::pair<uint32_t, Id>> recent;
    std::vector<Print> listed;              // what the boot listing found (initializeCounter)
    bool listedOk = false, building = false, valid = false, used = false;
    bool onDisk = true;                     // unknown at boot: removed before the first change
    bool dirty = false;
    uint32_t lastChangeMs = 0, saves = 0, loadMs = 0;

    int peerSlot(const uint8_t peer[16], bool create) {
        for (size_t i = 0; i < peers.size(); ++i) if (!memcmp(peers[i].data(), peer, 16)) return int(i);
        if (!create || peers.size() >= UINT16_MAX) return -1;
        std::array<uint8_t, 16> p; memcpy(p.data(), peer, 16); peers.push_back(p); return int(peers.size() - 1);
    }
    Entry* find(int slot, uint32_t counter, bool incoming) {
        for (auto& e : entries)
            if (e.peer == slot && e.counter == counter && bool(e.flags & Incoming) == incoming) return &e;
        return nullptr;
    }
    std::vector<Print> prints() const {
        std::vector<Print> out;
        for (size_t s = 0; s < peers.size(); ++s) {
            Print p{peers[s], 0, 0};
            for (const auto& e : entries) if (e.peer == s) { ++p.count; p.hash += keyMix(e.counter, e.flags & Incoming); }
            if (p.count) out.push_back(p);
        }
        std::sort(out.begin(), out.end());
        return out;
    }
    void clear() {
        std::vector<std::array<uint8_t, 16>>().swap(peers); std::vector<Entry>().swap(entries);
        std::vector<std::pair<uint32_t, Id>>().swap(recent);
    }
};

MessageTransactions::RecordIndex& MessageTransactions::recordIndex() { static RecordIndex index; return index; }

static bool historyLess(HistoryEntry a, HistoryEntry b) {
    return a.counter < b.counter || (a.counter == b.counter && a.incoming < b.incoming);
}

void MessageTransactions::clearSummaries() {
    for (auto& summary : _summaries) summary.counter = 0;
    _summaryClock = 0;
    dropIdIndex(nullptr);   // same triggers: begin, media change, external toggle
    dropPending();
}

static bool pendingLess(const RecordKey& a, const RecordKey& b) {
    return a.counter < b.counter || (a.counter == b.counter && memcmp(a.peer, b.peer, 16) < 0);
}

void MessageTransactions::dropPending() {
    auto& state = idIndexState();
    state.pendingValid = false;
    std::vector<RecordKey>().swap(state.pending);
}

void MessageTransactions::notePending(const RecordKey& key, bool isPending) {
    auto& state = idIndexState();
    if (!state.pendingValid && !state.startup) return;
    auto& keys = state.pending;
    const auto at = std::lower_bound(keys.begin(), keys.end(), key, pendingLess);
    const bool present = at != keys.end() && !pendingLess(key, *at);
    if (present && !isPending) keys.erase(at);
    else if (!present && isPending) {
        if (keys.size() >= PendingMax) { state.pendingOverflow = true; dropPending(); return; }
        try { keys.insert(at, key); }
        catch (const std::bad_alloc&) { state.pendingOverflow = true; dropPending(); }
    }
}

int MessageTransactions::pendingCached() {
    auto& state = idIndexState();
    return state.pendingValid ? int(state.pending.size()) : -1;
}

void MessageTransactions::beginStartupScan() {
    auto& state = idIndexState();
    dropPending();
    state.startup = true; state.pendingOverflow = false;
    auto& ix = recordIndex();
    ix.clear(); ix.valid = false; ix.building = !_external;
}

void MessageTransactions::endStartupScan(bool complete) {
    auto& state = idIndexState();
    state.startup = false;
    state.pendingValid = complete && !state.pendingOverflow;
    if (!state.pendingValid) dropPending();
    auto& ix = recordIndex();
    if (ix.building) {
        ix.building = false; ix.valid = complete;
        if (!complete) ix.clear();
        ix.dirty = complete; ix.lastChangeMs = millis();   // saved after the first quiet spell
    }
}

MessageTransactions::IdIndexState& MessageTransactions::idIndexState() {
    // One executor per device. A different instance never inherits another's index.
    static IdIndexState state;
    if (state.owner != this) {
        for (auto& index : state.slots) { index.valid = index.hasRecords = false; std::vector<uint64_t>().swap(index.ids); }
        state.clock = 0; state.owner = this;
    }
    return state;
}

MessageTransactions::IdIndex* MessageTransactions::findIdIndex(const uint8_t peer[16], bool touch) {
    auto& state = idIndexState();
    for (auto& index : state.slots)
        if (index.valid && !memcmp(index.peer, peer, 16)) {
            if (touch) index.used = ++state.clock;
            return &index;
        }
    return nullptr;
}

void MessageTransactions::dropIdIndex(const uint8_t* peer) {
    auto& state = idIndexState();
    for (auto& index : state.slots)
        if (!peer || (index.valid && !memcmp(index.peer, peer, 16))) {
            index.valid = index.hasRecords = false;
            std::vector<uint64_t>().swap(index.ids);
        }
    if (!peer) state.clock = 0;
}

void MessageTransactions::installIdIndex(const uint8_t peer[16], std::vector<uint64_t>&& ids, bool hasRecords) {
    dropIdIndex(peer);
    auto& state = idIndexState();
    if (state.clock == UINT32_MAX) dropIdIndex(nullptr);
    IdIndex* slot = &state.slots[0];
    for (auto& index : state.slots) {
        if (!index.valid) { slot = &index; break; }
        if (index.used < slot->used) slot = &index;
    }
    std::vector<uint64_t>().swap(slot->ids);
    memcpy(slot->peer, peer, 16);
    slot->ids = std::move(ids);
    slot->hasRecords = hasRecords; slot->valid = true; slot->used = ++state.clock;
}

void MessageTransactions::checkSummaryMedia() {
    const uint8_t available = (medium(0).isReady() ? 1 : 0) | (medium(1).isReady() ? 2 : 0);
    if (_summaryMedia != available) { clearSummaries(); _summaryMedia = available; }
}

void MessageTransactions::invalidateSummary(const uint8_t peer[16]) {
    for (auto& summary : _summaries)
        if (summary.counter && !memcmp(summary.row.peer, peer, 16)) summary.counter = 0;
}

MessageTransactions::Summary* MessageTransactions::findSummary(const uint8_t peer[16]) {
    checkSummaryMedia();
    if (_summaryClock == UINT32_MAX) clearSummaries();
    for (auto& summary : _summaries) {
        if (summary.counter && !memcmp(summary.row.peer, peer, 16)) {
            summary.used = ++_summaryClock; return &summary;
        }
    }
    return nullptr;
}

void MessageTransactions::rememberSummary(const ConversationView& row, const ConversationSelector& selector,
                                         uint32_t revision) {
    if (!selector.counter) return;
    checkSummaryMedia();
    if (_summaryClock == UINT32_MAX) clearSummaries();
    auto* selected = &_summaries[0];
    for (auto& summary : _summaries) {
        // A forced reduction (startup hints) can refresh an existing entry.
        // Prefer that entry even if an earlier slot was invalidated.
        if (summary.counter && !memcmp(summary.row.peer, row.peer, 16)) { selected = &summary; break; }
        if (!summary.counter || (selected->counter && summary.used < selected->used)) selected = &summary;
    }
    *selected = {row, selector.counter, revision, ++_summaryClock, bool(selector.incoming)};
}

void MessageTransactions::directory(const uint8_t peer[16], unsigned which, char output[96]) const {
    char hex[33]; encodeHex(peer, 16, hex);
    snprintf(output, 96, "%s/%s", which == 0 ? PATH_MESSAGES : SD_PATH_MESSAGES, hex);
}

void MessageTransactions::recordDirectory(const RecordKey& key, unsigned which, char output[128]) const {
    char parent[96]; directory(key.peer, which, parent);
    if (which == 0) snprintf(output, 128, "%s/%08lu", parent, (unsigned long)(key.counter / ShardSpan));
    else snprintf(output, 128, "%s", parent);
}

void MessageTransactions::path(const RecordKey& key, unsigned which, char output[128], const char* suffix) const {
    char parent[128]; recordDirectory(key, which, parent);
    snprintf(output, 128, "%s/%013lu_%c.json%s", parent, (unsigned long)key.counter,
             key.incoming ? 'i' : 'o', suffix);
}

bool MessageTransactions::shardName(const char* name) {
    if (!name || strnlen(name, 9) != 8) return false;
    for (unsigned i = 0; i < 8; ++i) if (name[i] < '0' || name[i] > '9') return false;
    return true;
}

bool MessageTransactions::filename(const char* name, uint32_t& counter, bool& incoming) {
    if (!name) return false;
    const size_t length = strnlen(name, 25);
    if (length != 20 && length != 24) return false;
    if (name[13] != '_' || (name[14] != 'i' && name[14] != 'o') ||
        memcmp(name + 15, ".json", 5) || (length == 24 && memcmp(name + 20, ".bak", 4))) return false;
    uint64_t value = 0;
    for (unsigned i = 0; i < 13; ++i) {
        if (name[i] < '0' || name[i] > '9') return false;
        value = value * 10 + unsigned(name[i] - '0');
    }
    if (value > UINT32_MAX) return false;
    counter = uint32_t(value); incoming = name[14] == 'i'; return true;
}

uint32_t MessageTransactions::deletedThrough(const uint8_t peer[16]) {
    MessageDocument document; return deletedThrough(peer, document);
}

uint32_t MessageTransactions::deletedThrough(const uint8_t peer[16], MessageDocument& document,
    uint8_t* markerState, Error* markerError) {
    if (markerState) *markerState = 0;
    if (markerError) *markerError = Error::None;
    auto flash = medium(0);
    if (!flash.isReady()) { if (markerError) *markerError = Error::Unavailable; return UINT32_MAX; }
    char parent[96], marker[128]; directory(peer, 0, parent);
    snprintf(marker, sizeof(marker), "%s/.deleted", parent);
    uint32_t cutoff = 0;
    bool exists = false, valid = false, primaryExists = false, primaryValid = false;
    uint32_t primaryCutoff = 0;
    Error uncertain = Error::None;
    for (const char* suffix : {"", ".bak"}) {
        char candidate[128]; snprintf(candidate, sizeof(candidate), "%s%s", marker, suffix);
        FlashStore::RecordFile file;
        const int opened = _flash->openRecord(candidate, file);   // one walk; ENOENT = absent
        if (opened == ENOENT) continue;
        exists = true;
        if (!suffix[0]) primaryExists = true;
        if (opened) { uncertain = Error::Read; continue; }
        if (file.size() > 512) continue;
        const auto parsed = document.parse(file);
        if (parsed == Error::Allocation || parsed == Error::Read) uncertain = parsed;
        if (parsed != Error::None || !document.document()["through"].is<uint32_t>()) continue;
        const uint32_t through = document.document()["through"].as<uint32_t>();
        if (!suffix[0]) { primaryValid = true; primaryCutoff = through; }
        else if (markerState && primaryValid && through > primaryCutoff) *markerState |= 1;
        cutoff = std::max(cutoff, through); valid = true;
    }
    if (markerState && primaryExists && !primaryValid) *markerState |= 2;
    const auto error = uncertain != Error::None ? uncertain : exists && !valid ? Error::InvalidRecord : Error::None;
    if (markerError) *markerError = error;
    return error == Error::None ? cutoff : UINT32_MAX;
}

void MessageTransactions::beginRecords(Cursor& cursor, const uint8_t peer[16], MessageDocument* scratch) {
    cursor = {}; memcpy(cursor.peer, peer, 16);
    if (scratch) cursor.cutoff = deletedThrough(peer, *scratch, nullptr, &cursor.error);
    else { MessageDocument document; cursor.cutoff = deletedThrough(peer, document, nullptr, &cursor.error); }
}

Error MessageTransactions::openDirectory(unsigned which, const char* path, bool required, File& directory) {
    auto store = medium(which);
    if (!store.isReady()) return which == 0 ? Error::Unavailable : Error::None;
    errno = 0;
    directory = store.open(path);
    const int failure = errno;
    if (directory) return directory.isDirectory() ? Error::None : Error::Read;
    // A missing peer directory is normal. A required root, a known directory
    // that refused opening, or a reported I/O failure is never successful EOF.
    if (required || store.exists(path) || (failure && failure != ENOENT))
        return failure == ENOMEM ? Error::Allocation : Error::Read;
    return Error::None;
}

bool MessageTransactions::nextFlashRecord(Cursor& cursor, RecordKey& key) {
    const int64_t started = esp_timer_get_time();
    const bool found = nextFlashRecordTimed(cursor, key);
    readProfile().listUs += uint64_t(esp_timer_get_time() - started);
    return found;
}

bool MessageTransactions::nextFlashRecordTimed(Cursor& cursor, RecordKey& key) {
    if (_packed) {                               // the log's own list, in the order stored
        const int slot = _log->peerIndex(cursor.peer);
        if (slot < 0) return false;
        while (cursor.logAt < _log->count()) {
            const auto& e = _log->at(cursor.logAt++);
            if (e.peer != slot || e.counter <= cursor.cutoff || e.counter > UINT32_MAX) continue;
            key = {}; memcpy(key.peer, cursor.peer, 16); key.counter = uint32_t(e.counter); key.incoming = (e.flags & 1) != 0;
            return true;
        }
        return false;
    }
    auto toError = [](int e) { return e == ENOMEM ? Error::Allocation : Error::Read; };
    char name[64]; bool isDir = false; int failure = 0;
    char parent[96]; directory(cursor.peer, 0, parent);
    if (!cursor.opened) {
        if (!_flash || !_flash->isReady()) { cursor.error = Error::Unavailable; return false; }
        failure = _flash->openNames(parent, cursor.shards);
        // A missing peer directory is normal (same rule as openDirectory()).
        if (failure && failure != ENOENT) { cursor.error = toError(failure); return false; }
        cursor.opened = true; cursor.flashBackups = false; cursor.shardName[0] = 0;
    }
    for (;;) {
        if (cursor.names) {
            while (_flash->nextName(cursor.names, name, sizeof(name), isDir, failure)) {
                uint32_t counter = 0; bool incoming = false;
                if (isDir || !filename(name, counter, incoming) || counter <= cursor.cutoff) continue;
                if (counter / ShardSpan != strtoul(cursor.shardName, nullptr, 10)) continue;  // misplaced
                key = {}; memcpy(key.peer, cursor.peer, 16); key.counter = counter; key.incoming = incoming;
                // A key is visited once even when it has a backup.
                if (strlen(name) == 24) { char primary[128]; path(key, 0, primary); if (_flash->exists(primary)) continue; }
                return true;
            }
            if (failure) { cursor.error = toError(failure); return false; }
            cursor.names.close();
        }
        // Next shard folder in the peer folder.
        if (!cursor.shards) return false;
        bool found = false;
        while (_flash->nextName(cursor.shards, name, sizeof(name), isDir, failure)) {
            if (isDir && shardName(name)) { found = true; break; }
        }
        if (failure) { cursor.error = toError(failure); return false; }
        if (!found) { cursor.shards.close(); return false; }
        memcpy(cursor.shardName, name, 9);
        char shard[128]; snprintf(shard, sizeof(shard), "%s/%s", parent, name);
        failure = _flash->openNames(shard, cursor.names);
        if (failure == ENOENT) continue;
        if (failure) { cursor.error = toError(failure); return false; }
        // Names-only pre-pass: does any record in this shard have a .bak copy?
        bool backups = false;
        if (!cursor.namesOnly) while (_flash->nextName(cursor.names, name, sizeof(name), isDir, failure)) {
            uint32_t counter = 0; bool incoming = false;
            if (!isDir && strlen(name) == 24 && filename(name, counter, incoming)) { backups = true; break; }
        }
        if (failure) { cursor.error = toError(failure); return false; }
        cursor.flashBackups |= backups;
        if (cursor.namesOnly) continue;   // names already open at the first entry
        failure = _flash->openNames(shard, cursor.names);
        if (failure && failure != ENOENT) { cursor.error = toError(failure); return false; }
    }
}

bool MessageTransactions::nextRecord(Cursor& cursor, RecordKey& key) {
    if (cursor.error != Error::None) return false;
    for (; cursor.medium < 2;) {
        if (cursor.medium == 0) {
            if (nextFlashRecord(cursor, key)) return true;
            if (cursor.error != Error::None) return false;
            cursor.opened = false; ++cursor.medium; continue;
        }
        auto store = medium(cursor.medium);
        if (!cursor.opened) {
            char parent[96]; directory(cursor.peer, cursor.medium, parent);
            cursor.error = openDirectory(cursor.medium, parent, false, cursor.directory);
            if (cursor.error != Error::None) return false;
            cursor.opened = true;
        }
        if (!cursor.directory || !cursor.directory.isDirectory()) {
            cursor.directory.close(); cursor.opened = false; ++cursor.medium; continue;
        }
        errno = 0;
        File file = cursor.directory.openNextFile();
        const int failure = errno;
        if (!file) {
            if (failure) { cursor.error = failure == ENOMEM ? Error::Allocation : Error::Read; return false; }
            cursor.directory.close(); cursor.opened = false; ++cursor.medium; continue;
        }
        uint32_t counter = 0; bool incoming = false;
        if (file.isDirectory() || !filename(file.name(), counter, incoming) || counter <= cursor.cutoff) continue;
        key = {}; memcpy(key.peer, cursor.peer, 16); key.counter = counter; key.incoming = incoming;
        // A key is visited once even when it has a backup or an optional mirror.
        char primary[128]; path(key, cursor.medium, primary);
        const bool backup = strlen(file.name()) == 24;
        if (backup && store.exists(primary)) continue;
        if (cursor.medium == 1 && _packed) {
            if (_log->find(logKey(key))) continue;
        } else if (cursor.medium == 1) {
            auto flash = medium(0); char candidate[128]; path(key, 0, candidate);
            if (flash.exists(candidate)) continue;
            path(key, 0, candidate, ".bak"); if (flash.exists(candidate)) continue;
        }
        return true;
    }
    return false;
}

bool MessageTransactions::nextPeer(Cursor& cursor, char output[33]) {
    output[0] = 0;
    if (cursor.error != Error::None) return false;
    while (cursor.medium < 2) {
        if (cursor.medium == 0 && _packed) {      // every peer the log has a message of
            while (cursor.logAt < _log->peerCount()) {
                const uint8_t* peer = _log->peerOf(uint16_t(cursor.logAt++));
                if (!peer || !peerInLog(peer)) continue;
                encodeHex(peer, 16, output);
                return true;
            }
            cursor.logAt = 0; cursor.opened = false; ++cursor.medium; continue;
        }
        if (!cursor.opened) {
            cursor.error = openDirectory(cursor.medium, cursor.medium == 0 ? PATH_MESSAGES : SD_PATH_MESSAGES,
                                         true, cursor.directory);
            if (cursor.error != Error::None) return false;
            cursor.opened = true;
        }
        if (!cursor.directory) { cursor.opened = false; ++cursor.medium; continue; }
        errno = 0;
        File entry = cursor.directory.openNextFile();
        const int failure = errno;
        if (!entry) {
            if (failure) { cursor.error = failure == ENOMEM ? Error::Allocation : Error::Read; return false; }
            cursor.directory.close(); cursor.opened = false; ++cursor.medium; continue;
        }
        uint8_t peer[16]; const char* name = entry.name();
        if (!entry.isDirectory() || !decodeHex(name, strnlen(name, 33), peer, 16)) continue;
        if (cursor.medium == 1 && _packed) {
            if (peerInLog(peer)) continue;        // already visited from the flash
        } else if (cursor.medium == 1) {
            char parent[96]; directory(peer, 0, parent); File known;
            cursor.error = openDirectory(0, parent, false, known);
            if (cursor.error != Error::None) return false;
            if (known) continue; // Flash peer already visited; summarize spans both media.
        }
        memcpy(output, name, 33); return true;
    }
    return false;
}

bool MessageTransactions::nextPeer(const char* after, char output[33], Error& error) {
    output[0] = 0;
    if (error != Error::None) return false;
    Cursor cursor; char peer[33];
    while (nextPeer(cursor, peer)) {
        if (strcmp(peer, after) <= 0 || (output[0] && strcmp(peer, output) >= 0)) continue;
        memcpy(output, peer, 33);
    }
    error = cursor.error;
    if (error != Error::None) return false;
    return output[0] != 0;
}

Error MessageTransactions::inspect(const RecordKey& key, unsigned which, const char* suffix,
                                   MessageDocument& document, StoredRecordHeader& header, bool* parsed,
                                   bool* missing) {
    char filePath[128]; path(key, which, filePath, suffix);
    if (missing) *missing = false;
    Error error;
    if (which == 0 && _packed) {                 // the log holds one copy of a record, never a ".bak"
        if (suffix[0]) { if (missing) *missing = true; return Error::Read; }
        return packedInspect(key, document, header, parsed, missing);
    }
    if (which == 0 && _flash) {
        // One directory walk (fopen) instead of Arduino open()'s three; ENOENT also
        // answers the caller's exists() question for free.
        auto& profile = readProfile();
        const int64_t t0 = esp_timer_get_time();
        FlashStore::RecordFile file;
        const int opened = _flash->openRecord(filePath, file);
        const int64_t t1 = esp_timer_get_time();
        ++profile.opens; profile.openUs += uint64_t(t1 - t0);
        if (opened) { if (missing) *missing = opened == ENOENT; return Error::Read; }
        if (parsed) *parsed = true;
        error = document.parse(file);
        const int64_t t2 = esp_timer_get_time();
        file.close();
        profile.parseUs += uint64_t(t2 - t1); profile.closeUs += uint64_t(esp_timer_get_time() - t2);
    } else {
        auto store = medium(which); File file = store.open(filePath);
        if (!file) return Error::Read;
        if (parsed) *parsed = true;
        error = document.parse(file);
    }
    if (error != Error::None) return error;
    header = {};
    if (!recordHeader(document.document(), header) || header.incoming != key.incoming ||
        memcmp(key.peer, key.incoming ? header.source : header.destination, 16)) return Error::InvalidRecord;
    header.counter = key.counter;
    return Error::None;
}

Error MessageTransactions::load(const RecordKey& key, MessageDocument& document, StoredRecordHeader& header) {
    return load(key, document, header, nullptr);
}

Error MessageTransactions::load(const RecordKey& key, MessageDocument& document, StoredRecordHeader& header,
                                const Cursor* scan) {
    uint32_t cutoff = 0;
    if (scan) cutoff = scan->cutoff;              // read once by beginRecords() in this lease
    else {
        Error markerError;
        cutoff = deletedThrough(key.peer, document, nullptr, &markerError);
        if (markerError != Error::None) return markerError;
    }
    if (key.counter <= cutoff) return Error::Stale;
    int best = -1, loaded = -1; uint32_t revision = 0; _blockedMedia = _preferBackup = 0;
    uint32_t primaryRevision[2] = {}, backupRevision[2] = {};
    bool primaryValid[2] = {}, backupValid[2] = {};
    Error failure = Error::Read;
    // Inspect every copy, leaving the preferred (flash primary) copy last.
    // The selected document usually remains in the existing scratch owner,
    // avoiding another complete parse for every preview/status/body slice.
    for (unsigned candidate : {3u, 2u, 1u, 0u}) {
        if (candidate == 1u && scan && !scan->flashBackups) continue;   // no flash .bak in this directory
        const unsigned which = candidate / 2; const char* suffix = candidate % 2 ? ".bak" : "";
        StoredRecordHeader current;
        bool parsed = false, missing = false;
        const auto error = inspect(key, which, suffix, document, current, &parsed, &missing);
        if (parsed) loaded = int(candidate); // Even an invalid parse replaces scratch.
        if (error != Error::None) {
            // An unreadable candidate may have a newer revision. Do not build
            // a mutation on an older mirror merely because memory/I/O failed.
            if (error == Error::Allocation) return error;
            if (error == Error::Read && !missing) {
                char candidatePath[128]; path(key, which, candidatePath, suffix); auto store = medium(which);
                if (store.exists(candidatePath)) return error;
            }
            if (missing && candidate == 0u) continue;   // flash primary absent: nothing to block
            if (candidate % 2 == 0) {
                char primary[128]; path(key, which, primary); auto store = medium(which);
                if (store.exists(primary)) _blockedMedia |= uint8_t(1u << which);
            }
            if (error == Error::Allocation || error == Error::InvalidRecord) failure = error;
            continue;
        }
        if (candidate % 2 == 0) { primaryValid[which] = true; primaryRevision[which] = current.revision; }
        else { backupValid[which] = true; backupRevision[which] = current.revision; }
        if (best < 0 || current.revision > revision ||
            (current.revision == revision && int(candidate) < best)) {
            best = int(candidate); revision = current.revision; header = current;
        }
    }
    if (best < 0) return failure;
    for (unsigned which = 0; which < 2; ++which)
        if (primaryValid[which] && backupValid[which] && backupRevision[which] > primaryRevision[which])
            _preferBackup |= uint8_t(1u << which);
    if (loaded == best) return Error::None;
    return inspect(key, unsigned(best) / 2, best % 2 ? ".bak" : "", document, header);
}

bool MessageTransactions::eraseFlashPeer(const char* parent) {
    // Collect names first: removing entries while readdir walks a folder is not portable.
    auto list = [this](const char* folder, std::vector<std::string>& files, std::vector<std::string>* dirs) {
        FlashStore::NameScan scan; char name[64]; bool isDir = false; int failure = 0;
        const int opened = _flash->openNames(folder, scan);
        if (opened == ENOENT) return true;
        if (opened) return false;
        while (_flash->nextName(scan, name, sizeof(name), isDir, failure)) {
            if (isDir) { if (dirs) dirs->push_back(name); continue; }
            files.push_back(name);
        }
        return failure == 0;
    };
    std::vector<std::string> files, shards;
    if (!list(parent, files, &shards)) return false;
    bool erased = true;
    for (const auto& file : files) {
        if (strncmp(file.c_str(), ".deleted", 8) == 0) continue;
        erased = _flash->remove((std::string(parent) + "/" + file).c_str()) && erased;
    }
    for (const auto& shard : shards) {
        if (!shardName(shard.c_str())) continue;
        const std::string folder = std::string(parent) + "/" + shard;
        std::vector<std::string> inner;
        if (!list(folder.c_str(), inner, nullptr)) { erased = false; continue; }
        for (const auto& file : inner) erased = _flash->remove((folder + "/" + file).c_str()) && erased;
        erased = _flash->removeDir(folder.c_str()) && erased;
    }
    return erased;
}

bool MessageTransactions::migrateFlatLayout() {
    // Firmware before 0.8 kept every flash record directly in /messages/<peer>/.
    // Move each record into its shard. A rename is atomic, so a power cut leaves
    // every record in exactly one place; the next boot finishes the rest.
    FlashStore::NameScan peers; char name[64]; bool isDir = false; int failure = 0;
    if (_flash->openNames(PATH_MESSAGES, peers)) return true;   // nothing there yet
    std::vector<std::string> peerNames;
    while (_flash->nextName(peers, name, sizeof(name), isDir, failure)) {
        uint8_t peer[16];
        if (isDir && strnlen(name, 33) == 32 && decodeHex(name, 32, peer, 16)) peerNames.push_back(name);
    }
    peers.close();
    if (failure) return false;
    const unsigned long started = millis(); unsigned moved = 0, dropped = 0;
    for (const auto& peerHex : peerNames) {
        char parent[96]; snprintf(parent, sizeof(parent), "%s/%s", PATH_MESSAGES, peerHex.c_str());
        std::vector<std::string> flat;
        {
            FlashStore::NameScan scan;
            if (_flash->openNames(parent, scan)) continue;
            while (_flash->nextName(scan, name, sizeof(name), isDir, failure)) {
                if (isDir) continue;
                const size_t length = strnlen(name, 25);
                if ((length == 20 || length == 24) && name[13] == '_') flat.push_back(name);
            }
            if (failure) return false;
        }
        if (flat.empty()) continue;
        uint8_t peer[16]; decodeHex(peerHex.c_str(), 32, peer, 16);
        for (const auto& file : flat) {
            char from[128]; snprintf(from, sizeof(from), "%s/%s", parent, file.c_str());
            const bool temporary = file.size() == 24 && !memcmp(file.c_str() + 20, ".tmp", 4);
            char canonical[21]; memcpy(canonical, file.c_str(), 20); canonical[20] = 0;
            uint32_t counter = 0; bool incoming = false;
            if (temporary || !filename(file.c_str(), counter, incoming)) {
                // Interrupted-write leftovers (.tmp) are what trim() would delete anyway.
                if (temporary && filename(canonical, counter, incoming)) { _flash->remove(from); ++dropped; }
                continue;
            }
            RecordKey key; memcpy(key.peer, peer, 16); key.counter = counter; key.incoming = incoming;
            char shard[128], to[128]; recordDirectory(key, 0, shard);
            path(key, 0, to, file.size() == 24 ? ".bak" : "");
            if (!_flash->ensureDir(shard)) return false;
            if (_flash->exists(to)) {
                // Both copies exist only if a newer firmware wrote the shard copy
                // first; that one is current. Keep the flat one as a .old remnant.
                char old[128]; snprintf(old, sizeof(old), "%s.old", from);
                _flash->rename(from, old); continue;
            }
            if (!_flash->rename(from, to)) return false;
            ++moved;
            if ((moved & 31) == 0) yield();
        }
    }
    if (moved || dropped)
        Serial.printf("[MSGSTORE] moved %u records into shard folders (%u leftovers dropped) in %lu ms\n",
                      moved, dropped, millis() - started);
    return true;
}

bool MessageTransactions::begin(FlashStore* flash, SDStore* sd, bool external, bool deferred) {
    handheld::assertDeviceOwner();
    _flash = flash; _sd = sd; _external = external; _deferred = deferred;
    clearSummaries(); checkSummaryMedia();
    if (!StorageLease::initialize()) return false;
    StorageLease lease;
    if (!lease.held() || !_flash || !_flash->isReady() || !_flash->ensureDir(PATH_MESSAGES)) return false;
    if (_external && _sd && _sd->isReady()) _sd->ensureDir(SD_PATH_MESSAGES);
    if (!migrateFlatLayout()) return false;
    if (!packedBegin()) return false;
    return initializeCounter();
}

bool MessageTransactions::initializeCounter() {
    Preferences preferences;
    if (!preferences.begin(NVS_NS_MSG, false)) return false;
    _nextCounter = std::max(uint32_t(1), preferences.getUInt("msgctr", 0));
    preferences.end(); _reservedThrough = _nextCounter;
    // Always reconcile the persisted ceiling with imported/recovered files. The same
    // names-only listing fingerprints each conversation for the saved record index.
    auto& ix = recordIndex();
    ix.listedOk = false; std::vector<RecordIndex::Print>().swap(ix.listed);
    char previous[33] = {}, peerHex[33]; Error scanError = Error::None;
    while (nextPeer(previous, peerHex, scanError)) {
        memcpy(previous, peerHex, 33); uint8_t peer[16]; decodeHex(peerHex, 32, peer, 16);
        Cursor cursor; beginRecords(cursor, peer); cursor.namesOnly = true; RecordKey key;
        if (cursor.cutoff == UINT32_MAX) { _nextCounter = UINT32_MAX; return true; }
        _nextCounter = std::max(_nextCounter, cursor.cutoff + 1);
        RecordIndex::Print print{}; memcpy(print.peer.data(), peer, 16);
        while (nextRecord(cursor, key)) {
            if (key.counter == UINT32_MAX) { _nextCounter = UINT32_MAX; return true; }
            _nextCounter = std::max(_nextCounter, key.counter + 1);
            ++print.count; print.hash += keyMix(key.counter, key.incoming);
        }
        if (cursor.error != Error::None) return false;
        if (print.count) { try { ix.listed.push_back(print); } catch (const std::bad_alloc&) { return false; } }
    }
    std::sort(ix.listed.begin(), ix.listed.end());
    ix.listedOk = scanError == Error::None;
    return scanError == Error::None;
}

bool MessageTransactions::reserveCounter(uint32_t& counter) {
    if (_nextCounter == UINT32_MAX) return false;
    counter = _nextCounter;
    if (_nextCounter >= _reservedThrough) {
        const uint32_t ceiling = _nextCounter > UINT32_MAX - 32 ? UINT32_MAX : _nextCounter + 32;
        Preferences preferences;
        if (!preferences.begin(NVS_NS_MSG, false)) return false;
        const bool saved = preferences.putUInt("msgctr", ceiling) == sizeof(uint32_t) &&
            preferences.getUInt("msgctr", 0) == ceiling;
        preferences.end();
        if (!saved) return false;
        _reservedThrough = ceiling;
    }
    ++_nextCounter;
    return true;
}

Error MessageTransactions::commit(const RecordKey& key, MessageDocument& document, bool creating, Result& result) {
    JsonSource source(document);
    if (source.error() != Error::None) return source.error();
    if (document.document().overflowed() || source.length() > (creating ? Budget::MaxNewJson : Budget::MaxStoredFile))
        return Error::InvalidRecord;
    bool committed = false; Error error = Error::Unavailable;
    for (unsigned which = 0; which < 2; ++which) {
        auto store = medium(which); auto& outcome = which == 0 ? result.flash : result.sd;
        if (which == 1 && !_external) continue;
        outcome.attempted = true;
        if (!store.isReady()) { outcome.error = Error::Unavailable; continue; }
        if (which == 0 && _packed) {
            outcome.error = packedCommit(key, document, creating);
            outcome.committed = outcome.error == Error::None;
            committed |= outcome.committed;
            if (!outcome.committed) error = outcome.error;
            continue;
        }
        try {
            char parent[128], filePath[128]; recordDirectory(key, which, parent); path(key, which, filePath);
            char backup[128]; path(key, which, backup, ".bak");
            if (!creating && retainedCopy(key, which, document)) outcome.error = Error::None;
            else if (!creating && (_blockedMedia & (1u << which))) outcome.error = Error::InvalidRecord;
            else if (creating && (store.exists(filePath) || store.exists(backup))) outcome.error = Error::Stale;
            else if (!creating && (_preferBackup & (1u << which)) &&
                     (!store.remove(filePath) || !store.rename(backup, filePath))) outcome.error = Error::Rename;
            else if (!store.ensureDir(parent)) outcome.error = Error::Write;
            else outcome.error = store.write(filePath, source);
        } catch (const std::bad_alloc&) { outcome.error = Error::Allocation; }
        catch (...) { outcome.error = Error::Internal; }
        outcome.committed = outcome.error == Error::None;
        committed |= outcome.committed;
        if (!outcome.committed) error = outcome.error;
    }
    if (result.flash.committed) {
        StoredRecordHeader header;
        if (recordHeader(document.document(), header)) { header.counter = key.counter; indexUpsert(key, header); }
        else indexInvalidate("unreadable record written");
    } else if (result.flash.attempted && !(creating && result.flash.error == Error::Stale)) {
        indexInvalidate("record write failed");
    }
    return committed ? Error::None : error;
}

void MessageTransactions::create(const Request& request, uint8_t* bytes, Result& result) {
    const uint32_t cutoff = deletedThrough(request.key.peer);
    if (cutoff == UINT32_MAX) { result.error = Error::CounterExhausted; return; }
    MessageDocument document;
    bool conversationExists = false;
    const bool dedupe = request.key.incoming && request.hasMessageId;
    const uint32_t wanted = uint32_t(idEntry(request.messageId, 0) >> 32);
    auto duplicateOf = [&](const RecordKey& key, Error error, const StoredRecordHeader& header) {
        if (error != Error::None || !header.incoming || !header.hasMessageId ||
            memcmp(header.messageId, request.messageId, 32)) return false;
        result.key = key; result.revision = header.revision; result.duplicate = true;
        result.oldStatus = result.newStatus = header.status;
        result.error = commit(key, document, false, result);
        if (result.error == Error::None) result.outcome = Outcome::Committed;
        return true;
    };
    const uint32_t started = millis();
    if (IdIndex* index = findIdIndex(request.key.peer, true)) {
        conversationExists = index->hasRecords;
        if (dedupe) {
            uint32_t hits[8]; size_t count = 0; bool overflow = false;
            for (uint64_t entry : index->ids)
                if (uint32_t(entry >> 32) == wanted) { if (count < 8) hits[count++] = uint32_t(entry); else overflow = true; }
            if (overflow) dropIdIndex(request.key.peer);   // pathological prefix clash: full scan below
            else {
                for (size_t i = 0; i < count; ++i) {
                    RecordKey key; memcpy(key.peer, request.key.peer, 16); key.counter = hits[i]; key.incoming = true;
                    StoredRecordHeader header;
                    const auto error = load(key, document, header);
                    if (error == Error::Allocation || error == Error::Read) { result.error = error; return; }
                    if (duplicateOf(key, error, header)) return;
                }
            }
        }
    }
    bool scanned = false;
    if (!findIdIndex(request.key.peer, false) && indexUsable()) {
        // Record index: the message-ID prefixes are already known, no record is read.
        auto& ix = recordIndex(); const int slot = ix.peerSlot(request.key.peer, false);
        std::vector<uint64_t> built; bool indexing = true;
        uint32_t hits[8]; size_t count = 0; bool overflow = false;
        if (slot >= 0) for (const auto& e : ix.entries) {
            if (e.peer != slot) continue;
            conversationExists = true;
            if (!(e.flags & RecordIndex::Incoming) || !(e.flags & RecordIndex::HasId)) continue;
            if (dedupe && e.idPrefix == wanted) { if (count < 8) hits[count++] = e.counter; else overflow = true; }
            try {
                if (built.size() >= IdIndexMax) { indexing = false; std::vector<uint64_t>().swap(built); }
                else if (indexing) built.push_back((uint64_t(e.idPrefix) << 32) | e.counter);
            } catch (const std::bad_alloc&) { indexing = false; std::vector<uint64_t>().swap(built); }
        }
        if (!overflow) {
            for (size_t i = 0; i < count; ++i) {
                RecordKey key; memcpy(key.peer, request.key.peer, 16); key.counter = hits[i]; key.incoming = true;
                StoredRecordHeader header;
                const auto error = load(key, document, header);
                if (error == Error::Allocation || error == Error::Read) { result.error = error; return; }
                if (duplicateOf(key, error, header)) return;
            }
            if (indexing) installIdIndex(request.key.peer, std::move(built), conversationExists);
        }
        if (overflow || !indexing) conversationExists = false;   // fall through to the full scan below
    }
    if (!findIdIndex(request.key.peer, false)) {
        scanned = true;
        std::vector<uint64_t> built; bool indexing = dedupe;
        Cursor cursor; beginRecords(cursor, request.key.peer, &document); RecordKey key;
        while (nextRecord(cursor, key)) {
            conversationExists = true;
            if (!dedupe) break;
            // The filename carries the direction and inspect() rejects a mismatched
            // header, so an outgoing record can never be the duplicate: skip its load.
            if (!key.incoming) continue;
            StoredRecordHeader header;
            const auto error = load(key, document, header, &cursor);
            if (error == Error::Allocation || error == Error::Read) { result.error = error; return; }
            if (duplicateOf(key, error, header)) return;
            if (indexing && error == Error::None && header.incoming && header.hasMessageId) {
                try {
                    if (built.size() >= IdIndexMax) { indexing = false; std::vector<uint64_t>().swap(built); }
                    else built.push_back(idEntry(header.messageId, key.counter));
                } catch (const std::bad_alloc&) { indexing = false; std::vector<uint64_t>().swap(built); }
            }
        }
        if (cursor.error != Error::None) { result.error = cursor.error; return; }
        if (indexing) installIdIndex(request.key.peer, std::move(built), conversationExists);
    }
    evtrace::mark(scanned ? "dup-scan" : "dup-idx", int32_t(millis() - started));
    document.normal();
    if (!createRecord(document.document(), request, bytes)) { result.error = Error::Allocation; return; }
    if (_packed && keepPeer && keepPeer(request.key.peer) && keptCount() < KeepMax &&
        keptBytes() + 64 + request.titleLength + request.contentLength + request.fieldsLength <= KeepMaxBytes) {
        document.document()["keep"] = true;
        s_keptBytesKnown = false;                 // (its real size is counted next time)
    }
    _nextCounter = std::max(_nextCounter, cutoff + 1);
    int32_t evictedUnread = 0;
    if (!makeRoom(evictedUnread, !conversationExists)) { result.error = Error::Write; return; }   // flash full
    if (!reserveCounter(result.key.counter)) {
        result.error = _nextCounter == UINT32_MAX ? Error::CounterExhausted : Error::Write; return;
    }
    const uint32_t writing = millis();
    result.error = commit(result.key, document, true, result);
    evtrace::mark("commit", int32_t(millis() - writing));
    if (IdIndex* index = findIdIndex(request.key.peer, false)) {
        // A failed or partial commit may still have left a file: rebuild next time.
        bool keep = result.error == Error::None;
        if (keep && dedupe) {
            try {
                if (index->ids.size() >= IdIndexMax) keep = false;
                else index->ids.push_back(idEntry(request.messageId, result.key.counter));
            } catch (const std::bad_alloc&) { keep = false; }
        }
        if (keep) index->hasRecords = true; else dropIdIndex(request.key.peer);
    }
    if (result.error != Error::None) return;
    result.revision = 1; result.countDelta = 1; result.conversationDelta = conversationExists ? 0 : 1;
    result.unreadDelta = (request.key.incoming && !request.read ? 1 : 0) + evictedUnread;
    result.newStatus = request.status;
    result.outcome = Outcome::Committed;
}

void MessageTransactions::update(const Request& request, Result& result) {
    MessageDocument document; StoredRecordHeader header;
    result.error = load(request.key, document, header);
    if (result.error != Error::None) return;
    result.oldStatus = header.status; result.newStatus = request.status;
    if (header.status == request.status) {
        result.revision = header.revision; result.error = commit(request.key, document, false, result);
        if (result.error == Error::None) result.outcome = Outcome::Committed;
        return;
    }
    // A proof-confirmed record cannot regress; resend creates another record.
    if (header.status == 4) { result.error = Error::Stale; return; }
    if (header.revision == UINT32_MAX) { result.error = Error::RevisionExhausted; return; }
    document.document()["status"] = request.status;
    document.document()["store_revision"] = header.revision + 1;
    result.error = commit(request.key, document, false, result);
    if (result.error == Error::None) { result.revision = header.revision + 1; result.outcome = Outcome::Committed; }
}

void MessageTransactions::markRead(const Request& request, Result& result) {
    if (deletedThrough(request.key.peer) == UINT32_MAX) { result.error = Error::Stale; return; }
    Cursor cursor; beginRecords(cursor, request.key.peer); RecordKey key;
    MessageDocument document; StoredRecordHeader header; Error failure = Error::None;
    // Record index: visit only the records it shows unread instead of reading them all.
    std::vector<RecordKey> unreadKeys; size_t nextUnread = 0; const bool fromIndex = indexUsable();
    if (fromIndex) {
        auto& ix = recordIndex(); const int slot = ix.peerSlot(request.key.peer, false);
        if (slot >= 0) for (const auto& e : ix.entries)
            if (e.peer == slot && (e.flags & RecordIndex::Incoming) && !(e.flags & RecordIndex::Read)) {
                RecordKey k; memcpy(k.peer, request.key.peer, 16); k.counter = e.counter; k.incoming = true;
                unreadKeys.push_back(k);
            }
    }
    while (fromIndex ? nextUnread < unreadKeys.size() : nextRecord(cursor, key)) {
        if (fromIndex) key = unreadKeys[nextUnread++];
        if (!key.incoming || (request.key.counter && key.counter > request.key.counter)) continue;
        const auto error = load(key, document, header, fromIndex ? nullptr : &cursor);
        if (error != Error::None) { failure = error; continue; }
        if (header.read) continue;
        if (header.revision == UINT32_MAX) { failure = Error::RevisionExhausted; continue; }
        document.document()["read"] = true; document.document()["store_revision"] = header.revision + 1;
        Result changed;
        const auto saved = commit(key, document, false, changed);
        if (saved != Error::None) { failure = saved; continue; }
        ++result.total; result.outcome = Outcome::Committed;
        if (result.unreadDelta > INT32_MIN) --result.unreadDelta;
        auto merge = [](MediumResult& aggregate, const MediumResult& item) {
            aggregate.attempted |= item.attempted; aggregate.committed |= item.committed;
            if (item.error != Error::None) aggregate.error = item.error;
        };
        merge(result.flash, changed.flash); merge(result.sd, changed.sd);
        if (request.offset && result.total >= request.offset) break;   // batch done: caller asks again
    }
    if (cursor.error != Error::None) failure = cursor.error;
    result.error = failure;
    if (failure == Error::None || result.total) result.outcome = Outcome::Committed;
}

bool (*MessageTransactions::keepPeer)(const uint8_t peer[16]) = nullptr;

void MessageTransactions::setLowBattery(bool on) { if (_log) _log->setLowBattery(on); }

// Kept bytes: worked out again (a small read per kept message) after anything that changes
// what is kept; a message kept as it arrives adds its own size.
uint32_t MessageTransactions::keptBytes() {
    if (!_log) return 0;
    if (!s_keptBytesKnown) {
        uint32_t b = 0;
        for (size_t i = 0; i < _log->count(); ++i) if (_log->at(i).flags & 4) b += uint32_t(_log->sizeOf(_log->at(i)));
        s_keptBytes = b; s_keptBytesKnown = true;
    }
    return s_keptBytes;
}

uint32_t MessageTransactions::keptCount() {
    uint32_t n = 0;
    if (_log) for (size_t i = 0; i < _log->count(); ++i) if (_log->at(i).flags & 4) ++n;
    return n;
}

// "Keep forever": the keep mark of one message, or of every message of a conversation. A kept
// message stays when room is made (MsgLog makeRoom); at most KeepMax of them.
void MessageTransactions::setKeep(const Request& request, Result& result) {
    if (!_packed || !_log) { result.error = Error::Unavailable; return; }
    const bool keep = request.read;
    std::vector<RecordKey> keys;
    uint32_t kept = 0;
    const int slot = _log->peerIndex(request.key.peer);
    try {
        for (size_t i = 0; i < _log->count(); ++i) {
            const auto& e = _log->at(i);
            if (e.flags & 4) ++kept;
            if (slot < 0 || e.peer != uint16_t(slot) || e.counter > UINT32_MAX) continue;
            const bool incoming = (e.flags & 1) != 0;
            if (request.key.counter && (e.counter != request.key.counter || incoming != request.key.incoming)) continue;
            if (bool(e.flags & 4) == keep) continue;
            RecordKey k; memcpy(k.peer, request.key.peer, 16); k.counter = uint32_t(e.counter); k.incoming = incoming;
            keys.push_back(k);
        }
    } catch (const std::bad_alloc&) { result.error = Error::Allocation; return; }
    result.total = kept;
    if (keep && kept + keys.size() > KeepMax) { result.error = Error::CounterExhausted; return; }
    if (keep) {                                   // and the bytes they would take
        uint32_t more = 0;
        for (const auto& key : keys) if (const auto* e = _log->find(logKey(key))) more += uint32_t(_log->sizeOf(*e));
        if (keptBytes() + more > KeepMaxBytes) { result.error = Error::CounterExhausted; return; }
    }
    s_keptBytesKnown = false;
    if (request.key.counter && keys.empty() && slot >= 0 && !_log->find(logKey(request.key))) {
        result.error = Error::InvalidRecord; return;
    }
    MessageDocument document; StoredRecordHeader header; Error failure = Error::None;
    uint32_t done = 0;
    for (const auto& key : keys) {
        if (request.offset && done >= request.offset) { result.more = true; break; }
        const auto error = load(key, document, header);
        if (error != Error::None) { failure = error; continue; }
        if (header.revision == UINT32_MAX) { failure = Error::RevisionExhausted; continue; }
        document.document()["keep"] = keep; document.document()["store_revision"] = header.revision + 1;
        Result changed;
        const auto saved = commit(key, document, false, changed);
        if (saved != Error::None) { failure = saved; continue; }
        ++done;
    }
    result.total = keep ? kept + done : kept - std::min(kept, done);
    result.countDelta = 0;
    result.error = failure;
    if (failure == Error::None || done) result.outcome = Outcome::Committed;
}

void MessageTransactions::kept(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    capacity = std::min(capacity, size_t(request.readCapacity));
    const size_t limit = capacity / sizeof(KeptEntry);
    if (!limit) { result.error = Error::InvalidRecord; return; }
    if (!_packed || !_log) { result.error = Error::Unavailable; return; }
    std::vector<uint32_t> at;                     // list positions of kept messages
    try {
        for (size_t i = 0; i < _log->count(); ++i) if (_log->at(i).flags & 4) at.push_back(uint32_t(i));
    } catch (const std::bad_alloc&) { result.error = Error::Allocation; return; }
    std::sort(at.begin(), at.end(), [this](uint32_t a, uint32_t b) {
        const auto &x = _log->at(a), &y = _log->at(b);
        return x.ts != y.ts ? x.ts > y.ts : a > b;    // newest first; the later stored on a tie
    });
    result.total = uint32_t(at.size());
    size_t n = 0;
    for (size_t i = request.offset; i < at.size() && n < limit; ++i, ++n) {
        const auto& e = _log->at(at[i]);
        KeptEntry k;
        const uint8_t* peer = _log->peerOf(e.peer);
        if (peer) memcpy(k.peer, peer, 16);
        k.counter = uint32_t(e.counter); k.ts = e.ts;
        k.incoming = (e.flags & 1) ? 1 : 0; k.read = (e.flags & 2) ? 1 : 0;
        memcpy(bytes + n * sizeof(KeptEntry), &k, sizeof(k));
    }
    result.more = request.offset + n < at.size();
    result.length = uint16_t(n * sizeof(KeptEntry));
    result.outcome = Outcome::Committed;
}

// One message gone for good: from the packed store (a small "deleted" record) and from the SD
// archive if it has a copy.
void MessageTransactions::deleteRecord(const Request& request, Result& result) {
    if (!_packed || !_log) { result.error = Error::Unavailable; return; }
    const auto k = logKey(request.key);
    const auto* e = _log->find(k);
    if (!e) { result.error = Error::InvalidRecord; return; }
    const bool unread = (e->flags & 1) && !(e->flags & 2);
    result.flash.attempted = true;
    if (!_log->eraseOne(k)) { result.flash.error = result.error = Error::Write; return; }
    s_keptBytesKnown = false;
    result.flash.committed = true;
    indexRemove(request.key);
    if (_external) {
        auto sd = medium(1);
        result.sd.attempted = true;
        if (sd.isReady()) {
            char filePath[128], backup[128]; path(request.key, 1, filePath); path(request.key, 1, backup, ".bak");
            if (sd.exists(filePath)) sd.remove(filePath);
            if (sd.exists(backup)) sd.remove(backup);
            result.sd.committed = true;
        } else result.sd.error = Error::Unavailable;
    }
    result.countDelta = -1; result.unreadDelta = unread ? -1 : 0;
    result.conversationDelta = peerInLog(request.key.peer) ? 0 : -1;
    result.outcome = Outcome::Committed;
}

void MessageTransactions::erase(const Request& request, Result& result) {
    const uint32_t previous = deletedThrough(request.key.peer);
    if (previous == UINT32_MAX) { result.error = Error::InvalidRecord; return; }
    uint32_t cutoff = std::max(previous, _nextCounter - 1);
    Cursor cursor; beginRecords(cursor, request.key.peer); RecordKey key;
    int32_t records = 0, unread = 0;
    MessageDocument previousDocument; StoredRecordHeader previousHeader;
    while (nextRecord(cursor, key)) {
        cutoff = std::max(cutoff, key.counter);
        if (records < INT32_MAX) ++records;
        const Error error = load(key, previousDocument, previousHeader, &cursor);
        if (error == Error::Allocation || error == Error::Read) { result.error = error; return; }
        if (error == Error::None && previousHeader.incoming && !previousHeader.read && unread < INT32_MAX) ++unread;
    }
    if (cursor.error != Error::None) { result.error = cursor.error; return; }
    uint8_t markerState = 0;
    deletedThrough(request.key.peer, previousDocument, &markerState);
    previousDocument.reset();
    char parent[96], marker[128], backupMarker[128]; directory(request.key.peer, 0, parent);
    snprintf(marker, sizeof(marker), "%s/.deleted", parent);
    snprintf(backupMarker, sizeof(backupMarker), "%s/.deleted.bak", parent);
    MessageDocument document; document.document()["through"] = cutoff;
    JsonSource source(document); auto flash = medium(0);
    if (source.error() != Error::None) { result.error = source.error(); return; }
    result.flash.attempted = true;
    if (markerState & 2) result.flash.error = Error::InvalidRecord;
    else if ((markerState & 1) && (!flash.remove(marker) || !flash.rename(backupMarker, marker)))
        result.flash.error = Error::Rename;
    else result.flash.error = flash.ensureDir(parent) ? flash.write(marker, source) : Error::Write;
    result.flash.committed = result.flash.error == Error::None;
    if (!result.flash.committed) { result.error = result.flash.error; return; }
    result.key.counter = cutoff; result.outcome = Outcome::Committed;
    result.countDelta = -records; result.unreadDelta = -unread; result.conversationDelta = records ? -1 : 0;
    for (unsigned which = 0; which < 2; ++which) {
        auto store = medium(which); if (which == 1 && !_external) continue;
        auto& outcome = which == 0 ? result.flash : result.sd;
        outcome.attempted = true;
        if (!store.isReady()) { outcome.error = Error::Unavailable; continue; }
        directory(request.key.peer, which, parent);
        if (which == 0) {
            if (_packed ? !_log->erasePeer(request.key.peer, cutoff) : !eraseFlashPeer(parent)) {
                outcome.error = Error::Write; indexInvalidate("conversation delete incomplete");
            } else indexDropPeer(request.key.peer);
            continue;
        }
        File dir;
        const Error opened = openDirectory(which, parent, false, dir);
        bool erased = opened == Error::None;
        if (opened != Error::None) outcome.error = opened;
        if (erased && dir) {
            for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
                if (strncmp(entry.name(), ".deleted", 8) == 0) continue;
                char child[128]; snprintf(child, sizeof(child), "%s/%s", parent, entry.name());
                entry.close(); erased = store.remove(child) && erased;
            }
        }
        if (!erased && outcome.error == Error::None) outcome.error = Error::Write;
        if (which == 1) outcome.committed = erased;
    }
}

void MessageTransactions::read(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    capacity = std::min(capacity, size_t(request.readCapacity));
    if (capacity < sizeof(StoredRecordHeader)) { result.error = Error::InvalidRecord; return; }
    MessageDocument document; StoredRecordHeader header;
    result.error = load(request.key, document, header);
    if (result.error != Error::None) return;
    const size_t total = size_t(header.titleLength) + header.contentLength +
                         (request.withFields ? header.fieldsLength : 0);
    if (request.offset > total) { result.error = Error::InvalidRecord; return; }
    memcpy(bytes, &header, sizeof(header));
    const size_t count = std::min(total - request.offset, capacity - sizeof(header));
    size_t offset = request.offset, copied = 0;
    for (const char* field : {"title", "content", "fields"}) {
        if (!request.withFields && !strcmp(field, "fields")) break;
        const auto value = document.document()[field].as<JsonString>();
        if (offset >= value.size()) { offset -= value.size(); continue; }
        const size_t take = std::min(value.size() - offset, count - copied);
        memcpy(bytes + sizeof(header) + copied, value.c_str() + offset, take);
        copied += take; offset = 0;
    }
    result.length = uint16_t(sizeof(header) + copied); result.total = uint32_t(total);
    result.nextOffset = request.offset + uint32_t(copied); result.more = result.nextOffset < total;
    result.revision = header.revision; result.outcome = Outcome::Committed;
}

bool MessageTransactions::retainedCopy(const RecordKey& key, unsigned which, MessageDocument& document) {
    auto store = medium(which); JsonSource source(document);
    if (source.error() != Error::None) return false;
    uint8_t scratch[Budget::IoScratch];
    for (const char* suffix : {"", ".bak"}) {
        char candidate[128]; path(key, which, candidate, suffix); File file = store.open(candidate);
        if (!file || file.size() != source.length()) continue;
        FileSink sink(file, scratch, source.length(), true);
        if (source.emit(sink) && sink.finish()) return true;
    }
    return false;
}

static void conversationPreview(ConversationView& row, const char* content, size_t length) {
    static constexpr char hex[] = "0123456789ABCDEF";
    size_t input = 0, output = 0;
    row.flags &= ~ConversationView::PreviewTruncated;
    while (input < length) {
        const auto* bytes = reinterpret_cast<const uint8_t*>(content) + input;
        bool escape = false;
        const size_t count = handheld::display::codepoint(bytes, length - input, true, escape);
        escape |= bytes[0] < 0x20; // Summary rows always stay on one line.
        const size_t needed = escape ? 4 : count;
        if (output + needed >= sizeof(row.preview)) break;
        if (escape) {
            row.preview[output++] = '\\'; row.preview[output++] = 'x';
            row.preview[output++] = hex[bytes[0] >> 4]; row.preview[output++] = hex[bytes[0] & 15];
        } else { memcpy(row.preview + output, bytes, count); output += count; }
        input += count;
    }
    row.preview[output] = 0; row.previewLength = uint8_t(output);
    if (input < length) row.flags |= ConversationView::PreviewTruncated;
}

Error MessageTransactions::summarize(const uint8_t peer[16], ConversationView& row, ConversationSelector& selector,
    RecentIds* recent, size_t recentCapacity, uint32_t* latestRevision) {
    row = {}; selector = {};
    if (latestRevision) *latestRevision = 0;
    // Boot still reads all records to collect recent-ID hints, then retains
    // this same reducer's bounded result for the first list read. Runtime
    // queries reuse it only until a write, media change or eviction.
    if (!recent) if (const auto* summary = findSummary(peer)) {
        row = summary->row;
        selector.cursor.timestamp = row.timestamp; memcpy(selector.cursor.peer, peer, 16);
        selector.counter = summary->counter; selector.incoming = summary->incoming;
        if (latestRevision) *latestRevision = summary->revision;
        return Error::None;
    }
    if (!recent && indexUsable()) return summaryFromIndex(peer, row, selector, latestRevision);
    memcpy(row.peer, peer, 16); memcpy(selector.cursor.peer, peer, 16);
    Cursor cursor; beginRecords(cursor, peer);
    MessageDocument document; StoredRecordHeader header; RecordKey key;
    uint32_t newestRevision = 0;
    const bool startup = idIndexState().startup;
    std::vector<uint64_t> seenIds; bool seeding = startup;
    while (nextRecord(cursor, key)) {
        const auto error = load(key, document, header, &cursor);
        if (error != Error::None) return error;
        if (startup) indexUpsert(key, header);
        if (startup) {
            if (!header.incoming && (header.status == 1 || header.status == 2)) notePending(key, true);
            if (seeding && header.incoming && header.hasMessageId) {
                try {
                    if (seenIds.size() >= IdIndexMax) { seeding = false; std::vector<uint64_t>().swap(seenIds); }
                    else seenIds.push_back(idEntry(header.messageId, key.counter));
                } catch (const std::bad_alloc&) { seeding = false; std::vector<uint64_t>().swap(seenIds); }
            }
        }
        if (row.totalCount < UINT32_MAX) ++row.totalCount;
        if (!selector.counter || historyLess({selector.counter, bool(selector.incoming)}, {key.counter, key.incoming})) {
            selector.counter = key.counter; selector.incoming = key.incoming;
            if (latestRevision) *latestRevision = header.revision;
            newestRevision = header.revision;
            selector.cursor.timestamp = row.timestamp = header.timestamp;
            row.flags = (row.flags & ~ConversationView::LastIncoming) | (header.incoming ? ConversationView::LastIncoming : 0);
            const auto content = document.document()["content"].as<JsonString>();
            conversationPreview(row, content.c_str(), content.size());
        }
        if (header.incoming && !header.read && row.unreadCount < UINT32_MAX) ++row.unreadCount;
        if (!header.incoming) {
            if (!(row.flags & ConversationView::HasOutgoing) || key.counter >= row.lastOutgoingCounter) {
                row.flags |= ConversationView::HasOutgoing;
                row.lastOutgoingCounter = key.counter; row.outgoingRevision = header.revision;
                row.status = row.durableStatus = header.status;
            }
            if ((header.status == 1 || header.status == 2) && row.pendingCount < UINT16_MAX) ++row.pendingCount;
            if (header.status == 5 && row.failedCount < UINT16_MAX) ++row.failedCount;
        }
        // Retain the existing bounded counter-only boot hint policy exactly.
        if (recent && recentCapacity && header.hasMessageId) {
            const auto oldest = std::min_element(recent->begin(), recent->end(),
                [](const auto& a, const auto& b) { return a.first < b.first; });
            if (recent->size() < recentCapacity || key.counter > oldest->first) {
                char id[65]; encodeHex(header.messageId, 32, id);
                if (recent->size() < recentCapacity) recent->push_back({key.counter, id});
                else *oldest = {key.counter, id};
            }
        }
    }
    if (cursor.error == Error::None) rememberSummary(row, selector, newestRevision);
    if (cursor.error == Error::None && seeding && row.totalCount)
        installIdIndex(peer, std::move(seenIds), true);
    return cursor.error;
}

void MessageTransactions::conversationPage(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    if (!validConversationOrder(request.conversationOrder) || !validConversationDirection(request.conversationDirection) ||
        !std::isfinite(request.timestamp)) { result.error = Error::InvalidRecord; return; }
    capacity = std::min(capacity, size_t(request.readCapacity));
    const size_t limit = std::min(size_t(64), capacity / sizeof(ConversationSelector));
    if (!limit) { result.error = Error::InvalidRecord; return; }
    ConversationCursor boundary; boundary.timestamp = request.timestamp; memcpy(boundary.peer, request.key.peer, 16);
    const bool before = request.conversationDirection == ConversationDirection::Before;
    auto less = [&](const ConversationSelector& a, const ConversationSelector& b) {
        return conversationLess(a.cursor, b.cursor, request.conversationOrder);
    };
    // Select directly in the ticket's owned output buffer, with memcpy loads
    // instead of alignment/object-lifetime assumptions about the byte slab.
    auto at = [&](size_t index) { ConversationSelector value; memcpy(&value, bytes + index * sizeof(value), sizeof(value)); return value; };
    size_t count = 0; char peerHex[33]; Cursor peers;
    while (nextPeer(peers, peerHex)) {
        uint8_t peer[16]; decodeHex(peerHex, 32, peer, 16);
        // Ordering needs only the latest record, not every message body and
        // unread/status aggregate in every off-screen conversation. Enumerate
        // keys on a cache miss, then validate the newest record through the
        // same revision/mirror-aware loader used by details. Cold summaries
        // still validate all records, including earlier corrupt bodies.
        ConversationSelector selector;
        memcpy(selector.cursor.peer, peer, 16);
        RecordKey latest;
        Error error = Error::None;
        // A cached summary supplies the newest key without opening every
        // directory entry. Still validate that record against all copies and
        // tombstones, so a failed read is never certified as a current page.
        if (const auto* summary = findSummary(peer)) {
            memcpy(latest.peer, peer, 16); latest.counter = summary->counter; latest.incoming = summary->incoming;
        } else if (indexUsable()) {
            auto& ix = recordIndex(); const int slot = ix.peerSlot(peer, false);
            memcpy(latest.peer, peer, 16);
            if (slot >= 0) for (const auto& e : ix.entries) {
                const bool incoming = e.flags & RecordIndex::Incoming;
                if (e.peer == slot && (!latest.counter || historyLess({latest.counter, latest.incoming}, {e.counter, incoming}))) {
                    latest.counter = e.counter; latest.incoming = incoming;
                }
            }
        } else {
            Cursor records; beginRecords(records, peer);
            RecordKey key;
            while (nextRecord(records, key)) {
                if (!latest.counter || historyLess({latest.counter, latest.incoming}, {key.counter, key.incoming})) latest = key;
            }
            error = records.error;
        }
        if (error == Error::None && latest.counter) {
            MessageDocument document; StoredRecordHeader header;
            error = load(latest, document, header);
            if (error == Error::None) {
                if (const auto* summary = findSummary(peer))
                    if (summary->revision != header.revision || summary->row.timestamp != header.timestamp)
                        invalidateSummary(peer);
                selector.counter = latest.counter; selector.incoming = latest.incoming;
                selector.cursor.timestamp = header.timestamp;
            }
        }
        if (error != Error::None) invalidateSummary(peer);
        if (error == Error::InvalidRecord) {
            // A permanent corrupt peer remains navigable beside healthy peers.
            // Its unknown visibility cannot be certified as an empty directory.
            selector = {}; memcpy(selector.cursor.peer, peer, 16); selector.error = error;
        } else if (error != Error::None) { result.error = error; result.total = 0; return; }
        else if (!selector.counter) continue;
        if (result.total < UINT32_MAX) ++result.total;
        if (request.hasConversationCursor && !(before ?
            conversationLess(selector.cursor, boundary, request.conversationOrder) :
            conversationLess(boundary, selector.cursor, request.conversationOrder))) continue;
        if (count == limit) {
            result.more = true;
            if (before ? !less(at(0), selector) : !less(selector, at(count - 1))) continue;
            if (before) memmove(bytes, bytes + sizeof(selector), (count - 1) * sizeof(selector));
            --count;
        }
        size_t position = 0;
        while (position < count && less(at(position), selector)) ++position;
        memmove(bytes + (position + 1) * sizeof(selector), bytes + position * sizeof(selector),
                (count - position) * sizeof(selector));
        memcpy(bytes + position * sizeof(selector), &selector, sizeof(selector)); ++count;
    }
    if (peers.error != Error::None) { result.error = peers.error; result.total = 0; return; }
    result.length = uint16_t(count * sizeof(ConversationSelector)); result.outcome = Outcome::Committed;
}

void MessageTransactions::conversation(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    if (!request.key.counter || !std::isfinite(request.timestamp) ||
        std::min(capacity, size_t(request.readCapacity)) < sizeof(ConversationView)) {
        result.error = Error::InvalidRecord; return;
    }
    ConversationView row; ConversationSelector latest;
    uint32_t latestRevision = 0;
    result.error = summarize(request.key.peer, row, latest, nullptr, 0, &latestRevision);
    if (result.error != Error::None) return;
    // The normal selector is still the newest record. Its validated preview
    // and revision are already in the summary; don't open and parse it again.
    if (latest.counter == request.key.counter && bool(latest.incoming) == request.key.incoming) {
        if (row.timestamp != request.timestamp) { result.error = Error::Stale; return; }
        memcpy(bytes, &row, sizeof(row)); result.length = sizeof(row);
        result.revision = latestRevision; result.outcome = Outcome::Committed; return;
    }
    MessageDocument document; StoredRecordHeader anchor;
    result.error = load(request.key, document, anchor);
    if (result.error != Error::None) {
        if (result.error == Error::Read) {
            bool retained = false;
            for (unsigned which = 0; which < 2; ++which) {
                auto store = medium(which);
                for (const char* suffix : {"", ".bak"}) {
                    char candidate[128]; path(request.key, which, candidate, suffix);
                    retained |= store.exists(candidate);
                }
            }
            if (!retained) result.error = Error::Stale;
        }
        return;
    }
    if (anchor.timestamp != request.timestamp) { result.error = Error::Stale; return; }
    row.timestamp = anchor.timestamp;
    row.flags = (row.flags & ~ConversationView::LastIncoming) | (anchor.incoming ? ConversationView::LastIncoming : 0);
    const auto content = document.document()["content"].as<JsonString>();
    conversationPreview(row, content.c_str(), content.size());
    memcpy(bytes, &row, sizeof(row)); result.length = sizeof(row);
    result.revision = anchor.revision; result.outcome = Outcome::Committed;
}

void MessageTransactions::history(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    if (request.historyDirection != HistoryDirection::Before && request.historyDirection != HistoryDirection::After) {
        result.error = Error::InvalidRecord; return;
    }
    const bool before = request.historyDirection == HistoryDirection::Before;
    capacity = std::min(capacity, size_t(request.readCapacity));
    // Fixed page memory, independent of persisted conversation length. The
    // Complete record selectors keep equal-counter incoming/outgoing records
    // distinct, including at a page boundary after legacy migration.
    HistoryEntry entries[48] = {};
    const HistoryEntry boundary{request.key.counter, request.key.incoming};
    const size_t limit = std::min(size_t(48), capacity / sizeof(HistoryEntry));
    if (!limit) { result.error = Error::InvalidRecord; return; }
    Cursor cursor; RecordKey key; size_t count = 0;
    const bool fromIndex = indexUsable();
    std::vector<HistoryEntry> indexed; size_t nextIndexed = 0;
    if (fromIndex) {
        auto& ix = recordIndex(); const int slot = ix.peerSlot(request.key.peer, false);
        try {
            if (slot >= 0) for (const auto& e : ix.entries)
                if (e.peer == slot) indexed.push_back({e.counter, bool(e.flags & RecordIndex::Incoming)});
        } catch (const std::bad_alloc&) { result.error = Error::Allocation; return; }
    } else beginRecords(cursor, request.key.peer);
    while (fromIndex ? nextIndexed < indexed.size() : nextRecord(cursor, key)) {
        if (fromIndex) { key.counter = indexed[nextIndexed].counter; key.incoming = indexed[nextIndexed].incoming; ++nextIndexed; }
        if (result.total < UINT32_MAX) ++result.total;
        const HistoryEntry entry{key.counter, key.incoming};
        if (boundary.counter && !(before ? historyLess(entry, boundary) : historyLess(boundary, entry))) continue;
        if (count == limit) {
            result.more = true;
            // Keep the nearest eligible tuples in either direction, using the
            // same bounded sorted page even if filesystem iteration is unordered.
            if (before ? !historyLess(entries[0], entry) : !historyLess(entry, entries[count - 1])) continue;
            if (before) std::move(entries + 1, entries + count, entries);
            --count;
        }
        const auto at = std::lower_bound(entries, entries + count, entry, historyLess);
        std::move_backward(at, entries + count, entries + count + 1);
        *at = entry; ++count;
    }
    if (cursor.error != Error::None) { result.error = cursor.error; result.total = 0; return; }
    result.length = uint16_t(count * sizeof(HistoryEntry));
    const auto continuation = count ? entries[before ? 0 : count - 1] : HistoryEntry{};
    result.key.counter = continuation.counter;
    result.key.incoming = continuation.incoming;
    if (result.length) memcpy(bytes, entries, result.length);
    result.outcome = Outcome::Committed;
}

void MessageTransactions::pending(const Request& request, uint8_t* bytes, size_t capacity, Result& result) {
    capacity = std::min(capacity, size_t(request.readCapacity));
    if (capacity < sizeof(StoredRecordHeader)) { result.error = Error::InvalidRecord; return; }
    if (request.key.incoming) { result.error = Error::InvalidRecord; return; }
    const auto less = [](const RecordKey& a, const RecordKey& b) {
        return a.counter < b.counter || (a.counter == b.counter && memcmp(a.peer, b.peer, 16) < 0);
    };
    MessageDocument document; StoredRecordHeader selected; bool found = false;
    result.key = {};
    if (idIndexState().pendingValid) {
        const auto& keys = idIndexState().pending;
        auto at = keys.begin();
        if (request.key.counter) at = std::upper_bound(keys.begin(), keys.end(), request.key, pendingLess);
        if (at == keys.end()) { result.outcome = Outcome::Committed; return; }
        const RecordKey key = *at; const bool more = at + 1 != keys.end();
        StoredRecordHeader header; const auto error = load(key, document, header);
        if (error == Error::None && !header.incoming && (header.status == 1 || header.status == 2)) {
            result.key = key; result.more = more;
            memcpy(bytes, &header, sizeof(header)); result.length = sizeof(header);
            result.revision = header.revision; result.outcome = Outcome::Committed;
            return;
        }
        dropPending();   // cache disagrees with the record: fall back to the full scan
        document.normal();
    }
    char afterPeer[33] = {}, peerHex[33]; Error scanError = Error::None;
    while (nextPeer(afterPeer, peerHex, scanError)) {
        memcpy(afterPeer, peerHex, 33); uint8_t peer[16]; decodeHex(peerHex, 32, peer, 16);
        Cursor cursor; beginRecords(cursor, peer, &document); RecordKey key;
        while (nextRecord(cursor, key)) {
            if (key.incoming || (request.key.counter && !less(request.key, key))) continue;
            StoredRecordHeader header; const auto error = load(key, document, header, &cursor);
            if (error != Error::None) { result.error = error; return; }
            if (header.status != 1 && header.status != 2) continue;
            if (found) result.more = true;
            if (found && !less(key, result.key)) continue;
            found = true; selected = header; result.key = key;
        }
        if (cursor.error != Error::None) { result.error = cursor.error; return; }
    }
    if (scanError != Error::None) { result.error = scanError; return; }
    if (found) {
        memcpy(bytes, &selected, sizeof(selected)); result.length = sizeof(selected);
        result.revision = selected.revision;
    }
    result.outcome = Outcome::Committed;
}

// ---- flash space upkeep -----------------------------------------------------------------
// Nothing else bounds flash history on this board, so a full LittleFS would fail every later
// write (messages, announce order, contacts, ratchets). Runs on the storage executor inside
// a create, under the same lease.
namespace {
std::mutex& knownMutex() { static std::mutex m; return m; }
std::vector<std::array<uint8_t, 16>>& knownList() { static std::vector<std::array<uint8_t, 16>> v; return v; }
}

// ---- The packed message store (MsgLog.h) under the flash medium ---------------------------------
namespace {
constexpr uint8_t kLogIncoming = 1, kLogRead = 2, kLogKeep = 4, kLogHasId = 8;

// The JSON document of a record, as createRecord() and recordHeader() know it.
bool fillDocument(JsonDocument& d, const msglog::Head& h, const uint8_t* title, const uint8_t* content, const uint8_t* fields) {
    char hex[65];
    encodeHex(h.key.incoming ? h.key.peer : h.self, 16, hex);
    d["src"] = JsonString(hex, size_t(32), false);
    encodeHex(h.key.incoming ? h.self : h.key.peer, 16, hex);
    d["dst"] = JsonString(hex, size_t(32), false);
    d["ts"] = h.ts;
    d["title"] = JsonString(reinterpret_cast<const char*>(title), size_t(h.titleLen), false);
    d["content"] = JsonString(reinterpret_cast<const char*>(content), size_t(h.contentLen), false);
    if (h.fieldsLen) d["fields"] = JsonString(reinterpret_cast<const char*>(fields), size_t(h.fieldsLen), false);
    d["incoming"] = h.key.incoming;
    d["read"] = h.read;
    d["status"] = h.status;
    d["store_revision"] = h.revision;
    if (h.keep) d["keep"] = true;
    if (h.hasId) {
        encodeHex(h.msgid, 32, hex);
        d["msgid"] = JsonString(hex, size_t(64), false);
    }
    return !d.overflowed();
}
}  // namespace

msglog::FlashSegFs* MessageTransactions::_segFs = nullptr;
msglog::Store* MessageTransactions::_log = nullptr;
bool MessageTransactions::_packed = false;

bool MessageTransactions::peerInLog(const uint8_t peer[16]) const {
    const int slot = _log ? _log->peerIndex(peer) : -1;
    if (slot < 0) return false;
    for (size_t i = 0; i < _log->count(); ++i) if (_log->at(i).peer == slot) return true;
    return false;
}

// RS_PACKED_MSGS: the packed store is used. On in the simulator; on a radio only from the build
// that has passed the storage and power-cut tests with it (until then the radio keeps its
// one-file-per-message store exactly as before).
#if !defined(RS_PACKED_MSGS)
#if defined(SIMULATOR)
#define RS_PACKED_MSGS 1
#else
#define RS_PACKED_MSGS 0
#endif
#endif

bool MessageTransactions::packedBegin() {
    if (!RS_PACKED_MSGS) return true;
    if (!_segFs) _segFs = new (std::nothrow) msglog::FlashSegFs(*_flash);
    if (_segFs && !_log) _log = new (std::nothrow) msglog::Store(*_segFs);
    if (!_segFs || !_log) return false;
    const uint32_t started = millis();
    if (!_log->open()) { Serial.printf("[MSGSTORE] the packed store could not be read%c", 10); return false; }
    const auto& st = _log->stats();
    Serial.printf("[MSGSTORE] packed store: %u messages, %lu bytes in %lu files, read in %lu ms%s%c", (unsigned)_log->count(),
                  (unsigned long)st.bytes, (unsigned long)st.segments, (unsigned long)(millis() - started),
                  st.tornBytes ? " (an unfinished end was cut off)" : "", 10);
    if (_log->lost().any) {                       // the journal: a message lost in a power cut / reset
        auto& ps = packedStats(); const auto& l = _log->lost();
        ps.lost = true; ps.lostKnown = l.known; ps.lostIncoming = l.key.incoming;
        memcpy(ps.lostPeer, l.key.peer, 16); ps.lostCounter = uint32_t(l.key.counter);
        Serial.printf("[MSGSTORE] a message was lost when the power went (%s, #%lu)%c", l.known ? "known" : "unknown",
                      (unsigned long)l.key.counter, 10);
        _log->lostReported();                     // the app shows it this session (packedStats)
    }
    _packed = false;                              // the old files are read the old way while they are moved
    convertLegacy();
    _packed = true;
    return true;
}

// A record as the caller's document has it, into the log.
bool MessageTransactions::packedPut(const RecordKey& key, MessageDocument& document, const StoredRecordHeader& header, bool journal) {
    JsonDocument& doc = document.document();    // (not a copy: a copy would have to fit the same small arena again)
    msglog::Head h;
    h.key = logKey(key);
    memcpy(h.self, key.incoming ? header.destination : header.source, 16);
    h.ts = header.timestamp;
    h.status = header.status;
    h.read = header.read;
    h.keep = doc["keep"] | false;
    h.hasId = header.hasMessageId;
    if (h.hasId) memcpy(h.msgid, header.messageId, 32);
    h.revision = header.revision ? header.revision : 1;
    const auto title = doc["title"].as<JsonString>(), content = doc["content"].as<JsonString>(), fields = doc["fields"].as<JsonString>();
    h.titleLen = uint32_t(title.size()); h.contentLen = uint32_t(content.size()); h.fieldsLen = uint32_t(fields.size());
    return _log->put(h, reinterpret_cast<const uint8_t*>(title.c_str()), reinterpret_cast<const uint8_t*>(content.c_str()),
                     reinterpret_cast<const uint8_t*>(fields.c_str()), journal);
}

// Messages of older firmware, one JSON file each: into the log, then the files go. Peer by peer,
// so a power cut in between costs nothing: what is in the log already is not put again, and
// the files of a peer are removed only after all of them are in it.
bool MessageTransactions::convertLegacy() {
    auto& ps = packedStats();
    std::vector<std::string> peers;
    {
        FlashStore::NameScan root; char name[64]; bool isDir = false; int failure = 0;
        if (_flash->openNames(PATH_MESSAGES, root) != 0) return true;
        uint8_t peer[16];
        try {
            while (_flash->nextName(root, name, sizeof(name), isDir, failure))
                if (isDir && decodeHex(name, strnlen(name, 33), peer, 16)) peers.emplace_back(name);
        } catch (const std::bad_alloc&) { return false; }
    }
    const uint32_t started = millis();
    MessageDocument document;
    for (const auto& hex : peers) {
        uint8_t peer[16]; decodeHex(hex.c_str(), 32, peer, 16);
        Cursor cursor; beginRecords(cursor, peer, &document); RecordKey key;
        if (cursor.error != Error::None) { ps.moveStopped = true; continue; }
        bool all = true; uint32_t here = 0;
        while (nextFlashRecord(cursor, key)) {
            StoredRecordHeader header;
            const Error error = load(key, document, header, &cursor);
            if (error == Error::Allocation || error == Error::Read) { all = false; break; }
            if (error != Error::None) { ++ps.skipped; continue; }       // not a readable record: it goes with the folder
            if (!_log->find(logKey(key)) && !packedPut(key, document, header, false)) { all = false; break; }
            ++ps.moved; ++here;
            if ((ps.moved & 31) == 0) {
                Serial.printf("[MSGSTORE] moving messages into the packed store: %lu%c", (unsigned long)ps.moved, 10);
                yield();
            }
        }
        if (cursor.error != Error::None) all = false;
        cursor = {};                              // (its folder scans closed before the folder is emptied)
        if (!all) { ps.moveStopped = true; break; }
        char parent[96]; directory(peer, 0, parent);
        if (!eraseFlashPeer(parent)) { ps.moveStopped = true; break; }
        // An emptied folder with no ".deleted" marker goes too (each holds 8 KB).
        _flash->removeDir(parent);
    }
    if (_flash->exists(IndexPath)) _flash->remove(IndexPath);
    if (_flash->exists(IndexTemp)) _flash->remove(IndexTemp);
    ps.moveMs = millis() - started;
    if (ps.moved || ps.skipped || ps.moveStopped)
        Serial.printf("[MSGSTORE] %lu messages moved into the packed store in %lu ms, %lu unreadable files left behind%s%c",
                      (unsigned long)ps.moved, (unsigned long)ps.moveMs, (unsigned long)ps.skipped,
                      ps.moveStopped ? "; NOT FINISHED, the rest follows at the next start" : "", 10);
    return !ps.moveStopped;
}

Error MessageTransactions::packedInspect(const RecordKey& key, MessageDocument& document, StoredRecordHeader& header,
                                         bool* parsed, bool* missing) {
    const msglog::Key k = logKey(key);
    msglog::Head h;
    if (!_log->find(k)) { if (missing) *missing = true; return Error::Read; }
    if (!_log->get(k, &h, nullptr, 0, nullptr, 0, nullptr, 0)) return Error::InvalidRecord;
    const size_t total = size_t(h.titleLen) + h.contentLen + h.fieldsLen;
    uint8_t* body = static_cast<uint8_t*>(malloc(total ? total : 1));
    if (!body) return Error::Allocation;
    uint8_t* title = body; uint8_t* content = body + h.titleLen; uint8_t* fields = content + h.contentLen;
    Error error = Error::None;
    if (!_log->get(k, &h, title, h.titleLen, content, h.contentLen, fields, h.fieldsLen)) error = Error::InvalidRecord;
    if (error == Error::None) {
        if (parsed) *parsed = true;
        document.normal();
        if (!fillDocument(document.document(), h, title, content, fields)) {
            error = document.exceptional();       // too large for the normal arena
            if (error == Error::None && !fillDocument(document.document(), h, title, content, fields)) error = Error::InvalidRecord;
        }
    }
    free(body);
    if (error != Error::None) return error;
    header = {};
    if (!recordHeader(document.document(), header) || header.incoming != key.incoming) return Error::InvalidRecord;
    header.counter = key.counter;
    return Error::None;
}

Error MessageTransactions::packedCommit(const RecordKey& key, MessageDocument& document, bool creating) {
    StoredRecordHeader header;
    if (!recordHeader(document.document(), header)) return Error::InvalidRecord;
    const msglog::Key k = logKey(key);
    const msglog::Entry* e = _log->find(k);
    if (creating) return e ? Error::Stale : packedPut(key, document, header, true) ? Error::None : Error::Write;
    if (!e) return Error::InvalidRecord;
    const bool keep = document.document()["keep"] | false;
    const uint8_t status = uint8_t(e->flags >> 5);
    const bool read = (e->flags & kLogRead) != 0, kept = (e->flags & kLogKeep) != 0;
    if (status == header.status && read == header.read && kept == keep && e->revision == header.revision) return Error::None;
    // After the first write only status, read, keep and the revision ever change: a small record.
    return _log->update(k, header.status, header.read, keep, header.revision) ? Error::None : Error::Write;
}

// The record index straight from the log's own list: nothing is read from the flash for it,
// except the full message ids of the newest incoming messages (the protocol's duplicate guard).
bool MessageTransactions::indexFromLog() {
    auto& ix = recordIndex();
    ix.clear();
    if (!_log) return false;
    try {
        std::vector<std::pair<uint32_t, size_t>> withId;
        for (size_t i = 0; i < _log->count(); ++i) {
            const auto& e = _log->at(i);
            const uint8_t* peer = _log->peerOf(e.peer);
            if (!peer || e.counter > UINT32_MAX) continue;
            const int slot = ix.peerSlot(peer, true);
            if (slot < 0) return false;
            const bool incoming = (e.flags & kLogIncoming) != 0;
            ix.entries.push_back(RecordIndex::Entry{double(e.ts), uint32_t(e.counter), e.revision, e.idPrefix, uint16_t(slot),
                uint8_t(e.flags >> 5), uint8_t((incoming ? RecordIndex::Incoming : 0) | ((e.flags & kLogRead) ? RecordIndex::Read : 0) |
                                               ((e.flags & kLogHasId) ? RecordIndex::HasId : 0))});
            if (incoming && (e.flags & kLogHasId)) withId.push_back({uint32_t(e.counter), i});
        }
        std::sort(withId.begin(), withId.end(), [](const auto& a, const auto& b) { return a.first > b.first; });
        if (withId.size() > IndexRecentCap) withId.resize(IndexRecentCap);
        for (const auto& w : withId) {
            const auto& e = _log->at(w.second);
            msglog::Key k; memcpy(k.peer, _log->peerOf(e.peer), 16); k.counter = e.counter; k.incoming = true;
            msglog::Head h;
            if (!_log->get(k, &h, nullptr, 0, nullptr, 0, nullptr, 0) || !h.hasId) continue;
            RecordIndex::Id id; memcpy(id.data(), h.msgid, 32);
            ix.recent.push_back({w.first, id});
        }
    } catch (const std::bad_alloc&) { ix.clear(); return false; }
    ix.onDisk = false; ix.dirty = false;
    return true;
}

// Room in the packed store: over its budget the oldest log file goes, after what must stay in
// it was written again at the end. The rules are the old ones:
//   * messages of strangers (not a saved contact or group member, and never written to) go
//     first, all of them, so a flood from made-up senders pushes out only strangers;
//   * of a known conversation the newest KeepPerConversation stay;
//   * an outgoing message stays until it is finished (outgoingRemovable);
//   * a message marked "keep" stays;
//   * with the SD archive on, a message leaves the flash only when the card holds it.
namespace {
struct RoomRule {
    MessageTransactions* self;
    msglog::Store* log;
    std::vector<uint8_t> known;                   // per log peer
    std::vector<uint32_t> keepFrom;               // per log peer: counters from here on are its newest
    bool strangersOnly = false, mirrored = false;
    int32_t* unreadDelta = nullptr;
    uint32_t dropped = 0;
};
}

static bool outgoingRemovable(const StoredRecordHeader& header);

bool MessageTransactions::makeRoomPacked(int32_t& unreadDelta) {
    auto& stats = spaceStats();
    uint64_t budget = stats.packedBudget ? stats.packedBudget : PackedBudget;
    const uint64_t used = _log->bytes();
    // The flash itself must not fill (maps, settings, identity live there too): read its use now
    // and then (it walks the file system; with the log there are few files) and keep the log
    // inside what is left below SpaceRefusePct.
    static uint64_t realTotal = 0;
    if (!realTotal) realTotal = _flash->totalBytes();
    if (realTotal) {
        if (!stats.flashUsedAt || !stats.checkEvery || ++stats.sinceFlash >= 64) {
            stats.flashUsedAt = _flash->usedBytes(); stats.sinceFlash = 0; stats.checkEvery = 1;
        }
        const uint64_t refuse = realTotal * SpaceRefusePct / 100;
        const uint64_t others = stats.flashUsedAt > used ? stats.flashUsedAt - used : 0;
        const uint64_t room = refuse > others ? refuse - others : 0;
        if (room < budget) budget = room;
    }
    _log->setSegTarget(size_t(budget / 16));    // room is made a log file at a time: 16 of them to the budget
    stats.usedEst = used;
    stats.usedPct = uint8_t(std::min<uint64_t>(100, used * 100 / budget));
    stats.full = false;
    if (used <= budget) return true;
    RoomRule rule;
    rule.self = this; rule.log = _log; rule.unreadDelta = &unreadDelta;
    rule.mirrored = _external && _sd && _sd->isReady();
    bool strangers = false;
    try {
        const size_t peers = _log->peerCount();
        rule.known.assign(peers, 0); rule.keepFrom.assign(peers, 0);
        {
            std::lock_guard<std::mutex> lock(knownMutex());
            for (size_t p = 0; p < peers; ++p) {
                std::array<uint8_t, 16> hash; memcpy(hash.data(), _log->peerOf(uint16_t(p)), 16);
                rule.known[p] = std::binary_search(knownList().begin(), knownList().end(), hash);
            }
        }
        std::vector<std::vector<uint32_t>> counters(peers);
        for (size_t i = 0; i < _log->count(); ++i) {
            const auto& e = _log->at(i);
            if (e.peer >= peers) continue;
            if (!(e.flags & kLogIncoming)) rule.known[e.peer] = 1;        // the owner wrote to them
            counters[e.peer].push_back(uint32_t(e.counter));
        }
        for (size_t p = 0; p < peers; ++p) {
            auto& c = counters[p];
            if (c.empty()) continue;
            if (!rule.known[p]) { strangers = true; continue; }
            if (c.size() > KeepPerConversation) {
                std::nth_element(c.begin(), c.end() - KeepPerConversation, c.end());
                rule.keepFrom[p] = c[c.size() - KeepPerConversation];
            }
        }
    } catch (const std::bad_alloc&) {
        Serial.printf("[MSGSTORE] flash space: no memory to list messages%c", 10);
        return used <= budget + budget / 8;
    }
    const auto mustStay = [](void* ctx, const msglog::Entry& e) -> bool {
        auto& r = *static_cast<RoomRule*>(ctx);
        if (e.peer >= r.known.size() || !r.known[e.peer]) return false;   // a stranger's: goes
        if (r.strangersOnly) return true;
        const bool incoming = (e.flags & kLogIncoming) != 0;
        if (e.counter >= r.keepFrom[e.peer]) return true;
        if (!incoming) {
            StoredRecordHeader h; h.status = uint8_t(e.flags >> 5); h.timestamp = double(e.ts);
            if (!outgoingRemovable(h)) return true;
        }
        if (r.mirrored) {                         // only when the card holds it
            RecordKey key; memcpy(key.peer, r.log->peerOf(e.peer), 16); key.counter = uint32_t(e.counter); key.incoming = incoming;
            MessageDocument document; StoredRecordHeader header;
            if (r.self->load(key, document, header) != Error::None || !r.self->retainedCopy(key, 1, document)) return true;
        }
        return false;
    };
    const auto dropped = [](void* ctx, const msglog::Entry& e) {
        auto& r = *static_cast<RoomRule*>(ctx);
        const uint8_t* peer = r.log->peerOf(e.peer);
        if (!peer) return;
        RecordKey key; memcpy(key.peer, peer, 16); key.counter = uint32_t(e.counter); key.incoming = (e.flags & kLogIncoming) != 0;
        r.self->indexRemove(key);
        ++spaceStats().removed; ++r.dropped;
#if defined(SIMULATOR)
        Serial.printf("[EVICT] #%lu %s status %u%s%c", (unsigned long)key.counter, key.incoming ? "in" : "out",
                      (unsigned)(e.flags >> 5), e.peer < r.known.size() && r.known[e.peer] ? "" : " stranger", 10);
#endif
        if (!r.mirrored && key.incoming && !(e.flags & kLogRead) && *r.unreadDelta > INT32_MIN) --*r.unreadDelta;
        r.self->invalidateSummary(key.peer);
        r.self->dropIdIndex(key.peer);
    };
    const uint32_t started = millis();
    const uint32_t goal = uint32_t(budget - budget / 8);
    if (strangers) { rule.strangersOnly = true; _log->makeRoom(goal, mustStay, &rule, dropped); }
    if (_log->bytes() > goal) { rule.strangersOnly = false; _log->makeRoom(goal, mustStay, &rule, dropped); }
    if (rule.dropped) ++_mutationEpoch;
    ++stats.passes;
    stats.usedEst = _log->bytes();
    stats.usedPct = uint8_t(std::min<uint64_t>(100, stats.usedEst * 100 / budget));
    Serial.printf("[MSGSTORE] flash space: removed %lu oldest messages in %lu ms, now about %u%% used%c",
                  (unsigned long)rule.dropped, (unsigned long)(millis() - started), (unsigned)stats.usedPct, 10);
    // Everything left must stay and it is well over the budget: no room for another.
    stats.full = stats.usedEst > budget + budget / 4;
    if (rule.dropped) stats.flashUsedAt = 0;      // read the flash again at the next create
    if (stats.full) Serial.printf("[MSGSTORE] flash full (%u%%): new message refused%c", (unsigned)stats.usedPct, 10);
    return !stats.full;
}

bool MessageTransactions::makeRoom(int32_t& unreadDelta, bool newConversation) {
    auto& stats = spaceStats();
    if (!_flash || !_flash->isReady()) return true;
    if (_packed) return makeRoomPacked(unreadDelta);
    // The partition size never changes, and asking for it walks the file system like the
    // usage does (the driver returns both from one call): ask once.
    static uint64_t realTotal = 0;
    if (!realTotal) realTotal = _flash->totalBytes();
    const uint64_t total = stats.effectiveTotal(realTotal);
    if (!total) return true;
    const uint64_t high = total * SpaceHighPct / 100;
    // Reading the usage walks the whole file system (~12 s with a few thousand records) on
    // the storage task, and every save, history read and card read waits for it. So it is
    // read rarely and counted in between: + SpaceCreateCost per create, - what a removal
    // pass freed. The next reading comes before the creates since this one could have
    // reached SpaceRefusePct at their worst cost (8 KB: record + a new shard folder; 32 KB
    // for a new conversation), so a count that runs low cannot fill the flash. checkEvery
    // 0 = read now (first create, bench commands).
    const uint64_t refuse = total * SpaceRefusePct / 100;
    stats.budget -= newConversation ? 32768 : 8192;
    if (!stats.checkEvery || stats.budget <= 0 || ++stats.sinceCheck >= 256) {
        stats.sinceCheck = 0; stats.checkEvery = 1;
        stats.usedEst = _flash->usedBytes();
        stats.budget = stats.usedEst < refuse ? int64_t(refuse - stats.usedEst) : 0;
    } else {
        stats.usedEst += SpaceCreateCost;
        // Never refuse a message on a count alone: read the usage before calling it full.
        if (!stats.full && stats.usedEst * 100 / total >= SpaceRefusePct) stats.usedEst = _flash->usedBytes();
    }
    // From SpaceHighPct the oldest messages go, SpaceEvictBatch at a time: one pass over
    // ~100 messages took 90-105 s, and opening a conversation meanwhile froze the unit for
    // as long as it had left (29 s seen). After a pass that found nothing to remove, the
    // next one waits 16 creates.
    if (stats.usedEst >= high && stats.holdOff) --stats.holdOff;
    else if (stats.usedEst >= high) {
        const uint64_t goal = total * SpaceLowPct / 100;
        // Halfway from SpaceHighPct to refusing, there is no time for small steps.
        const bool urgent = stats.usedEst >= (high + refuse) / 2;
        const uint64_t want = std::min<uint64_t>(stats.usedEst > goal ? stats.usedEst - goal : 0,
                                                 urgent ? UINT64_MAX : uint64_t(SpaceEvictBatch) * SpaceCreateCost);
        const uint32_t started = millis(), before = stats.removed;
        const uint64_t freed = evictOldest(want, unreadDelta);
        stats.usedEst -= std::min<uint64_t>(freed, stats.usedEst);
        if (!freed) stats.holdOff = 16;
        ++stats.passes;
        Serial.printf("[MSGSTORE] flash space: removed %lu oldest messages in %lu ms, now about %u%% used%c",
                      (unsigned long)(stats.removed - before), (unsigned long)(millis() - started),
                      (unsigned)std::min<uint64_t>(100, stats.usedEst * 100 / total), 10);
    }
    stats.usedPct = uint8_t(std::min<uint64_t>(100, stats.usedEst * 100 / total));
    stats.full = stats.usedPct >= SpaceRefusePct;
    if (stats.full) {
        stats.budget = 4 * 8192;                  // refused creates: read again soon (space may be freed)
        Serial.printf("[MSGSTORE] flash full (%u%%): new message refused%c", (unsigned)stats.usedPct, 10);
    }
    return !stats.full;
}

// An outgoing record that may go to make room: delivered (4), failed (5), unconfirmed (6: the
// engine gave up waiting for a proof and settled it), or sent (3) more than an hour ago. The
// engine only resends queued / sending records (1, 2; also after a restart); a sent record is
// settled within minutes (proof waits and a 2-minute grace). Without the hour rule a unit whose
// peers stopped answering (a soak test, a lost contact) filled its flash with sent records that
// could never go, refused every new message and spent each save on a pass that freed nothing.
static bool outgoingRemovable(const StoredRecordHeader& header) {
    if (header.status == 4 || header.status == 5 || header.status == 6) return true;
    if (header.status != 3) return false;
    const time_t now = time(nullptr);
    return now > 1600000000 && header.timestamp > 0 && double(now) - header.timestamp > 3600.0;
}

void MessageTransactions::setKnownPeers(const uint8_t* hashes, size_t count) {
    std::vector<std::array<uint8_t, 16>> next;
    try { next.resize(count); } catch (const std::bad_alloc&) { return; }    // the old list stays
    for (size_t i = 0; i < count; ++i) memcpy(next[i].data(), hashes + 16 * i, 16);
    std::sort(next.begin(), next.end());
    std::lock_guard<std::mutex> lock(knownMutex());
    knownList().swap(next);
}

uint64_t MessageTransactions::evictOldest(uint64_t bytes, int32_t& unreadDelta) {
    if (!bytes) return 0;
    struct Victim { uint32_t counter; uint16_t peer; bool incoming; bool known; };
    std::vector<std::array<uint8_t, 16>> peers;
    std::vector<uint8_t> known;                 // per peer
    const auto isKnown = [](const std::array<uint8_t, 16>& peer) {
        std::lock_guard<std::mutex> lock(knownMutex());
        return std::binary_search(knownList().begin(), knownList().end(), peer);
    };
    std::vector<Victim> victims;
    // The record index already holds every record's name: no listing of the folders (that
    // listing took ~15 s of a pass with ~2,300 records). Without a usable index: list them.
    bool listed = false;
    if (indexUsable()) {
        try {
            const auto& ix = recordIndex();
            peers = ix.peers;
            victims.reserve(ix.entries.size());
            known.resize(peers.size());
            for (size_t i = 0; i < peers.size(); ++i) known[i] = isKnown(peers[i]);
            for (const auto& e : ix.entries)
                if (e.peer < peers.size()) {
                    const bool in = bool(e.flags & RecordIndex::Incoming);
                    victims.push_back({e.counter, e.peer, in, false});
                    if (!in) known[e.peer] = 1;                       // the owner wrote to them
                }
            for (auto& v : victims) v.known = known[v.peer];
            // Per conversation the newest KeepPerConversation stay: sort by conversation, newest first.
            std::sort(victims.begin(), victims.end(), [](const Victim& x, const Victim& y) {
                return x.peer != y.peer ? x.peer < y.peer : x.counter > y.counter; });
            size_t out = 0, run = 0;
            for (size_t i = 0; i < victims.size(); ++i) {
                run = i && victims[i].peer == victims[i - 1].peer ? run + 1 : 0;
                if (run >= KeepPerConversation || !victims[i].known) victims[out++] = victims[i];
            }
            victims.resize(out);
            listed = true;
        } catch (const std::bad_alloc&) { peers.clear(); victims.clear(); }
    }
    if (!listed) try {
        FlashStore::NameScan root; char name[64]; bool isDir = false; int failure = 0;
        if (_flash->openNames(PATH_MESSAGES, root) != 0) return 0;
        while (_flash->nextName(root, name, sizeof(name), isDir, failure)) {
            std::array<uint8_t, 16> peer;
            if (isDir && peers.size() < UINT16_MAX && decodeHex(name, strnlen(name, 33), peer.data(), 16))
                peers.push_back(peer);
        }
        std::vector<Victim> mine;
        for (size_t index = 0; index < peers.size(); ++index) {
            char peerDir[96]; directory(peers[index].data(), 0, peerDir);
            mine.clear();
            FlashStore::NameScan shards;
            if (_flash->openNames(peerDir, shards) != 0) continue;
            while (_flash->nextName(shards, name, sizeof(name), isDir, failure)) {
                if (!isDir || !shardName(name)) continue;
                char shardDir[128]; snprintf(shardDir, sizeof(shardDir), "%s/%s", peerDir, name);
                FlashStore::NameScan files; char file[64]; bool fileIsDir = false; int fileFailure = 0;
                if (_flash->openNames(shardDir, files) != 0) continue;
                while (_flash->nextName(files, file, sizeof(file), fileIsDir, fileFailure)) {
                    uint32_t counter = 0; bool incoming = false;
                    if (fileIsDir || strnlen(file, 25) != 20 || !filename(file, counter, incoming)) continue;
                    mine.push_back({counter, uint16_t(index), incoming, false});
                }
            }
            bool friendly = isKnown(peers[index]);
            for (const auto& v : mine) friendly = friendly || !v.incoming;
            for (auto& v : mine) v.known = friendly;
            if (!friendly) { victims.insert(victims.end(), mine.begin(), mine.end()); continue; }
            if (mine.size() <= KeepPerConversation) continue;
            std::sort(mine.begin(), mine.end(), [](const Victim& a, const Victim& b) { return a.counter < b.counter; });
            victims.insert(victims.end(), mine.begin(), mine.end() - KeepPerConversation);
        }
    } catch (const std::bad_alloc&) {
        Serial.printf("[MSGSTORE] flash space: no memory to list messages%c", 10);
        return 0;
    }
    std::sort(victims.begin(), victims.end(), [](const Victim& a, const Victim& b) {
        return a.known != b.known ? !a.known : a.counter < b.counter; });
    const bool mirrored = _external && _sd && _sd->isReady();
    auto store = medium(0);
    MessageDocument document;
    uint64_t freed = 0;
    for (const auto& victim : victims) {
        if (freed >= bytes) break;
        RecordKey key; memcpy(key.peer, peers[victim.peer].data(), 16);
        key.counter = victim.counter; key.incoming = victim.incoming;
        StoredRecordHeader header;
        if (load(key, document, header) != Error::None) continue;
        // Outgoing: only finished records (outgoingRemovable). A "sent" record (3) younger than
        // an hour may still be retried by the engine, which needs its body.
        if (!header.incoming && !outgoingRemovable(header)) continue;
        // With the SD archive on, flash is a cache: drop a copy only when the card holds it.
        if (mirrored && !retainedCopy(key, 1, document)) continue;
        char primary[128], backup[128]; path(key, 0, primary); path(key, 0, backup, ".bak");
        const bool hadBackup = store.exists(backup);
        if ((store.exists(primary) && !store.remove(primary)) || (hadBackup && !store.remove(backup))) {
            indexInvalidate("old message removal failed"); continue;
        }
        indexRemove(key);
        char shard[128]; recordDirectory(key, 0, shard); _flash->removeDir(shard);   // only if empty
        // A stranger's folder goes with the last message (each empty one would hold 8 KB).
        if (!victim.known) { char peerDir[96]; directory(key.peer, 0, peerDir); _flash->removeDir(peerDir); }
        freed += 4096u * (hadBackup ? 2u : 1u);
        ++spaceStats().removed;
#if defined(SIMULATOR)
        Serial.printf("[EVICT] #%lu %s status %u%s%c", (unsigned long)key.counter, header.incoming ? "in" : "out",
                      (unsigned)header.status, victim.known ? "" : " stranger", 10);
#endif
        if (!mirrored && header.incoming && !header.read && unreadDelta > INT32_MIN) --unreadDelta;
        invalidateSummary(key.peer);
        dropIdIndex(key.peer);
    }
    if (freed) ++_mutationEpoch;
    return freed;
}

void MessageTransactions::trim(const Request& request, Result& result) {
    if (_packed && !_external) { result.outcome = Outcome::Committed; return; }   // the log needs no tidying
    indexInvalidate("trim");
    if (deletedThrough(request.key.peer) == UINT32_MAX) { result.error = Error::Stale; return; }
    MessageDocument document;
    // Recover only known atomic artifacts. A valid backup newer than its
    // primary, or the only valid copy, must remain available to load().
    std::vector<std::string> folders;
    for (unsigned which = 0; which < 2; ++which) {
      auto store = medium(which); char peerDir[96]; directory(request.key.peer, which, peerDir);
      folders.clear();
      if (which == 1) folders.emplace_back(peerDir);
      else if (_flash && _flash->isReady()) {
        FlashStore::NameScan scan; char name[64]; bool isDir = false; int failure = 0;
        if (_flash->openNames(peerDir, scan) == 0)
            while (_flash->nextName(scan, name, sizeof(name), isDir, failure))
                if (isDir && shardName(name)) folders.push_back(std::string(peerDir) + "/" + name);
      }
      for (const auto& folder : folders) {
        const char* parent = folder.c_str();
        File dir = store.open(parent);
        if (!dir || !dir.isDirectory()) continue;
        for (File entry = dir.openNextFile(); entry; entry = dir.openNextFile()) {
            if (entry.isDirectory()) continue;
            const char* name = entry.name(); const size_t length = strnlen(name, 25);
            uint32_t counter = 0; bool incoming = false;
            if (length == 24 && memcmp(name + 20, ".tmp", 4) == 0) {
                char canonical[21]; memcpy(canonical, name, 20); canonical[20] = 0;
                if (filename(canonical, counter, incoming)) {
                    char artifact[128]; snprintf(artifact, sizeof(artifact), "%s/%s", parent, name);
                    entry.close(); store.remove(artifact);
                }
                continue;
            }
            if (length != 24 || !filename(name, counter, incoming)) continue;
            RecordKey key; memcpy(key.peer, request.key.peer, 16); key.counter = counter; key.incoming = incoming;
            char primary[128], backup[128]; path(key, which, primary); path(key, which, backup, ".bak");
            entry.close();
            if (!store.exists(primary)) { store.rename(backup, primary); continue; }
            StoredRecordHeader primaryHeader, backupHeader;
            if (inspect(key, which, "", document, primaryHeader) == Error::None &&
                inspect(key, which, ".bak", document, backupHeader) == Error::None &&
                primaryHeader.revision >= backupHeader.revision) store.remove(backup);
        }
      }
    }
    // Space is bounded while persistent history is not. Each pass selects at
    // most eight oldest removable keys; queued/sending/unconfirmed bodies stay
    // pinned. A flash cache eviction requires an exact verified SD mirror.
    for (int target = 1; target >= 0; --target) {
        auto store = medium(unsigned(target));
        if (!store.isReady()) continue;
        const size_t limit = target == 0 && _external && _sd && _sd->isReady() ?
            FLASH_MSG_CACHE_LIMIT : RSDECK_MAX_MESSAGES_PER_CONV;
        HistoryEntry after;
        for (;;) {
            RecordKey oldest[8]; size_t selected = 0, count = 0;
            Cursor cursor; beginRecords(cursor, request.key.peer, &document); RecordKey key;
            while (nextRecord(cursor, key)) {
                char primary[128], backup[128]; path(key, unsigned(target), primary); path(key, unsigned(target), backup, ".bak");
                if (!store.exists(primary) && !store.exists(backup)) continue;
                ++count;
                const HistoryEntry entry{key.counter, key.incoming};
                if (after.counter && !historyLess(after, entry)) continue;
                StoredRecordHeader header; const auto error = load(key, document, header);
                if (error != Error::None) { result.error = error; continue; }
                if (!header.incoming && !outgoingRemovable(header)) continue;
                size_t at = 0;
                while (at < selected && historyLess({oldest[at].counter, oldest[at].incoming}, entry)) ++at;
                if (at == 8) continue;
                if (selected < 8) ++selected;
                for (size_t move = selected - 1; move > at; --move) oldest[move] = oldest[move - 1];
                oldest[at] = key;
            }
            if (cursor.error != Error::None) { result.error = cursor.error; return; }
            if (count <= limit || !selected) break;
            const size_t needed = std::min(selected, count - limit); bool progress = false;
            for (size_t index = 0; index < needed; ++index) {
                key = oldest[index]; StoredRecordHeader header;
                if (load(key, document, header) != Error::None) continue;
                if (target == 0 && _external && _sd && _sd->isReady() && !retainedCopy(key, 1, document)) {
                    // Repair a missing/stale optional mirror from the committed
                    // chosen record before dropping the cache's retained copy.
                    if (_blockedMedia & 2) continue;
                    char parent[96], candidate[128]; directory(key.peer, 1, parent); path(key, 1, candidate);
                    auto mirror = medium(1); JsonSource source(document);
                    if (source.error() != Error::None) { result.error = source.error(); continue; }
                    if (!mirror.ensureDir(parent) || mirror.write(candidate, source) != Error::None ||
                        !retainedCopy(key, 1, document)) continue;
                }
                char primary[128], backup[128]; path(key, unsigned(target), primary); path(key, unsigned(target), backup, ".bak");
                const bool primaryRemoved = !store.exists(primary) || store.remove(primary);
                const bool backupRemoved = !store.exists(backup) || store.remove(backup);
                if (target == 0 && primaryRemoved && backupRemoved) {
                    char shard[128]; recordDirectory(key, 0, shard); _flash->removeDir(shard);  // only if empty
                }
                if (primaryRemoved && backupRemoved) { progress = true; ++result.total; result.outcome = Outcome::Committed; }
                else result.error = Error::Write;
                if (target == 1 && primaryRemoved && backupRemoved) {
                    // Retention expiry removes an old completed logical record,
                    // including its flash cache copy. Pending records were pinned.
                    auto flash = medium(0); path(key, 0, primary); path(key, 0, backup, ".bak");
                    const bool removedPrimary = !flash.exists(primary) || flash.remove(primary);
                    const bool removedBackup = !flash.exists(backup) || flash.remove(backup);
                    if (!removedPrimary || !removedBackup) { result.error = Error::Write; continue; }
                    char shard[128]; recordDirectory(key, 0, shard); _flash->removeDir(shard);  // only if empty
                }
                const bool cacheOnly = target == 0 && _external && _sd && _sd->isReady();
                if (primaryRemoved && backupRemoved && !cacheOnly) {
                    if (result.countDelta > INT32_MIN) --result.countDelta;
                    if (header.incoming && !header.read && result.unreadDelta > INT32_MIN) --result.unreadDelta;
                }
            }
            if (progress) after = {};
            else {
                // Unavailable mirrors pin these keys, but later verified keys
                // may still be evicted. Advance monotonically instead of
                // retrying the same failed oldest batch forever.
                after = {oldest[needed - 1].counter, oldest[needed - 1].incoming};
            }
        }
    }
    if (result.error == Error::None || result.total) result.outcome = Outcome::Committed;
}

void MessageTransactions::execute(const Request& request, uint8_t* bytes, size_t length, size_t capacity, Result& result) {
    if (_deferred && !bindWorker()) {
        result.key = request.key; result.error = Error::Unavailable; return;
    }
    StorageLease lease;
    result.key = request.key;
    if (!lease.held()) { result.error = Error::Unavailable; return; }
    checkSummaryMedia();
    if (request.operation != Operation::ReadRecord && request.operation != Operation::ReadPending &&
        request.operation != Operation::ReadHistoryPage && request.operation != Operation::ReadConversationPage &&
        request.operation != Operation::ReadConversation && request.operation != Operation::ReadKept) {
        if (_mutationEpoch == UINT64_MAX) { result.error = Error::RevisionExhausted; return; }
        ++_mutationEpoch;
        indexBeforeMutation();
        // Invalidate before attempting a write: partial mirrors, failed cleanup
        // and exceptions can all change persistent state even on failure.
        invalidateSummary(request.key.peer);
        // Status and read-flag rewrites keep every record and its message ID; creates
        // maintain the index themselves. Anything that removes records drops it.
        if (request.operation == Operation::DeleteConversation || request.operation == Operation::DeleteRecord)
            dropIdIndex(request.key.peer);
        else if (request.operation != Operation::CreateIncoming && request.operation != Operation::CreateOutgoing &&
                 request.operation != Operation::UpdateStatus && request.operation != Operation::MarkRead &&
                 request.operation != Operation::SetKeep)
            dropIdIndex(nullptr);
    }
    switch (request.operation) {
    case Operation::CreateIncoming: case Operation::CreateOutgoing:
        if (!Budget::validBody(request.titleLength, request.contentLength, request.fieldsLength) ||
            length != size_t(request.titleLength) + request.contentLength + request.fieldsLength ||
            request.status > 6 ||
            !std::isfinite(request.timestamp) ||
            request.key.incoming != (request.operation == Operation::CreateIncoming) ||
            memcmp(request.key.peer, request.key.incoming ? request.source : request.destination, 16)) {
            result.error = Error::InvalidRecord; return;
        }
        create(request, bytes, result); break;
    case Operation::UpdateStatus:
        if (request.status > 6) { result.error = Error::InvalidRecord; return; }
        update(request, result); break;
    case Operation::MarkRead: markRead(request, result); break;
    case Operation::DeleteConversation: erase(request, result); break;
    case Operation::ReadRecord: read(request, bytes, capacity, result); break;
    case Operation::ReadPending: pending(request, bytes, capacity, result); break;
    case Operation::ReadHistoryPage: history(request, bytes, capacity, result); break;
    case Operation::ReadConversationPage: conversationPage(request, bytes, capacity, result); break;
    case Operation::ReadConversation: conversation(request, bytes, capacity, result); break;
    case Operation::Trim: trim(request, result); break;
    case Operation::SetKeep: setKeep(request, result); break;
    case Operation::ReadKept: kept(request, bytes, capacity, result); break;
    case Operation::DeleteRecord: deleteRecord(request, result); break;
    default: result.error = Error::InvalidRecord;
    }
    // Pending cache upkeep. Committed outgoing creates and status updates move one key
    // in or out; incoming creates, read flags and reads cannot change it; anything else
    // (or a write that did not commit cleanly) drops it until the next boot scan.
    switch (request.operation) {
    case Operation::CreateIncoming: case Operation::MarkRead:
    case Operation::ReadRecord: case Operation::ReadPending: case Operation::ReadHistoryPage:
    case Operation::ReadConversationPage: case Operation::ReadConversation:
    case Operation::SetKeep: case Operation::ReadKept: break;
    case Operation::CreateOutgoing: case Operation::UpdateStatus:
        if (result.outcome == Outcome::Committed && result.error == Error::None)
            notePending(result.key, result.newStatus == 1 || result.newStatus == 2);
        else dropPending();
        break;
    default: dropPending();
    }
}

} // namespace handheld::storage

// ---- record index (see MessageTransactions.h) ----------------------------------------------
namespace handheld::storage {


bool MessageTransactions::indexUsable() const { const auto& ix = recordIndex(); return ix.valid && !_external; }

MessageTransactions::IndexStats MessageTransactions::indexStats() {
    const auto& ix = recordIndex();
    IndexStats s; s.entries = uint32_t(ix.entries.size()); s.saves = ix.saves; s.loadMs = ix.loadMs;
    s.valid = ix.valid && !_external; s.onDisk = ix.onDisk; s.used = ix.used; return s;
}

void MessageTransactions::indexInvalidate(const char* why) {
    auto& ix = recordIndex();
    if (_packed && !_external) {                  // made again from the log's own list at once
        const bool was = ix.valid;
        ix.valid = indexFromLog();
        ix.building = false;
        if (was && !ix.valid) Serial.printf("[MSGSTORE] record index off (%s): no memory to make it again%c", why, 10);
        return;
    }
    if (ix.valid || ix.building) Serial.printf("[MSGSTORE] record index off until the next boot scan: %s%c", why, 10);
    ix.valid = ix.building = false; ix.clear();
}

void MessageTransactions::indexNoteRecent(uint32_t counter, const uint8_t id[32]) {
    auto& recent = recordIndex().recent;
    for (auto& r : recent) if (r.first == counter) { memcpy(r.second.data(), id, 32); return; }
    RecordIndex::Id copy; memcpy(copy.data(), id, 32);
    if (recent.size() < IndexRecentCap) { recent.push_back({counter, copy}); return; }
    auto oldest = std::min_element(recent.begin(), recent.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    if (counter > oldest->first) *oldest = {counter, copy};
}

void MessageTransactions::indexUpsert(const RecordKey& key, const StoredRecordHeader& header) {
    auto& ix = recordIndex();
    if (!(ix.valid || ix.building) || _external) return;
    try {
        const int slot = ix.peerSlot(key.peer, true);
        if (slot < 0) { indexInvalidate("too many conversations"); return; }
        RecordIndex::Entry entry{header.timestamp, key.counter, header.revision, 0, uint16_t(slot), header.status,
            uint8_t((key.incoming ? RecordIndex::Incoming : 0) | (header.read ? RecordIndex::Read : 0) |
                    (header.hasMessageId ? RecordIndex::HasId : 0))};
        if (header.hasMessageId) entry.idPrefix = uint32_t(idEntry(header.messageId, 0) >> 32);
        if (auto* existing = ix.find(slot, key.counter, key.incoming)) *existing = entry;
        else ix.entries.push_back(entry);
        if (header.hasMessageId) indexNoteRecent(key.counter, header.messageId);
    } catch (const std::bad_alloc&) { indexInvalidate("no memory"); }
}

void MessageTransactions::indexRemove(const RecordKey& key) {
    auto& ix = recordIndex();
    if (!ix.valid) return;
    const int slot = ix.peerSlot(key.peer, false);
    if (slot < 0) return;
    if (auto* e = ix.find(slot, key.counter, key.incoming)) { *e = ix.entries.back(); ix.entries.pop_back(); }
}

void MessageTransactions::indexDropPeer(const uint8_t peer[16]) {
    auto& ix = recordIndex();
    if (!ix.valid) return;
    const int slot = ix.peerSlot(peer, false);
    if (slot < 0) return;
    ix.entries.erase(std::remove_if(ix.entries.begin(), ix.entries.end(),
                                    [slot](const RecordIndex::Entry& e) { return e.peer == slot; }), ix.entries.end());
}

void MessageTransactions::indexBeforeMutation() {
    auto& ix = recordIndex();
    if (_external && ix.valid) indexInvalidate("SD archive on");
    if (_packed) { ix.onDisk = false; ix.dirty = false; return; }   // no saved index: the log is the index
    if (ix.onDisk && _flash && _flash->isReady()) {
        if (_flash->exists(IndexPath)) _flash->remove(IndexPath);
        if (_flash->exists(IndexPath)) { if (ix.valid) indexInvalidate("could not remove the saved index"); }
        else ix.onDisk = false;
    }
    ix.dirty = true; ix.lastChangeMs = millis();
}

Error MessageTransactions::summaryFromIndex(const uint8_t peer[16], ConversationView& row, ConversationSelector& selector,
                                            uint32_t* latestRevision) {
    auto& ix = recordIndex();
    row = {}; selector = {};
    if (latestRevision) *latestRevision = 0;
    memcpy(row.peer, peer, 16); memcpy(selector.cursor.peer, peer, 16);
    const int slot = ix.peerSlot(peer, false);
    const RecordIndex::Entry* newest = nullptr;
    if (slot >= 0) for (const auto& e : ix.entries) {
        if (e.peer != slot) continue;
        const bool incoming = e.flags & RecordIndex::Incoming;
        if (row.totalCount < UINT32_MAX) ++row.totalCount;
        if (!newest || historyLess({newest->counter, bool(newest->flags & RecordIndex::Incoming)}, {e.counter, incoming})) newest = &e;
        if (incoming && !(e.flags & RecordIndex::Read) && row.unreadCount < UINT32_MAX) ++row.unreadCount;
        if (!incoming) {
            if (!(row.flags & ConversationView::HasOutgoing) || e.counter >= row.lastOutgoingCounter) {
                row.flags |= ConversationView::HasOutgoing;
                row.lastOutgoingCounter = e.counter; row.outgoingRevision = e.revision;
                row.status = row.durableStatus = e.status;
            }
            if ((e.status == 1 || e.status == 2) && row.pendingCount < UINT16_MAX) ++row.pendingCount;
            if (e.status == 5 && row.failedCount < UINT16_MAX) ++row.failedCount;
        }
    }
    if (!newest) return Error::None;
    RecordKey key; memcpy(key.peer, peer, 16); key.counter = newest->counter; key.incoming = newest->flags & RecordIndex::Incoming;
    MessageDocument document; StoredRecordHeader header;
    const auto error = load(key, document, header);
    if (error != Error::None) return error;
    selector.counter = key.counter; selector.incoming = key.incoming;
    selector.cursor.timestamp = row.timestamp = header.timestamp;
    row.flags = (row.flags & ~ConversationView::LastIncoming) | (header.incoming ? ConversationView::LastIncoming : 0);
    const auto content = document.document()["content"].as<JsonString>();
    conversationPreview(row, content.c_str(), content.size());
    if (latestRevision) *latestRevision = header.revision;
    rememberSummary(row, selector, header.revision);
    return Error::None;
}

bool MessageTransactions::startupFromIndex(uint32_t& conversations, int& unread, RecentIds& recentOut) {
    auto& ix = recordIndex();
    const uint32_t started = millis();
    conversations = 0; unread = 0; recentOut.clear();
    if (_external || !_flash || !_flash->isReady()) return false;
    if (_packed) return indexFromLog() && startupTail(conversations, unread, recentOut, started);
    if (!ix.listedOk) return false;
    std::vector<uint8_t> data;
    {
        FlashStore::RecordFile file;
        const int opened = _flash->openRecord(IndexPath, file);
        if (opened == ENOENT) { Serial.printf("[MSGSTORE] no saved record index: full scan%c", 10); return false; }
        if (opened || !file.size() || file.size() > IndexMaxFile) return false;
        try { data.resize(file.size()); } catch (const std::bad_alloc&) { return false; }
        if (file.read(data.data(), data.size()) != data.size()) return false;
    }
    if (data.size() < 8 + 16) return false;
    uint64_t stored; memcpy(&stored, data.data() + data.size() - 8, 8);
    if (fnv64(data.data(), data.size() - 8) != stored) {
        Serial.printf("[MSGSTORE] saved record index damaged: full scan%c", 10); return false;
    }
    size_t at = 0; uint32_t magic = 0, peerCount = 0, entryCount = 0, recentCount = 0; uint16_t version = 0, entrySize = 0;
    if (!take(data, at, magic) || !take(data, at, version) || !take(data, at, entrySize) || magic != IndexMagic ||
        version != IndexVersion || entrySize != sizeof(RecordIndex::Entry) || !take(data, at, peerCount)) return false;
    RecordIndex loaded;
    try {
        for (uint32_t i = 0; i < peerCount; ++i) {
            std::array<uint8_t, 16> p; if (!take(data, at, p)) return false;
            loaded.peers.push_back(p);
        }
        if (!take(data, at, entryCount)) return false;
        for (uint32_t i = 0; i < entryCount; ++i) {
            RecordIndex::Entry e; if (!take(data, at, e) || e.peer >= peerCount) return false;
            loaded.entries.push_back(e);
        }
        if (!take(data, at, recentCount) || recentCount > IndexRecentCap) return false;
        for (uint32_t i = 0; i < recentCount; ++i) {
            std::pair<uint32_t, RecordIndex::Id> r; if (!take(data, at, r.first) || !take(data, at, r.second)) return false;
            loaded.recent.push_back(r);
        }
    } catch (const std::bad_alloc&) { return false; }
    if (at != data.size() - 8) return false;
    std::vector<uint8_t>().swap(data);
    // The saved index must describe exactly the records the boot listing found (other
    // firmware, a power cut before the file was removed, or a copied folder all differ).
    const auto saved = loaded.prints();
    if (!(saved == ix.listed)) {
        Serial.printf("[MSGSTORE] saved record index does not match the files (%u vs %u conversations): full scan%c",
                      (unsigned)saved.size(), (unsigned)ix.listed.size(), 10);
        return false;
    }
    ix.peers = std::move(loaded.peers); ix.entries = std::move(loaded.entries); ix.recent = std::move(loaded.recent);
    ix.onDisk = true; ix.dirty = false;
    return startupTail(conversations, unread, recentOut, started);
}

// The index is in memory (from its file, or from the packed store): what a start needs from it.
bool MessageTransactions::startupTail(uint32_t& conversations, int& unread, RecentIds& recentOut, uint32_t started) {
    auto& ix = recordIndex();
    ix.valid = true; ix.building = false; ix.used = true;
    // Summaries (one record read per conversation, for its preview), pending sends,
    // duplicate-ID seeds: the same results the full scan produces.
    auto& state = idIndexState();
    dropPending();
    std::vector<RecordKey> pendingKeys;
    std::vector<std::array<uint8_t, 16>> order(ix.peers);
    std::sort(order.begin(), order.end());
    for (const auto& peer : order) {
        const int slot = ix.peerSlot(peer.data(), false);
        std::vector<uint64_t> ids; bool seeding = true, any = false;
        for (const auto& e : ix.entries) {
            if (e.peer != slot) continue;
            any = true;
            const bool incoming = e.flags & RecordIndex::Incoming;
            if (!incoming && (e.status == 1 || e.status == 2)) {
                RecordKey key; memcpy(key.peer, peer.data(), 16); key.counter = e.counter; key.incoming = false;
                pendingKeys.push_back(key);
            }
            if (seeding && incoming && (e.flags & RecordIndex::HasId)) {
                if (ids.size() >= IdIndexMax) { seeding = false; std::vector<uint64_t>().swap(ids); }
                else ids.push_back((uint64_t(e.idPrefix) << 32) | e.counter);
            }
        }
        if (!any) continue;
        ConversationView row; ConversationSelector selector;
        if (summaryFromIndex(peer.data(), row, selector, nullptr) != Error::None) {
            indexInvalidate("a saved conversation could not be read"); clearSummaries(); return false;
        }
        if (!row.totalCount) continue;
        if (conversations < UINT32_MAX) ++conversations;
        const int count = int(std::min(row.unreadCount, uint32_t(INT_MAX)));
        unread = count > INT_MAX - unread ? INT_MAX : unread + count;
        if (seeding) installIdIndex(peer.data(), std::move(ids), true);
    }
    if (pendingKeys.size() <= PendingMax) {
        std::sort(pendingKeys.begin(), pendingKeys.end(), pendingLess);
        state.pending = std::move(pendingKeys); state.pendingValid = true;
    }
    for (const auto& r : ix.recent) {
        char hex[65]; encodeHex(r.second.data(), 32, hex); recentOut.push_back({r.first, hex});
    }
    ix.loadMs = millis() - started;
    return true;
}

bool MessageTransactions::saveIndexIfIdle(uint32_t quietMs) {
    auto& ix = recordIndex();
    if (_packed) return false;                    // nothing to save: the packed store is read in well under a second
    if (!ix.valid || _external || !ix.dirty || millis() - ix.lastChangeMs < quietMs) return false;
    if (!_flash || !_flash->isReady()) return false;
    // Not while the user is on the keys (the write stalls the main loop for 1-4 s) - but a
    // changed index is saved within 10 minutes regardless, or a reset costs a full scan.
    static uint32_t putOffSince = 0;
    const uint32_t active = userActiveAtMs();
    if (active && millis() - active < 20000) {
        if (!putOffSince) putOffSince = millis() | 1;
        if (millis() - putOffSince < 600000) return false;
    }
    StorageLease lease;
    if (!lease.held()) return false;   // the storage task is busy: try on a later poll
    putOffSince = 0;
    const uint32_t started = millis();
    std::vector<uint8_t> out;
    try {
        std::vector<std::pair<uint32_t, RecordIndex::Id>> live;
        for (const auto& r : ix.recent)
            for (const auto& e : ix.entries) if (e.counter == r.first) { live.push_back(r); break; }
        ix.recent = live;
        out.reserve(16 + ix.peers.size() * 16 + ix.entries.size() * sizeof(RecordIndex::Entry) + live.size() * 36 + 8);
        put(out, IndexMagic); put(out, IndexVersion); put(out, uint16_t(sizeof(RecordIndex::Entry)));
        put(out, uint32_t(ix.peers.size()));
        for (const auto& p : ix.peers) put(out, p);
        put(out, uint32_t(ix.entries.size()));
        for (const auto& e : ix.entries) put(out, e);
        put(out, uint32_t(live.size()));
        for (const auto& r : live) { put(out, r.first); put(out, r.second); }
        put(out, fnv64(out.data(), out.size()));
    } catch (const std::bad_alloc&) { return false; }
    _flash->remove(IndexTemp);
    if (!_flash->writeDirect(IndexTemp, out.data(), out.size())) {
        _flash->remove(IndexTemp); ix.lastChangeMs = millis();   // e.g. flash full: retry after another quiet spell
        return false;
    }
    if (_flash->exists(IndexPath)) _flash->remove(IndexPath);
    if (!_flash->rename(IndexTemp, IndexPath)) { _flash->remove(IndexTemp); ix.lastChangeMs = millis(); return false; }
    ix.onDisk = true; ix.dirty = false; ++ix.saves;
    Serial.printf("[MSGSTORE] record index saved: %u records, %u bytes, %lu ms%c", (unsigned)ix.entries.size(),
                  (unsigned)out.size(), (unsigned long)(millis() - started), 10);
    return true;
}

// Stress-test check: the index against the records themselves (lists and reads every one).
bool MessageTransactions::indexVerify(uint32_t& checked, uint32_t& mismatches) {
    checked = mismatches = 0;
    auto& ix = recordIndex();
    if (!indexUsable()) return false;
    StorageLease lease;
    if (!lease.held()) return false;
    size_t seen = 0;
    char after[33] = {}, peerHex[33]; Error scanError = Error::None;
    while (nextPeer(after, peerHex, scanError)) {
        memcpy(after, peerHex, 33); uint8_t peer[16]; decodeHex(peerHex, 32, peer, 16);
        const int slot = ix.peerSlot(peer, false);
        Cursor cursor; MessageDocument document; beginRecords(cursor, peer, &document); RecordKey key;
        while (nextRecord(cursor, key)) {
            ++checked;
            StoredRecordHeader header;
            const auto* e = slot >= 0 ? ix.find(slot, key.counter, key.incoming) : nullptr;
            if (!e) { ++mismatches; Serial.printf("[IDX] missing #%lu%c", (unsigned long)key.counter, 10); continue; }
            ++seen;
            if (load(key, document, header, &cursor) != Error::None) continue;
            if (e->status != header.status || e->revision != header.revision ||
                bool(e->flags & RecordIndex::Read) != header.read) {   // timestamp: JSON rounding, not used
                ++mismatches;
                Serial.printf("[IDX] differs #%lu status %u/%u rev %lu/%lu read %d/%d%c", (unsigned long)key.counter,
                              (unsigned)e->status, (unsigned)header.status, (unsigned long)e->revision,
                              (unsigned long)header.revision, int(bool(e->flags & RecordIndex::Read)), int(header.read), 10);
            }
        }
    }
    if (seen != ix.entries.size()) {
        mismatches += uint32_t(ix.entries.size() > seen ? ix.entries.size() - seen : seen - ix.entries.size());
        Serial.printf("[IDX] index holds %u records, flash %u%c", (unsigned)ix.entries.size(), (unsigned)seen, 10);
    }
    return scanError == Error::None;
}

} // namespace handheld::storage
