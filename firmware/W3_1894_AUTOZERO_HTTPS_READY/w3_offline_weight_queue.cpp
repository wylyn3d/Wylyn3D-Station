#include "w3_offline_weight_queue.h"

#include <string.h>

namespace w3 {

void OfflineWeightQueue::keyFor(size_t index, char key[8]) {
    snprintf(key, 8, "r%u", static_cast<unsigned>(index));
}

bool OfflineWeightQueue::validRecord(const OfflineWeightRecord& record) const {
    if (record.magic != MAGIC || record.version != VERSION) return false;
    if (record.state != static_cast<uint8_t>(OfflineWeightState::Pending) &&
        record.state != static_cast<uint8_t>(OfflineWeightState::Review)) return false;
    if (record.seq == 0 || record.gross_g == 0) return false;
    if (record.event_id[0] == '\0') return false;
    return true;
}

bool OfflineWeightQueue::begin() {
    if (ready_) return true;
    if (!prefs_.begin("w3offw", false)) return false;

    next_seq_ = prefs_.getUInt("next", 1);
    if (next_seq_ == 0) next_seq_ = 1;

    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        char key[8];
        keyFor(i, key);
        memset(&records_[i], 0, sizeof(records_[i]));

        if (prefs_.getBytesLength(key) != sizeof(OfflineWeightRecord)) {
            continue;
        }

        prefs_.getBytes(key, &records_[i], sizeof(records_[i]));
        if (!validRecord(records_[i])) {
            memset(&records_[i], 0, sizeof(records_[i]));
            prefs_.remove(key);
        }
    }

    ready_ = true;
    return true;
}

bool OfflineWeightQueue::persistSlot(size_t index) {
    if (!ready_ || index >= OFFLINE_WEIGHT_QUEUE_CAPACITY) return false;
    char key[8];
    keyFor(index, key);
    return prefs_.putBytes(key, &records_[index], sizeof(records_[index])) == sizeof(records_[index]);
}

void OfflineWeightQueue::clearSlot(size_t index) {
    if (index >= OFFLINE_WEIGHT_QUEUE_CAPACITY) return;
    memset(&records_[index], 0, sizeof(records_[index]));
    if (ready_) {
        char key[8];
        keyFor(index, key);
        prefs_.remove(key);
    }
}

int OfflineWeightQueue::findSeq(uint32_t seq) const {
    if (!seq) return -1;
    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        if (records_[i].seq == seq && validRecord(records_[i])) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

bool OfflineWeightQueue::enqueue(
    const uint8_t left_uid[7],
    const uint8_t right_uid[7],
    int gross_g,
    const uint8_t left_prefix[OFFLINE_WEIGHT_PREFIX_BYTES],
    const uint8_t right_prefix[OFFLINE_WEIGHT_PREFIX_BYTES],
    uint32_t* seq_out
) {
    if (!ready_ || !left_uid || !right_uid || !left_prefix || !right_prefix) return false;
    if (gross_g < 1 || gross_g > 65535) return false;

    // Une même bobine reposée avec le même poids pendant une coupure ne doit
    // pas remplir la flash de doublons.
    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        const auto& record = records_[i];
        if (!validRecord(record)) continue;
        if (memcmp(record.left_uid, left_uid, 7) == 0 &&
            memcmp(record.right_uid, right_uid, 7) == 0 &&
            abs(static_cast<int>(record.gross_g) - gross_g) < 2) {
            if (seq_out) *seq_out = record.seq;
            return true;
        }
    }

    int free_index = -1;
    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        if (!validRecord(records_[i])) {
            free_index = static_cast<int>(i);
            break;
        }
    }
    if (free_index < 0) return false;

    OfflineWeightRecord record{};
    record.magic = MAGIC;
    record.version = VERSION;
    record.state = static_cast<uint8_t>(OfflineWeightState::Pending);
    record.seq = next_seq_++;
    if (record.seq == 0) record.seq = next_seq_++;
    if (next_seq_ == 0) next_seq_ = 1;
    record.gross_g = static_cast<uint16_t>(gross_g);
    memcpy(record.left_uid, left_uid, 7);
    memcpy(record.right_uid, right_uid, 7);
    memcpy(record.left_prefix, left_prefix, OFFLINE_WEIGHT_PREFIX_BYTES);
    memcpy(record.right_prefix, right_prefix, OFFLINE_WEIGHT_PREFIX_BYTES);

    const unsigned long long chip = static_cast<unsigned long long>(ESP.getEfuseMac());
    snprintf(
        record.event_id,
        sizeof(record.event_id),
        "s3q-%012llX-%08lX",
        chip & 0xFFFFFFFFFFFFULL,
        static_cast<unsigned long>(record.seq)
    );

    records_[free_index] = record;
    if (!persistSlot(static_cast<size_t>(free_index))) {
        memset(&records_[free_index], 0, sizeof(records_[free_index]));
        return false;
    }

    prefs_.putUInt("next", next_seq_);
    if (seq_out) *seq_out = record.seq;
    return true;
}

