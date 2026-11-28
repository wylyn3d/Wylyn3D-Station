#include "w3_backup_coordinator.h"
#include <cstring>
#include <limits>
namespace w3backup {
Coordinator::Coordinator(Context& c,uint8_t* buffer,size_t capacity):context_(c),buffer_(buffer),capacity_(capacity) {}
bool Coordinator::on_owner() const {return post_boot_ && context_.owner()==owner_;}
Reason Coordinator::post_boot() {
    if(post_boot_) return on_owner()?Reason::None:Reason::WrongOwner;
    owner_=context_.owner();if(!owner_) return Reason::WrongOwner;
    if(!context_.now(last_)) return Reason::ClockInvalid;
    post_boot_=true;return Reason::None;
}
size_t Coordinator::active() const {
    size_t n=0;for(const auto& s:slots_) if(s.active && s.ticket.writer!=Writer::OtherAuthorized) ++n;return n;
}
bool Coordinator::valid(const Ticket& t) const {
    if(!on_owner() || !t.id || t.epoch!=epoch_) return false;
    for(const auto& s:slots_) if(s.active && s.ticket.id==t.id && s.ticket.epoch==t.epoch && s.ticket.writer==t.writer) return true;
    return false;
}
bool Coordinator::mutation_allowed(const Ticket& t) const {return valid(t);}
Reason Coordinator::enter(Ticket& t,Writer writer) {
    if(!post_boot_) return Reason::NotPostBoot;
    if(!on_owner()) return Reason::WrongOwner;
    if(static_cast<uint8_t>(writer)>static_cast<uint8_t>(Writer::OtherAuthorized)) return Reason::InvalidTicket;
    if(valid(t)) return Reason::InvalidTicket;
    if(writer!=Writer::OtherAuthorized && !admission_open()) return Reason::Busy;
    if(next_ticket_==std::numeric_limits<uint32_t>::max()) return Reason::CounterExhausted;
    for(auto& s:slots_) if(!s.active) {
        t={++next_ticket_,epoch_,writer};s.ticket=t;s.active=true;return Reason::None;
    }
    return Reason::Busy;
}
Reason Coordinator::leave(Ticket& t) {
    if(!on_owner()) return post_boot_?Reason::WrongOwner:Reason::NotPostBoot;
    if(!valid(t)) return Reason::InvalidTicket;
    for(auto& s:slots_) if(s.active && s.ticket.id==t.id) {s.active=false;t.id=0;return Reason::None;}
    return Reason::InvalidTicket;
}
void Coordinator::wipe_buffer() {
    if(!buffer_ || capacity_<kLegacyBytes) return;
    // Observable byte stores: do not leave excluded credentials in a discarded
    // snapshot. This is RAM cleanup, not synchronization or persistent erase.
    volatile uint8_t* p=buffer_;
    for(size_t i=0;i<kLegacyBytes;++i) p[i]=0;
}
Reason Coordinator::fail(Reason reason) {
    if(source_open_) {source_->end();source_open_=false;}
    wipe_buffer();
    copied_=0;source_=nullptr;
    // In-flight writer tickets intentionally survive timeout/cancel.
    state_=State::Refused;reason_=reason;return reason;
}
bool Coordinator::tick(uint64_t& now) {
    if(!context_.now(now)) {clock_bad_=true;fail(Reason::ClockInvalid);return false;}
    if(clock_bad_ || now<last_) {clock_bad_=true;fail(Reason::ClockRegression);return false;}
    last_=now;return true;
}
Reason Coordinator::request(const Admission& a,ReadSource& source,Limits l) {
    if(!post_boot_) return Reason::NotPostBoot;
    if(!on_owner()) return Reason::WrongOwner;
    if(state_==State::Draining || state_==State::Copying || state_==State::Ready) return Reason::Busy;
    // Inspect admission before closing writers or invoking a storage callback.
    if(a.unresolved_writers()) return fail(Reason::CoverageMissing);
    if(!a.storage_view_known()) return fail(Reason::StorageUnknown);
    if(!a.callbacks_bounded()) return fail(Reason::UnboundedRead);
    if(!l.drain_us || !l.copy_us || !l.read_us || l.read_us>l.copy_us) return fail(Reason::InvalidLimits);
    if(!buffer_ || capacity_<kLegacyBytes) return fail(Reason::NoBuffer);
    uint64_t now=0;if(!tick(now)) return reason_;
    if(snapshot_number_==std::numeric_limits<uint32_t>::max()) return fail(Reason::CounterExhausted);
    ++snapshot_number_;source_=&source;limits_=l;copied_=0;
    phase_start_=now;state_=State::Draining;reason_=Reason::None;return Reason::None;
}
Reason Coordinator::poll() {
    if(!post_boot_) return Reason::NotPostBoot;
    if(!on_owner()) return Reason::WrongOwner;
    if(state_!=State::Draining && state_!=State::Copying) return reason_;
    uint64_t now=0;if(!tick(now)) return reason_;
    if(state_==State::Draining) {
        if(now-phase_start_>=limits_.drain_us) return fail(Reason::DrainTimeout);
        if(active()) return Reason::None; // Return immediately, never wait for writer.
        if(!source_->begin()) return fail(Reason::ReadError);
        source_open_=true;source_version_=source_->version();
        uint64_t after=0;if(!tick(after)) return reason_;
        if(after-now>limits_.read_us) return fail(Reason::ReadTimeout);
        phase_start_=now;
        state_=State::Copying;return Reason::None;
    }
    if(now-phase_start_>=limits_.copy_us) return fail(Reason::CopyTimeout);
    if(source_->version()!=source_version_) return fail(Reason::SourceChanged);
    const size_t remaining=kLegacyBytes-copied_;
    const size_t count=remaining<kSliceBytes?remaining:kSliceBytes;
    const bool ok=source_->read(copied_,buffer_+copied_,count);
    uint64_t after=0;if(!tick(after)) return reason_;
    if(after-now>limits_.read_us) return fail(Reason::ReadTimeout);
    if(after-phase_start_>=limits_.copy_us) return fail(Reason::CopyTimeout);
    if(!ok) return fail(Reason::ReadError);
    if(source_->version()!=source_version_) return fail(Reason::SourceChanged);
    copied_+=count;
    if(copied_==kLegacyBytes) {
        source_->end();source_open_=false;source_=nullptr;
        uint64_t ended=0;if(!tick(ended)) return reason_;
        if(ended-after>limits_.read_us) return fail(Reason::ReadTimeout);
        if(ended-phase_start_>=limits_.copy_us) return fail(Reason::CopyTimeout);
        // Release writer admission BEFORE parsing or network delivery.
        state_=State::Ready;
    }
    return Reason::None;
}
Reason Coordinator::cancel() {
    if(!on_owner()) return post_boot_?Reason::WrongOwner:Reason::NotPostBoot;
    if(state_==State::Ready) return Reason::Busy; // explicit discard owns the snapshot lifetime
    fail(Reason::Cancelled);state_=State::Cancelled;return Reason::Cancelled;
}
Reason Coordinator::discard() {
    if(!on_owner()) return post_boot_?Reason::WrongOwner:Reason::NotPostBoot;
    if(!admission_open()) return Reason::Busy;
    wipe_buffer();copied_=0;state_=State::Idle;reason_=Reason::None;return Reason::None;
}
Snapshot Coordinator::snapshot() const {
    if(!on_owner() || state_!=State::Ready || copied_!=kLegacyBytes) return {};
    return {buffer_,copied_,source_version_,snapshot_number_,epoch_,true};
}
bool Coordinator::valid_snapshot(const Snapshot& s) const {
    return on_owner() && state_==State::Ready && s.valid && s.data==buffer_ &&
        s.size==kLegacyBytes && s.epoch==epoch_ && s.number==snapshot_number_ && s.source_version==source_version_;
}
Reason Coordinator::restart() {
    if(!on_owner()) return post_boot_?Reason::WrongOwner:Reason::NotPostBoot;
    fail(Reason::Cancelled);
    if(epoch_==std::numeric_limits<uint32_t>::max()) {post_boot_=false;return Reason::CounterExhausted;}
    ++epoch_;next_ticket_=0;snapshot_number_=0;
    for(auto& s:slots_) s.active=false;
    post_boot_=false;clock_bad_=false;state_=State::Idle;return Reason::None;
}
}
