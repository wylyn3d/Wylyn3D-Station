#pragma once
#include "w3_backup_client.h"
#include "w3_backup_app_export.h"
#if defined(P28J_BACKUP_ARDUINO_SHIMS) && (defined(__XTENSA__) || defined(ESP_PLATFORM) || defined(ARDUINO_ARCH_ESP32))
#error "Synthetic app transport is host-only, never an ESP32 build option"
#endif

// Public identity/profile only. No credentials, CA, token or pairing secret.
struct W3BackupIdentity {
    uint32_t station_id=0;
    char controller_id[65]{};
    char firmware_version[65]{};
    char firmware_sha256[65]{}; // declared/pinned source profile, not runtime attestation
    uint16_t nvs_schema=0;
};
namespace w3backup {
// Existing W3BKUP01 / backup/1 framing, logical R6 entries. No new wire protocol.
class ApplicationArchive final:public PreparedBackup {
public:
    ApplicationArchive(AppSettingsExport& snapshot):snapshot_(snapshot) {}
    bool configure(const W3BackupIdentity&,const char* session,const char* server);
    void reader(AppSettingsReader value) {reader_=value;}
    bool synthetic() const noexcept override;
    bool application_snapshot_only() const noexcept override {return true;}
    bool open(const BackupJob&,size_t&,char out[65]) noexcept override;
    bool read_at(size_t,uint8_t*,size_t) noexcept override;
    void close() noexcept override {} // retain immutable bytes for status/retry
    const uint8_t* data() const {return bytes_.get();}
    size_t size() const {return size_;}
    const char* profile() const {return profile_;}
    const char* layout() const {return layout_;}
    unsigned captures() const {return captures_;}
#if defined(P28J_BACKUP_ARDUINO_SHIMS)
    void force_target_gate() {model_only_=false;}
#endif
private:
    AppSettingsExport& snapshot_;AppSettingsReader reader_=nullptr;
    W3BackupIdentity identity_{};
    char session_[33]{},server_[33]{},profile_[65]{},layout_[65]{},archive_[33]{},digest_[65]{};
    std::unique_ptr<uint8_t[]> bytes_;size_t size_=0;
    unsigned captures_=0;
    uint32_t mask_=0;
#if defined(P28J_BACKUP_ARDUINO_SHIMS)
    bool model_only_=true;
#else
    const bool model_only_=false;
#endif
};
}
