#include "w3_backup_app_export.h"
#include <mbedtls/sha256.h>
#include <cstdio>
#include <cstring>
#include <new>

namespace w3backup {
namespace {
struct Field {uint32_t bit; const char* ns; const char* key; const char* type;};
// Alphabetical namespace/key order, as in LogicalExporter from BACKUP-OTA-R2.
constexpr Field fields[]={
    {Audio,"w3audio","vol","i32"}, {WeighAudio,"w3audio","weighvol","i32"},
    {AutoZero,"w3autoz0","enabled","bool"}, {Favorites,"w3corefav","ids","string"},
    {SleepMinutes,"w3screen","mins","i32"}, {SleepEnabled,"w3screen","on","bool"}
};
bool valid(const AppSettings& s) {
    if(s.available & ~AllSettings) return false;
    if((s.available&Audio) && s.audio!=0 && s.audio!=25 && s.audio!=50 && s.audio!=75 && s.audio!=90 && s.audio!=100) return false;
    if((s.available&WeighAudio) && s.weigh_audio!=0 && s.weigh_audio!=10 && s.weigh_audio!=20 && s.weigh_audio!=25) return false;
    if((s.available&SleepMinutes) && s.sleep_minutes!=1 && s.sleep_minutes!=5 && s.sleep_minutes!=10 && s.sleep_minutes!=30) return false;
    if(s.available&Favorites) {
        if(s.favorite_count>128) return false;
        for(size_t i=0;i<s.favorite_count;++i) {
            if(s.favorites[i]<=0) return false;
            for(size_t j=0;j<i;++j) if(s.favorites[i]==s.favorites[j]) return false;
        }
    }
    return true;
}
// Only literal JSON keys and typed integers/bools go through this encoder.
// No arbitrary text from Wi-Fi, Bridge, tags or user credentials is accepted.
class Json {
public:
    Json(char* p,size_t cap):p_(p),cap_(cap) {p_[0]=0;}
    void text(const char* s) {
        size_t len=std::strlen(s);
        if(!ok_ || len>=cap_-n_) {ok_=false;return;}
        std::memcpy(p_+n_,s,len);n_+=len;p_[n_]=0;
    }
    void integer(int64_t v) {
        char s[24]{};int n=std::snprintf(s,sizeof s,"%lld",static_cast<long long>(v));
        if(n<0 || size_t(n)>=sizeof s) {ok_=false;return;}
        text(s);
    }
    void boolean(bool b) {text(b?"true":"false");}
    void binary32(float v) {
        // For the validated |GAP|>1 binary32 range, 9 fractional digits are
        // enough to preserve its float32 value on reparse. Fixed notation also
        // keeps the existing sorted/minimal JSON encoding stable (no e+NN).
        char s[64]{};int n=std::snprintf(s,sizeof s,"%.9f",static_cast<double>(v));
        if(n<=0 || size_t(n)>=sizeof s) {ok_=false;return;}
        if(std::strchr(s,',')) {ok_=false;return;} // fail closed on a non-JSON numeric locale
        char* dot=std::strchr(s,'.');
        if(dot) {while(n>0&&s[n-1]=='0') s[--n]=0;if(n>0&&s[n-1]=='.') s[--n]=0;}
        text(s);
    }
    void item(const Field& f,const char* reason) {
        text("{\"key\":\"");text(f.key);text("\",\"namespace\":\"");text(f.ns);
        text("\",\"reason\":\"");text(reason);text("\"}");
    }
    bool ok() const {return ok_;} size_t size() const {return n_;}
private:
    char* p_; size_t cap_,n_=0; bool ok_=true;
};
bool encode(const AppSettings& s,char* bytes,size_t cap,size_t& count) {
    Json j(bytes,cap);
    j.text("{\"category\":\"settings\",\"consent\":{\"diagnostics\":false,\"network_secrets\":false,\"personal_service_id\":null},\"coverage\":{\"automatic_import_allowed\":false,\"complete_station_backup\":false,\"excluded\":[");
    bool comma=false;
    for(const auto& f:fields) if(!(s.available&f.bit)) {
        if(comma) j.text(",");
        j.item(f,"APPLICATION_GROUP_NOT_LOADED");comma=true;
    }
    if(s.zero_status!=W3ZeroRead::Valid) {
        if(comma) j.text(",");
        j.item({0,"w3u177z","zero","zero_reference"},w3_u177_zero_read_name(s.zero_status));
    }
    // Explicitly never read or export secrets, trust settings or pending jobs.
    j.text("],\"included\":[");comma=false;
    for(const auto& f:fields) if(s.available&f.bit) {
        if(comma) j.text(",");
        j.item(f,"EFFECTIVE_APPLICATION_PREFERENCE");comma=true;
    }
    j.text("],\"scope\":\"KNOWN_LOGICAL_KEYS_ONLY\",\"source_model_only\":false,\"unsupported\":[\"PERSISTED_SETTINGS_NOT_ATTESTED\",\"FULL_PERIPHERAL_CALIBRATION_NOT_ACQUIRED\",\"FULL_NFC_CATALOG_NOT_ACQUIRED\",\"TRANSACTION_QUEUES_EXCLUDED_NO_REPLAY\",\"WIFI_AUTH_TRUST_AND_BRIDGE_SETTINGS_EXCLUDED\",\"FFAT_AND_UNKNOWN_NVS_NOT_ACQUIRED\"]},\"records\":[");
    comma=false;
    for(const auto& f:fields) if(s.available&f.bit) {
        if(comma) j.text(",");
        comma=true;
        j.text("{\"key\":\"");j.text(f.key);j.text("\",\"namespace\":\"");j.text(f.ns);
        j.text("\",\"semantics\":\"EFFECTIVE_APPLICATION_PREFERENCE\",\"type\":\"");j.text(f.type);j.text("\",\"value\":");
        switch(f.bit) {
            case Audio:j.integer(s.audio);break;
            case WeighAudio:j.integer(s.weigh_audio);break;
            case SleepEnabled:j.boolean(s.sleep_enabled);break;
            case SleepMinutes:j.integer(s.sleep_minutes);break;
            case AutoZero:j.boolean(s.auto_zero);break;
            case Favorites:
                j.text("\"");
                for(size_t i=0;i<s.favorite_count;++i) {if(i) j.text(",");j.integer(s.favorites[i]);}
                j.text("\"");break;
        }
        j.text("}");
    }
    j.text("],\"restoration_verified\":false,\"schema\":\"wylyn3d.p26f.logical/1\",\"source\":{\"capture_millis\":");j.integer(s.captured_ms);
    j.text(",\"consistency\":\"APP_TASK_RAM_COPY\",\"persistence_attested\":false,\"utc_qualified\":false,\"view\":\"EFFECTIVE_APPLICATION_SETTINGS\"}}");
    count=j.size();return j.ok();
}
bool encode_calibration(const AppSettings& s,char* bytes,size_t cap,size_t& count) {
    Json j(bytes,cap);
    j.text("{\"category\":\"calibration\",\"consent\":{\"diagnostics\":false,\"network_secrets\":false,\"personal_service_id\":null},\"coverage\":{\"automatic_import_allowed\":false,\"complete_station_backup\":false,\"excluded\":[],\"included\":[");
    const bool zero=s.zero_status==W3ZeroRead::Valid;
    if(zero) j.item({0,"w3u177z","zero","zero_reference"},"LOCAL_ZERO_REFERENCE_NOT_FULL_PERIPHERAL_CALIBRATION");
    if(s.gap.known) {
        if(zero) j.text(",");
        j.item({0,"u177_runtime","observed_gap","f32_observation"},"LAST_DRIVER_GAP_OBSERVATION_RECHECK_BEFORE_RESTORE");
    }
    j.text("],\"scope\":\"KNOWN_LOGICAL_KEYS_ONLY\",\"source_model_only\":false,\"unsupported\":[");
    j.text(s.gap.known?"\"TARE_OFFSET_NOT_ACQUIRED\"":"\"CURRENT_U177_GAP_AND_TARE_NOT_ACQUIRED\"");
    j.text(",\"FULL_NFC_CATALOG_NOT_ACQUIRED\",\"FULL_CALIBRATION_AND_RESTORE_NOT_VERIFIED\"]},\"records\":[");
    if(zero) {
        j.text("{\"key\":\"zero\",\"namespace\":\"w3u177z\",\"semantics\":\"LOCAL_ZERO_REFERENCE_NOT_FULL_PERIPHERAL_CALIBRATION\",\"type\":\"zero_reference\",\"value\":{\"gap\":");
        j.binary32(s.zero.gap);j.text(",\"magic\":");j.integer(s.zero.magic);j.text(",\"raw\":");j.integer(s.zero.raw);j.text("}}");
    }
    if(s.gap.known) {
        if(zero) j.text(",");
        j.text("{\"key\":\"observed_gap\",\"namespace\":\"u177_runtime\",\"semantics\":\"LAST_DRIVER_GAP_OBSERVATION_RECHECK_BEFORE_RESTORE\",\"type\":\"f32_observation\",\"value\":{\"gap\":");
        j.binary32(s.gap.gap);j.text(",\"observed_ms\":");j.integer(s.gap.observed_ms);j.text("}}");
    }
    j.text("],\"restoration_verified\":false,\"schema\":\"wylyn3d.p26f.logical/1\",\"source\":{\"capture_millis\":");j.integer(s.captured_ms);
    j.text(",\"consistency\":\"APP_TASK_LOGICAL_BLOB_AND_RAM\",\"physical_calibration_verified\":false,\"utc_qualified\":false,\"view\":\"AVAILABLE_APPLICATION_CALIBRATION_VALUES\"}}");
    count=j.size();return j.ok();
}
bool encode_nfc(const AppSettings& s,char* bytes,size_t cap,size_t& count) {
    Json j(bytes,cap);
    j.text("{\"category\":\"nfc_journal\",\"consent\":{\"diagnostics\":false,\"network_secrets\":false,\"personal_service_id\":null},\"coverage\":{\"automatic_import_allowed\":false,\"complete_station_backup\":false,\"excluded\":[],\"included\":[");
    j.item({0,"app_nfc","last_confirmed_pair","association_hint"},"REASSOCIATION_HINT_REVALIDATE_NO_REPLAY");
    j.text("],\"scope\":\"KNOWN_LOGICAL_KEYS_ONLY\",\"source_model_only\":false,\"unsupported\":[\"COMPLETE_ASSOCIATION_CATALOG_NOT_AVAILABLE\",\"TAG_CONTENTS_AND_KEYS_NOT_EXPORTED\",\"PERSONAL_SERVER_REVALIDATION_REQUIRED\"]},\"records\":[{\"key\":\"last_confirmed_pair\",\"namespace\":\"app_nfc\",\"semantics\":\"REASSOCIATION_HINT_REVALIDATE_NO_REPLAY\",\"type\":\"association_hint\",\"value\":{\"left_uid\":\"");
    // Only validated fixed-size hex identifiers, never raw tag payloads/keys.
    j.text(s.nfc.left_uid);j.text("\",\"observed_ms\":");j.integer(s.nfc.observed_ms);
    j.text(",\"right_uid\":\"");j.text(s.nfc.right_uid);j.text("\",\"spool_id\":");j.integer(s.nfc.spool_id);
    j.text("}}],\"restoration_verified\":false,\"schema\":\"wylyn3d.p26f.logical/1\",\"source\":{\"capture_millis\":");j.integer(s.captured_ms);
    j.text(",\"consistency\":\"APP_TASK_VALIDATED_RESPONSE_COPY\",\"server_binding\":\"SOURCE_SERVER_IDS_REQUIRE_REVALIDATION\",\"utc_qualified\":false,\"view\":\"LAST_SERVER_CONFIRMED_PAIR_ONLY\"}}");
    count=j.size();return j.ok();
}
bool digest(const char* bytes,size_t size,char out[65]) {
    uint8_t hash[32]{};
    if(mbedtls_sha256(reinterpret_cast<const uint8_t*>(bytes),size,hash,0)!=0) return false;
    constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<32;++i) {out[2*i]=digits[hash[i]>>4];out[2*i+1]=digits[hash[i]&15];}
    out[64]=0;return true;
}
bool uid_copy(char out[15],const char* in) {
    if(!in) return false;
    for(size_t i=0;i<14;++i) {
        char c=in[i];
        if(c>='a'&&c<='f') c=char(c-'a'+'A');
        if(!((c>='0'&&c<='9')||(c>='A'&&c<='F'))) return false;
        out[i]=c;
    }
    if(in[14]!=0) return false;
    out[14]=0;return true;
}
}
bool nfc_hint_valid(const NfcAssociationHint& hint) {
    char left[15]{},right[15]{};
    return hint.known && hint.spool_id>0 && hint.left_uid[14]==0 && hint.right_uid[14]==0 &&
        uid_copy(left,hint.left_uid) && uid_copy(right,hint.right_uid) &&
        std::strcmp(left,hint.left_uid)==0 && std::strcmp(right,hint.right_uid)==0 && std::strcmp(left,right)!=0;
}
bool remember_nfc_hint(NfcAssociationHint& out,int32_t spool,const char* left,const char* right,
                       const char* echoed_left,const char* echoed_right,uint32_t ms) {
    out=NfcAssociationHint{};
    NfcAssociationHint value{};char a[15]{},b[15]{};
    if(spool<=0 || !uid_copy(value.left_uid,left) || !uid_copy(value.right_uid,right) ||
       !uid_copy(a,echoed_left) || !uid_copy(b,echoed_right) ||
       std::strcmp(a,value.left_uid) || std::strcmp(b,value.right_uid)) return false;
    value.known=true;value.spool_id=spool;value.observed_ms=ms;
    if(!nfc_hint_valid(value)) return false;
    out=value;return true;
}
void AppSettingsExport::clear() {
    bytes_.reset();size_=0;digest_[0]=0;status_=AppExportStatus::NotRequested;
    calibration_offset_=calibration_size_=0;calibration_digest_[0]=0;zero_status_=W3ZeroRead::NotRead;
    nfc_offset_=nfc_size_=0;nfc_digest_[0]=0;
}
AppExportStatus AppSettingsExport::capture(AppSettingsReader reader) {
    clear();
    if(!reader) return status_=AppExportStatus::NotReady;
    AppSettings snapshot{};
    status_=reader(snapshot);
    zero_status_=snapshot.zero_status;
    if(status_!=AppExportStatus::ReadyPartial) return status_;
    if(snapshot.zero_status==W3ZeroRead::Valid && !w3_u177_zero_reference_valid(snapshot.zero))
        snapshot.zero_status=W3ZeroRead::Invalid;
    zero_status_=snapshot.zero_status;
    if(!w3_u177_gap_observation_valid(snapshot.gap)) snapshot.gap=W3U177GapObservation{};
    if(!nfc_hint_valid(snapshot.nfc)) snapshot.nfc=NfcAssociationHint{};
    if(!snapshot.available && zero_status_!=W3ZeroRead::Valid && !snapshot.gap.known && !snapshot.nfc.known)
        return status_=AppExportStatus::NotReady;
    if(!valid(snapshot)) return status_=AppExportStatus::InvalidValue;
    bytes_.reset(new(std::nothrow) char[kCapacity]);
    if(!bytes_) return status_=AppExportStatus::NoMemory;
    if(snapshot.available && !encode(snapshot,bytes_.get(),kCapacity,size_)) {
        clear();return status_=AppExportStatus::TooLarge;
    }
    if(size_ && !digest(bytes_.get(),size_,digest_)) {
        clear();return status_=AppExportStatus::InvalidValue;
    }
    if(zero_status_==W3ZeroRead::Valid || snapshot.gap.known) {
        calibration_offset_=size_?size_+1:0;
        if(calibration_offset_>=kCapacity) {clear();return status_=AppExportStatus::TooLarge;}
        if(!encode_calibration(snapshot,bytes_.get()+calibration_offset_,kCapacity-calibration_offset_,calibration_size_)) {
            clear();return status_=AppExportStatus::TooLarge;
        }
        if(!digest(bytes_.get()+calibration_offset_,calibration_size_,calibration_digest_)) {
            clear();return status_=AppExportStatus::InvalidValue;
        }
    }
    if(snapshot.nfc.known) {
        nfc_offset_=calibration_size_?calibration_offset_+calibration_size_+1:(size_?size_+1:0);
        if(nfc_offset_>=kCapacity || !encode_nfc(snapshot,bytes_.get()+nfc_offset_,kCapacity-nfc_offset_,nfc_size_)) {
            clear();return status_=AppExportStatus::TooLarge;
        }
        if(!digest(bytes_.get()+nfc_offset_,nfc_size_,nfc_digest_)) {
            clear();return status_=AppExportStatus::InvalidValue;
        }
    }
    return status_=AppExportStatus::ReadyPartial;
}
bool AppSettingsExport::read_at(size_t offset,uint8_t* out,size_t count) const {
    if(status_!=AppExportStatus::ReadyPartial || !size_ || !out || count>kChunk || offset>size_ || count>size_-offset) return false;
    std::memcpy(out,bytes_.get()+offset,count);return true;
}
bool AppSettingsExport::read_calibration_at(size_t offset,uint8_t* out,size_t count) const {
    if(status_!=AppExportStatus::ReadyPartial || !calibration_size_ || !out || count>kChunk || offset>calibration_size_ || count>calibration_size_-offset) return false;
    std::memcpy(out,bytes_.get()+calibration_offset_+offset,count);return true;
}
bool AppSettingsExport::read_nfc_at(size_t offset,uint8_t* out,size_t count) const {
    if(status_!=AppExportStatus::ReadyPartial || !nfc_size_ || !out || count>kChunk || offset>nfc_size_ || count>nfc_size_-offset) return false;
    std::memcpy(out,bytes_.get()+nfc_offset_+offset,count);return true;
}
const char* app_export_status_name(AppExportStatus s) {
    switch(s) {
        case AppExportStatus::NotRequested:return "NOT_REQUESTED";
        case AppExportStatus::ReadyPartial:return "READY_PARTIAL_LOCAL_ONLY";
        case AppExportStatus::NotReady:return "GROUPS_NOT_LOADED";
        case AppExportStatus::WrongOwner:return "WRONG_OWNER";
        case AppExportStatus::InvalidValue:return "INVALID_APPLICATION_VALUE";
        case AppExportStatus::TooLarge:return "ENTRY_TOO_LARGE";
        case AppExportStatus::NoMemory:return "NO_MEMORY";
    }
    return "REFUSED";
}
}
