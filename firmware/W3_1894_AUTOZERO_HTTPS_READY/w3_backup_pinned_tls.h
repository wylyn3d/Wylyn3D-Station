#pragma once
#include <NetworkClientSecure.h>
#include <cstring>
// Existing R7 pre-header TLS pin check, shared by worker and pairing handoff.
class BackupPinnedTLS final:public NetworkClientSecure {
    const char* pin_;
public:
    using NetworkClientSecure::connect;
    explicit BackupPinnedTLS(const char* pin):pin_(pin) {}
    int connect(const char* host,uint16_t port,int32_t timeout) override {
        int rc=NetworkClientSecure::connect(host,port,timeout);
        if(rc!=1||!pin_||!pin_[0]) return rc;
        uint8_t actual[32]{};unsigned mismatch=0;
        if(strlen(pin_)!=64||!getFingerprintSHA256(actual)) {stop();return 0;}
        for(unsigned i=0;i<32;++i) {
            auto digit=[](char c)->int {return c>='0'&&c<='9'?c-'0':c>='a'&&c<='f'?c-'a'+10:-1;};
            int a=digit(pin_[2*i]),b=digit(pin_[2*i+1]);
            if(a<0||b<0) mismatch|=256;
            mismatch|=unsigned(actual[i])^unsigned(((a<0?0:a)<<4)|(b<0?0:b));
        }
        if(mismatch) {stop();return 0;}
        return rc;
    }
};
