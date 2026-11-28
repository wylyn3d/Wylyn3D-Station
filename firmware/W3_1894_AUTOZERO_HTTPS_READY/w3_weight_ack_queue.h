#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include <string.h>
namespace w3 {
// Only stores the acknowledgement of TWO independently read-back verified
// NTAG215 writes. Never stores an unverified or speculative write success.
static constexpr size_t WEIGHT_ACK_CAPACITY=8;
struct __attribute__((packed)) WeightAckRecord {
    uint32_t magic;
    uint16_t version;
    uint8_t state;
    uint8_t reserved;
    uint32_t seq;
    int32_t spool_id;
    uint32_t revision;
    uint8_t left_uid[7];
    uint8_t right_uid[7];
};
class WeightAckQueue {
public:
    bool begin();
    bool canAccept(int spool_id,uint32_t revision,const uint8_t* left,const uint8_t* right) const;
    bool add(int spool_id,uint32_t revision,const uint8_t* left,const uint8_t* right);
    bool peek(WeightAckRecord& out) const;
    bool erase(uint32_t seq);
    bool review(uint32_t seq);
    bool hasOpenSpool(int spool_id) const;
    size_t pending() const;
    size_t reviews() const;
private:
    static constexpr uint32_t MAGIC=0x57334151; // W3AQ
    static constexpr uint16_t VERSION=1;
    Preferences prefs_;
    WeightAckRecord records_[WEIGHT_ACK_CAPACITY]={};
    uint32_t next_seq_=1;
    bool ready_=false;
    static void key(size_t slot,char buf[8]);
    bool valid(const WeightAckRecord& r) const;
    bool save(size_t slot);
};
}