bool OfflineWeightQueue::peekPending(OfflineWeightRecord& out) const {
    const OfflineWeightRecord* best = nullptr;
    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        const auto& record = records_[i];
        if (!validRecord(record) || record.state != static_cast<uint8_t>(OfflineWeightState::Pending)) continue;
        if (!best || record.seq < best->seq) best = &record;
    }
    if (!best) return false;
    out = *best;
    return true;
}

bool OfflineWeightQueue::remove(uint32_t seq) {
    const int index = findSeq(seq);
    if (index < 0) return false;
    clearSlot(static_cast<size_t>(index));
    return true;
}

bool OfflineWeightQueue::markReview(uint32_t seq) {
    const int index = findSeq(seq);
    if (index < 0) return false;
    records_[index].state = static_cast<uint8_t>(OfflineWeightState::Review);
    return persistSlot(static_cast<size_t>(index));
}

size_t OfflineWeightQueue::pendingCount() const {
    size_t count = 0;
    for (const auto& record : records_) {
        if (validRecord(record) && record.state == static_cast<uint8_t>(OfflineWeightState::Pending)) ++count;
    }
    return count;
}

size_t OfflineWeightQueue::reviewCount() const {
    size_t count = 0;
    for (const auto& record : records_) {
        if (validRecord(record) && record.state == static_cast<uint8_t>(OfflineWeightState::Review)) ++count;
    }
    return count;
}

size_t OfflineWeightQueue::usedCount() const {
    size_t count = 0;
    for (const auto& record : records_) {
        if (validRecord(record)) ++count;
    }
    return count;
}

} // namespace w3

// Une pesee hors ligne n'est jamais rejouee automatiquement. Lorsqu'une
// nouvelle pesee EN LIGNE de cette paire a ete validee par Bambuddy puis
// verifiee sur les DEUX tags, seules les anciennes traces correspondantes
// sont retirees de NVS. Accepte l'inversion physique gauche/droite.
namespace w3 {
size_t OfflineWeightQueue::discardVerifiedPair(
    const uint8_t left_uid[7], const uint8_t right_uid[7]) {
    if (!ready_ || !left_uid || !right_uid) return 0;
    size_t removed = 0;
    for (size_t i = 0; i < OFFLINE_WEIGHT_QUEUE_CAPACITY; ++i) {
        const auto& r = records_[i];
        if (!validRecord(r)) continue;
        const bool direct = memcmp(r.left_uid, left_uid, 7) == 0 &&
                            memcmp(r.right_uid, right_uid, 7) == 0;
        const bool reversed = memcmp(r.left_uid, right_uid, 7) == 0 &&
                              memcmp(r.right_uid, left_uid, 7) == 0;
        if (direct || reversed) {
            clearSlot(i);
            ++removed;
        }
    }
    return removed;
}

int OfflineWeightQueue::lastGrossG() const {
    const OfflineWeightRecord* newest = nullptr;
    for (const auto& r : records_) {
        if (validRecord(r) && (!newest || r.seq > newest->seq)) newest = &r;
    }
    return newest ? (int)newest->gross_g : 0;
}
} // namespace w3
