#pragma once
#include <cstddef>
#include <cstdint>

namespace w3backup {
constexpr size_t kLegacyBytes=0x5000, kSliceBytes=512, kTickets=32;
constexpr uint32_t kAllAffectedWriters=0x3fff;
enum class State { Idle, Draining, Copying, Ready, Refused, Cancelled };
enum class Reason { None, NotPostBoot, WrongOwner, CoverageMissing, StorageUnknown,
    UnboundedRead, InvalidLimits, NoBuffer, Busy, DrainTimeout, CopyTimeout,
    ReadTimeout, ReadError, SourceChanged, ClockRegression, Cancelled,
    InvalidTicket, CounterExhausted, ClockInvalid };
struct Limits { uint64_t drain_us,copy_us,read_us; };
enum class Writer:uint8_t { LegacyApp, LegacyQueue, Calibration, BridgeConfig,
    NfcTransaction, WeighTransaction, SdkNvs, OtherAuthorized };
struct Ticket { uint32_t id=0,epoch=0; Writer writer=Writer::LegacyApp; };
struct Snapshot { const uint8_t* data=nullptr; size_t size=0; uint64_t source_version=0;
    uint32_t number=0,epoch=0; bool valid=false; };
struct Context {
    virtual ~Context()=default;
    virtual bool now(uint64_t& value) const noexcept=0;
    virtual uintptr_t owner() const noexcept=0;
};
struct Admission {
    virtual ~Admission()=default;
    virtual uint32_t unresolved_writers() const noexcept=0;
    virtual bool storage_view_known() const noexcept=0;
    // Covers all callbacks, not only time checks after a potentially blocking read.
    virtual bool callbacks_bounded() const noexcept=0;
};
struct ReadSource {
    virtual ~ReadSource()=default;
    virtual bool begin() noexcept=0; // Already-running view; MUST NOT initialize/mount NVS.
    virtual uint64_t version() const noexcept=0;
    virtual bool read(size_t offset,uint8_t* output,size_t count) noexcept=0;
    virtual void end() noexcept=0; // Non-blocking RAM/view cleanup only.
};

// Single owner (app_task). Cross-task callers must use a separately qualified
// dispatcher. No locks, sleeps, RTOS waits or callback while draining.
class Coordinator {
public:
    Coordinator(Context& context,uint8_t* buffer,size_t capacity);
    Reason post_boot();
    Reason restart();
    Reason enter(Ticket& ticket,Writer writer=Writer::LegacyApp);
    Reason leave(Ticket& ticket);
    bool mutation_allowed(const Ticket& ticket) const;
    Reason request(const Admission& admission,ReadSource& source,Limits limits);
    Reason poll();
    Reason cancel();
    Reason discard();
    Snapshot snapshot() const;
    bool valid_snapshot(const Snapshot& snapshot) const;
    bool admission_open() const {return state_!=State::Draining && state_!=State::Copying;}
    State state() const {return state_;}
    Reason reason() const {return reason_;}
    size_t active() const;
private:
    struct Slot {Ticket ticket;bool active=false;};
    Context& context_;uint8_t* buffer_;size_t capacity_;
    uintptr_t owner_=0;bool post_boot_=false,clock_bad_=false,source_open_=false;
    uint32_t epoch_=1,next_ticket_=0,snapshot_number_=0;
    uint64_t last_=0,phase_start_=0,source_version_=0;
    size_t copied_=0;
    State state_=State::Idle;Reason reason_=Reason::None;
    ReadSource* source_=nullptr;Limits limits_{0,0,0};Slot slots_[kTickets]{};
    bool on_owner() const;
    bool tick(uint64_t& now);
    Reason fail(Reason reason);
    bool valid(const Ticket& ticket) const;
    void wipe_buffer(); // Caller-provided dedicated RAM; never a flash erase.
};
}
