#pragma once
#include <cstddef>
#include <cstdint>
#include <memory>
#include "w3_u177_zero_reference.h"
#include "w3_u177_gap_snapshot.h"

namespace w3backup {
// Effective application values, NOT a raw NVS backup or evidence that a save
// succeeded. Only app_task owns these settings in this firmware copy.
enum Setting : uint32_t { Audio=1, WeighAudio=2, SleepEnabled=4, SleepMinutes=8,
                         AutoZero=16, Favorites=32, AllSettings=63 };
// One last server-confirmed pair, not a catalogue and never an authorization.
// UIDs are public tag identifiers; the mapping is PRIVATE user data. Keep it
// in RAM; any future transfer must use the existing paired HTTPS/encrypted store.
struct NfcAssociationHint {
    bool known=false;
    int32_t spool_id=0;
    uint32_t observed_ms=0;
    char left_uid[15]{},right_uid[15]{};
};
bool remember_nfc_hint(NfcAssociationHint&,int32_t spool,const char* observed_left,
    const char* observed_right,const char* response_left,const char* response_right,uint32_t ms);
bool nfc_hint_valid(const NfcAssociationHint&);
struct AppSettings {
    uint32_t available=0, captured_ms=0;
    int32_t audio=0, weigh_audio=0, sleep_minutes=0;
    bool sleep_enabled=false, auto_zero=false;
    size_t favorite_count=0;
    int32_t favorites[128]{};
    W3ZeroRead zero_status=W3ZeroRead::NotRead;
    W3U177ZeroReference zero{};
    W3U177GapObservation gap{};
    NfcAssociationHint nfc{};
};
enum class AppExportStatus { NotRequested, ReadyPartial, NotReady, WrongOwner,
                             InvalidValue, TooLarge, NoMemory };
using AppSettingsReader=AppExportStatus (*)(AppSettings&);

// Immutable logical settings, available calibration values and a conditional
// reassociation hint, sharing one bounded buffer in the BACKUP-OTA format.
// The reader may read one logical blob, on app_task; remaining values are RAM
// copies only. Encoding/streaming have no further I/O.
// No partition access, NVS init, network or calibration command.
class AppSettingsExport {
public:
    static constexpr size_t kCapacity=6144, kChunk=512;
    AppExportStatus capture(AppSettingsReader);
    bool read_at(size_t offset, uint8_t* output, size_t count) const;
    void clear();
    AppExportStatus status() const {return status_;}
    size_t size() const {return size_;}
    const char* sha256() const {return digest_;}
    // Calibration exists if the local reference or qualified cached GAP exists.
    size_t calibration_size() const {return calibration_size_;}
    const char* calibration_sha256() const {return calibration_digest_;}
    bool read_calibration_at(size_t offset,uint8_t* output,size_t count) const;
    // Historical API: status of the ZERO REFERENCE, not the entire group.
    W3ZeroRead calibration_status() const {return zero_status_;}
    size_t nfc_size() const {return nfc_size_;}
    const char* nfc_sha256() const {return nfc_digest_;}
    bool read_nfc_at(size_t offset,uint8_t* output,size_t count) const;
private:
    std::unique_ptr<char[]> bytes_;
    size_t size_=0;
    char digest_[65]{};
    size_t calibration_offset_=0,calibration_size_=0;
    char calibration_digest_[65]{};
    W3ZeroRead zero_status_=W3ZeroRead::NotRead;
    size_t nfc_offset_=0,nfc_size_=0;
    char nfc_digest_[65]{};
    AppExportStatus status_=AppExportStatus::NotRequested;
};
const char* app_export_status_name(AppExportStatus);

// Deliberately NOT configurable by a server job or private build header.
// Preview works locally; no application values are attached to HTTPS requests.
constexpr bool kApplicationBackupDeliveryAllowed=false;
}
