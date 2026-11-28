#include "w3_backup_client.h"
#include <cstring>

namespace {
bool hex(const char* s,size_t n) noexcept {
    if(!s) return false;
    for(size_t i=0;i<n;++i) if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return false;
    return s[n]=='\0';
}
bool controller(const char* s) noexcept {
    size_t n=0;
    for(;n<65&&s[n];++n) if(!((s[n]>='0'&&s[n]<='9')||(s[n]>='a'&&s[n]<='z')||
        (s[n]>='A'&&s[n]<='Z')||s[n]=='_'||s[n]=='-')) return false;
    return n>=8&&n<=64;
}
bool valid(const w3backup::BackupBinding& b) noexcept {
    return b.station&&controller(b.controller)&&hex(b.service,32)&&hex(b.firmware_profile,64)&&hex(b.layout,64);
}
bool same(const w3backup::BackupBinding& a,const w3backup::BackupBinding& b) noexcept {
    return a.station==b.station&&std::strcmp(a.controller,b.controller)==0&&std::strcmp(a.service,b.service)==0&&
        std::strcmp(a.firmware_profile,b.firmware_profile)==0&&std::strcmp(a.layout,b.layout)==0;
}
bool same(const w3backup::BackupJob& a,const w3backup::BackupJob& b) noexcept {
    return std::strcmp(a.archive,b.archive)==0&&same(a.binding,b.binding)&&a.required_entries==b.required_entries;
}
}

namespace w3backup {
BackupClient::BackupClient(const BackupBinding& binding,PreparedBackup& source) noexcept:binding_(binding),source_(source) {}
void BackupClient::post_boot() noexcept {if(state_==ClientState::NotPostBoot) state_=ClientState::Idle;}
void BackupClient::refuse(ClientReason r) noexcept {
    if(opened_) source_.close();
    opened_=false;state_=ClientState::Refused;reason_=r;
}
ClientReason BackupClient::offer(const BackupJob& job) noexcept {
    if(state_==ClientState::NotPostBoot) return ClientReason::NotPostBoot;
    // R7 may prepare the compiled logical-app source locally. Raw providers
    // remain refused; production egress is independently denied in read_chunk.
    if(!source_.synthetic()&&!source_.application_snapshot_only()) {refuse(ClientReason::NativeClosed);return reason_;}
    if(!valid(binding_)||!valid(job.binding)||!hex(job.archive,32)||!same(binding_,job.binding)||
       !job.required_entries||(job.required_entries&~0x3fu)) {refuse(ClientReason::BindingMismatch);return reason_;}
    if(job_.archive[0]&&std::strcmp(job_.archive,job.archive)==0) {
        if(!same(job_,job)) {refuse(ClientReason::JobConflict);return reason_;}
        if(state_==ClientState::Paused) {offset_=0;state_=ClientState::Ready;reason_=ClientReason::None;}
        return reason_;
    }
    if(state_==ClientState::Preparing||state_==ClientState::Ready||state_==ClientState::AwaitingReceipt||state_==ClientState::Paused)
        return ClientReason::Busy;
    if(opened_) source_.close();
    opened_=false;job_=job;length_=offset_=0;digest_[0]=0;
    state_=ClientState::Preparing;reason_=ClientReason::None;return reason_;
}
void BackupClient::poll() noexcept {
    if(state_!=ClientState::Preparing) return;
    size_t n=0;char digest[65]{};
    if(!source_.open(job_,n,digest)||n<12||n>kMaxArchive||!hex(digest,64)) {
        source_.close();refuse(ClientReason::ExportError);return;
    }
    opened_=true;length_=n;std::memcpy(digest_,digest,sizeof digest_);state_=ClientState::Ready;
}
bool BackupClient::read_chunk(uint8_t* out,size_t cap,size_t& n) noexcept {
    n=0;
    // Production application snapshots are local-only in MVP-R7. A private
    // config, valid pairing or server job cannot override this egress gate.
    if(!source_.synthetic()) {reason_=ClientReason::NativeClosed;return false;}
    if(state_!=ClientState::Ready||!out||cap==0||cap>kChunk||offset_>=length_) return false;
    const size_t remaining=length_-offset_;n=remaining<cap?remaining:cap;
    if(!source_.read_at(offset_,out,n)) {n=0;state_=ClientState::Paused;reason_=ClientReason::ReadError;return false;}
    offset_+=n;if(offset_==length_) state_=ClientState::AwaitingReceipt;
    return true;
}
void BackupClient::network_error() noexcept {
    if(state_==ClientState::Ready||state_==ClientState::AwaitingReceipt||state_==ClientState::Paused) {
        state_=ClientState::Paused;reason_=ClientReason::NetworkError;
    }
}
void BackupClient::cancel() noexcept {
    if(state_==ClientState::NotPostBoot||state_==ClientState::Delivered) return;
    if(opened_) source_.close();
    opened_=false;state_=ClientState::Cancelled;reason_=ClientReason::Cancelled;
}
bool BackupClient::receipt(const BackupJob& job,const char* digest) noexcept {
    if((state_!=ClientState::Ready&&state_!=ClientState::AwaitingReceipt&&state_!=ClientState::Paused&&state_!=ClientState::Delivered)||
       !valid(job.binding)||!hex(job.archive,32)||!hex(digest,64)||!same(job_,job)||std::strcmp(digest_,digest)!=0) {
        if(state_!=ClientState::Cancelled) refuse(ClientReason::ReceiptMismatch);
        return false;
    }
    if(opened_) source_.close();
    opened_=false;state_=ClientState::Delivered;reason_=ClientReason::None;return true;
}
}

// No static constructor, transport, RTOS task, flash lookup or network client.
namespace { w3backup::BackupClient* client=nullptr; }
void w3_backup_client_postboot_ready() {if(client) client->post_boot();}
void w3_backup_client_postboot_poll() {if(client) client->poll();}
void w3_backup_client_attach_synthetic(w3backup::BackupClient* value) {client=value;}
#if defined(P28J_BACKUP_HOST_SIMULATION)
void w3_backup_client_attach_for_test(w3backup::BackupClient* value) {client=value;}
#endif
