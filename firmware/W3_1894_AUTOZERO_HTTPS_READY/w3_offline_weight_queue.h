#pragma once

#include <Arduino.h>
#include <Preferences.h>

namespace w3 {

static constexpr size_t OFFLINE_WEIGHT_PREFIX_BYTES = 432;
static constexpr size_t OFFLINE_WEIGHT_QUEUE_CAPACITY = 8;

enum class OfflineWeightState : uint8_t {
    Empty = 0,
    Pending = 1,
    Review = 2,
};

struct __attribute__((packed)) OfflineWeightRecord {
    uint32_t magic = 0;
    uint16_t version = 0;
    uint8_t state = 0;
    uint8_t reserved = 0;
    uint32_t seq = 0;
    uint16_t gross_g = 0;
    uint8_t left_uid[7] = {};
    uint8_t right_uid[7] = {};
    char event_id[48] = {};
    uint8_t left_prefix[OFFLINE_WEIGHT_PREFIX_BYTES] = {};
    uint8_t right_prefix[OFFLINE_WEIGHT_PREFIX_BYTES] = {};
};

class OfflineWeightQueue {
public:
    bool begin();

    bool enqueue(
        const uint8_t left_uid[7],
        const uint8_t right_uid[7],
        int gross_g,
        const uint8_t left_prefix[OFFLINE_WEIGHT_PREFIX_BYTES],
        const uint8_t right_prefix[OFFLINE_WEIGHT_PREFIX_BYTES],
        uint32_t* seq_out = nullptr
    );

    bool peekPending(OfflineWeightRecord& out) const;
    bool remove(uint32_t seq);
    bool markReview(uint32_t seq);

    size_t pendingCount() const;
    size_t reviewCount() const;
    size_t usedCount() const;
    size_t discardVerifiedPair(const uint8_t left_uid[7], const uint8_t right_uid[7]);
    int lastGrossG() const;

private:
    static constexpr uint32_t MAGIC = 0x57334F51UL; // "W3OQ"
    static constexpr uint16_t VERSION = 1;

    Preferences prefs_;
    OfflineWeightRecord records_[OFFLINE_WEIGHT_QUEUE_CAPACITY] = {};
    uint32_t next_seq_ = 1;
    bool ready_ = false;

    bool validRecord(const OfflineWeightRecord& record) const;
    bool persistSlot(size_t index);
    void clearSlot(size_t index);
    int findSeq(uint32_t seq) const;
    static void keyFor(size_t index, char key[8]);
};

} // namespace w3
