#pragma once
#include <cstddef>
#include <cstdint>

// Specific to the existing MVP backup request/archive APIs. Single app_task owner.
// HTTP/TLS runs outside poll(); its parsed replies are delivered as events.
namespace w3backup {
struct BackupBinding {
    uint32_t station=0;
    char controller[65]{},service[33]{},firmware_profile[65]{},layout[65]{};
};
struct BackupJob {char archive[33]{};BackupBinding binding{};uint32_t required_entries=0;};
enum class ClientState { NotPostBoot,Idle,Preparing,Ready,AwaitingReceipt,Paused,Delivered,Cancelled,Refused };
enum class ClientReason { None,NotPostBoot,NativeClosed,BindingMismatch,JobConflict,Busy,ExportError,ReadError,NetworkError,ReceiptMismatch,Cancelled };

struct PreparedBackup {
    virtual ~PreparedBackup()=default;
    virtual bool synthetic() const noexcept=0;
    // Trusted compiled logical-app source may prepare locally. This does NOT
    // authorize egress and never opens the raw-partition admission.
    virtual bool application_snapshot_only() const noexcept {return false;}
    // Immutable logical snapshot; never hold live writers while uploading.
    // Raw/native providers and production application egress remain closed.
    virtual bool open(const BackupJob&,size_t& length,char wire_sha256[65]) noexcept=0;
    virtual bool read_at(size_t offset,uint8_t* output,size_t count) noexcept=0;
    virtual void close() noexcept=0;
};

class BackupClient {
public:
    static constexpr size_t kChunk=512,kMaxArchive=16*1024*1024+32780;
    BackupClient(const BackupBinding& binding,PreparedBackup& source) noexcept;
    void post_boot() noexcept;
    ClientReason offer(const BackupJob& job) noexcept;
    void poll() noexcept; // one bounded local preparation step; no HTTP operation
    bool read_chunk(uint8_t* out,size_t capacity,size_t& count) noexcept;
    void network_error() noexcept;
    void cancel() noexcept;
    bool receipt(const BackupJob&,const char* wire_sha256) noexcept;
    ClientState state() const noexcept {return state_;}
    ClientReason reason() const noexcept {return reason_;}
    size_t length() const noexcept {return length_;}
    size_t offset() const noexcept {return offset_;}
private:
    BackupBinding binding_;PreparedBackup& source_;BackupJob job_{};
    ClientState state_=ClientState::NotPostBoot;ClientReason reason_=ClientReason::None;
    bool opened_=false;size_t length_=0,offset_=0;char digest_[65]{};
    void refuse(ClientReason) noexcept;
};
}

void w3_backup_client_postboot_ready();
void w3_backup_client_postboot_poll();
// Called after boot by the existing app-owned runtime; name kept for compatibility.
void w3_backup_client_attach_synthetic(w3backup::BackupClient*);
#if defined(P28J_BACKUP_HOST_SIMULATION)
#if defined(ARDUINO) || defined(ESP_PLATFORM)
#error "P28J_BACKUP_HOST_SIMULATION is forbidden in a Station target build"
#endif
void w3_backup_client_attach_for_test(w3backup::BackupClient*);
#endif
