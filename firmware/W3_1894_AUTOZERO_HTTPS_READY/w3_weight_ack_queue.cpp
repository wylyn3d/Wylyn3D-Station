#include "w3_weight_ack_queue.h"
namespace w3 {
void WeightAckQueue::key(size_t slot,char b[8]) {snprintf(b,8,"a%u",(unsigned)slot);}
bool WeightAckQueue::valid(const WeightAckRecord& r) const {
    return r.magic==MAGIC && r.version==VERSION && (r.state==1 || r.state==2) &&
           r.seq && r.spool_id>0 && r.revision>0;
}
bool WeightAckQueue::begin() {
    if(ready_)return true;
    if(!prefs_.begin("w3nfcack",false))return false;
    next_seq_=prefs_.getUInt("next",1);
    if(!next_seq_)next_seq_=1;
    for(size_t i=0;i<WEIGHT_ACK_CAPACITY;++i){
        char k[8];key(i,k);
        memset(&records_[i],0,sizeof(records_[i]));
        if(prefs_.getBytesLength(k)==sizeof(WeightAckRecord)) {
            prefs_.getBytes(k,&records_[i],sizeof(WeightAckRecord));
            if(!valid(records_[i]))memset(&records_[i],0,sizeof(records_[i]));
        }
        if(valid(records_[i]) && records_[i].seq>=next_seq_)next_seq_=records_[i].seq+1;
    }
    ready_=true;return true;
}
bool WeightAckQueue::save(size_t i) {
    if(!ready_||i>=WEIGHT_ACK_CAPACITY)return false;
    char k[8];key(i,k);
    return prefs_.putBytes(k,&records_[i],sizeof(WeightAckRecord))==sizeof(WeightAckRecord);
}
bool WeightAckQueue::canAccept(int spool,uint32_t rev,const uint8_t* l,const uint8_t* r) const {
    if(!ready_ || spool<=0 || !rev || !l || !r)return false;
    bool free=false;
    for(const auto& x:records_){
        if(valid(x)&&x.spool_id==spool&&x.revision==rev)
            return memcmp(x.left_uid,l,7)==0 && memcmp(x.right_uid,r,7)==0;
        if(!valid(x))free=true;
    }
    return free;
}
bool WeightAckQueue::add(int spool,uint32_t rev,const uint8_t* l,const uint8_t* r) {
    if(!canAccept(spool,rev,l,r))return false;
    int free_slot=-1;
    for(size_t i=0;i<WEIGHT_ACK_CAPACITY;++i){
        const auto& x=records_[i];
        if(valid(x)&&x.spool_id==spool && x.revision==rev) {
            // Same revision with another UID pair must never be acknowledged.
            return memcmp(x.left_uid,l,7)==0 && memcmp(x.right_uid,r,7)==0;
        }
        if(!valid(x) && free_slot<0)free_slot=(int)i;
    }
    if(free_slot<0)return false;
    WeightAckRecord rec{};
    rec.magic=MAGIC;rec.version=VERSION;rec.state=1;rec.seq=next_seq_++;
    if(!rec.seq)rec.seq=next_seq_++;
    rec.spool_id=spool;rec.revision=rev;
    memcpy(rec.left_uid,l,7);memcpy(rec.right_uid,r,7);
    records_[free_slot]=rec;
    if(!save(free_slot)){memset(&records_[free_slot],0,sizeof(rec));return false;}
    prefs_.putUInt("next",next_seq_);
    return true;
}
bool WeightAckQueue::peek(WeightAckRecord& out) const {
    const WeightAckRecord* oldest=nullptr;
    for(const auto& x: records_)if(valid(x)&&x.state==1 && (!oldest||x.seq<oldest->seq))oldest=&x;
    if(!oldest)return false;
    out=*oldest;return true;
}
bool WeightAckQueue::erase(uint32_t seq) {
    if(!ready_)return false;
    for(size_t i=0;i<WEIGHT_ACK_CAPACITY;++i)if(valid(records_[i])&&records_[i].seq==seq){
        char k[8];key(i,k);
        if(!prefs_.remove(k))return false;
        memset(&records_[i],0,sizeof(records_[i]));return true;
    }
    return false;
}
bool WeightAckQueue::review(uint32_t seq) {
    if(!ready_)return false;
    for(size_t i=0;i<WEIGHT_ACK_CAPACITY;++i)if(valid(records_[i])&&records_[i].seq==seq){
        records_[i].state=2;return save(i);
    }
    return false;
}
bool WeightAckQueue::hasOpenSpool(int spool_id) const {
    for(const auto& x:records_) if(valid(x) && x.spool_id==spool_id) return true;
    return false;
}
size_t WeightAckQueue::pending() const {size_t n=0;for(const auto& x:records_)if(valid(x)&&x.state==1)++n;return n;}
size_t WeightAckQueue::reviews() const {size_t n=0;for(const auto& x:records_)if(valid(x)&&x.state==2)++n;return n;}
}
