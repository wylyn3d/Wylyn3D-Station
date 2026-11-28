#include "w3_backup_application_archive.h"
#include "w3_backup_synthetic_data.h"
#include <cJSON.h>
#include <mbedtls/sha256.h>
#include <cstring>
#include <limits>
#include <new>

namespace {
using Json=std::unique_ptr<cJSON,decltype(&cJSON_Delete)>;
using Printed=std::unique_ptr<char,decltype(&cJSON_free)>;
bool hex(const char* s,size_t n) {
    if(!s) return false;
    for(size_t i=0;i<n;++i) if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return false;
    return s[n]==0;
}
bool label(const char* s,size_t minimum,bool dots=false) {
    size_t n=0;
    for(;n<65&&s[n];++n) {
        char c=s[n];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||(dots&&c=='.'))) return false;
    }
    return n>=minimum&&n<=64;
}
bool hash(const uint8_t* data,size_t n,char out[65]) {
    uint8_t raw[32]{};
    if(mbedtls_sha256(data,n,raw,0)!=0) return false;
    constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<32;++i) {out[2*i]=digits[raw[i]>>4];out[2*i+1]=digits[raw[i]&15];}
    out[64]=0;return true;
}
cJSON* field(cJSON* root,const char* key) {return cJSON_GetObjectItemCaseSensitive(root,key);}
bool put(cJSON* root,const char* key,cJSON* value,bool replace=true) {
    if(!value) return false;
    bool ok=replace?cJSON_ReplaceItemInObjectCaseSensitive(root,key,value):cJSON_AddItemToObject(root,key,value);
    if(!ok) cJSON_Delete(value);
    return ok;
}
Json manifest(const W3BackupIdentity& identity) {
    // Reuse the existing codec-produced descriptor: historical partition table,
    // backup/1 schema, UNQUALIFIED time and declared_entries_only scope. No raw
    // partition access or new framing. Only bounded public fields are replaced.
    const uint8_t* p=w3backup::kSyntheticWire;
    size_t n=(size_t(p[8])<<24)|(size_t(p[9])<<16)|(size_t(p[10])<<8)|p[11];
    if(n>4096||12+n>sizeof(w3backup::kSyntheticWire)) return Json(nullptr,cJSON_Delete);
    Json root(cJSON_ParseWithLengthOpts(reinterpret_cast<const char*>(p+12),n,nullptr,0),cJSON_Delete);
    if(!root) return root;
    auto* fw=field(root.get(),"firmware");
    if(!put(root.get(),"station_id",cJSON_CreateNumber(identity.station_id)) ||
       !put(root.get(),"controller_id",cJSON_CreateString(identity.controller_id)) ||
       !put(fw,"version",cJSON_CreateString(identity.firmware_version)) ||
       !put(fw,"app_sha256",cJSON_CreateString(identity.firmware_sha256)) ||
       !put(fw,"nvs_schema",cJSON_CreateNumber(identity.nvs_schema))) return Json(nullptr,cJSON_Delete);
    return root;
}
}

namespace w3backup {
bool ApplicationArchive::synthetic() const noexcept {return model_only_;}
bool ApplicationArchive::configure(const W3BackupIdentity& id,const char* session,const char* server) {
    if(captures_||bytes_||!id.station_id||!label(id.controller_id,8)||!label(id.firmware_version,1,true)||
       !hex(id.firmware_sha256,64)||!id.nvs_schema||!hex(session,32)||!hex(server,32)) return false;
    Json root=manifest(id);if(!root) return false;
    Printed fw(cJSON_PrintUnformatted(field(root.get(),"firmware")),cJSON_free);
    if(!fw||!hash(reinterpret_cast<const uint8_t*>(fw.get()),std::strlen(fw.get()),profile_)) return false;
    const auto* layout=field(root.get(),"partition_table_sha256");
    if(!cJSON_IsString(layout)||!hex(layout->valuestring,64)) return false;
    identity_=id;std::strcpy(session_,session);std::strcpy(server_,server);std::strcpy(layout_,layout->valuestring);
    return true;
}
bool ApplicationArchive::open(const BackupJob& job,size_t& n,char out[65]) noexcept {
    n=0;
    if(!hex(job.archive,32)||job.binding.station!=identity_.station_id||
       std::strcmp(job.binding.controller,identity_.controller_id)||std::strcmp(job.binding.service,server_)||
       std::strcmp(job.binding.firmware_profile,profile_)||std::strcmp(job.binding.layout,layout_)||
       !job.required_entries||(job.required_entries&~28u)) return false;
    if(archive_[0]&&std::strcmp(archive_,job.archive)==0) {
        if(!bytes_||mask_!=job.required_entries) return false;
        n=size_;std::strcpy(out,digest_);return true;
    }
    if(captures_==std::numeric_limits<unsigned>::max()) return false;
    bytes_.reset();size_=0;archive_[0]=digest_[0]=0;mask_=0;
    ++captures_;
    if(snapshot_.capture(reader_)!=AppExportStatus::ReadyPartial) return false;
    using Read=bool (AppSettingsExport::*)(size_t,uint8_t*,size_t) const;
    struct Group {uint32_t bit;const char* name;size_t size;const char* sha;Read read;};
    const Group groups[]={
        {8,"calibration",snapshot_.calibration_size(),snapshot_.calibration_sha256(),&AppSettingsExport::read_calibration_at},
        {16,"nfc_journal",snapshot_.nfc_size(),snapshot_.nfc_sha256(),&AppSettingsExport::read_nfc_at},
        {4,"settings",snapshot_.size(),snapshot_.sha256(),&AppSettingsExport::read_at}
    };
    Json root=manifest(identity_);if(!root) return false;
    auto* snap=field(root.get(),"snapshot");
    if(!put(root.get(),"archive_id",cJSON_CreateString(job.archive))||
       !put(root.get(),"entries",cJSON_CreateArray())||
       !put(snap,"model_only",cJSON_CreateBool(model_only_))||
       !put(snap,"generation",cJSON_CreateNumber(captures_))||
       !put(snap,"source_boot_session",cJSON_CreateString(session_))||
       !put(snap,"lease_id",cJSON_CreateString(job.archive))) return false;
    size_t total=0;
    for(const auto& g:groups) if(job.required_entries&g.bit) {
        if(!g.size||g.size>AppSettingsExport::kCapacity||!hex(g.sha,64)) return false;
        Json entry(cJSON_CreateObject(),cJSON_Delete);if(!entry) return false;
        if(!put(entry.get(),"kind",cJSON_CreateString("logical"),false)||
           !put(entry.get(),"name",cJSON_CreateString(g.name),false)||
           !put(entry.get(),"partition",cJSON_CreateString("nvs"),false)||
           !put(entry.get(),"sha256",cJSON_CreateString(g.sha),false)||
           !put(entry.get(),"size",cJSON_CreateNumber(double(g.size)),false)) return false;
        if(!cJSON_AddItemToArray(field(root.get(),"entries"),entry.get())) return false;
        entry.release();total+=g.size;
    }
    Printed raw(cJSON_PrintUnformatted(root.get()),cJSON_free);if(!raw) return false;
    size_t length=std::strlen(raw.get());
    if(length>4096||12+length+total>16384) return false;
    std::unique_ptr<uint8_t[]> wire(new(std::nothrow) uint8_t[12+length+total]);if(!wire) return false;
    std::memcpy(wire.get(),"W3BKUP01",8);
    for(size_t i=0;i<4;++i) wire[8+i]=uint8_t(length>>((3-i)*8));
    std::memcpy(wire.get()+12,raw.get(),length);size_t offset=12+length;
    for(const auto& g:groups) if(job.required_entries&g.bit) {
        for(size_t at=0;at<g.size;) {
            size_t count=g.size-at;if(count>512) count=512;
            if(!(snapshot_.*g.read)(at,wire.get()+offset,count)) return false;
            at+=count;offset+=count;
        }
    }
    char digest[65]{};if(!hash(wire.get(),offset,digest)) return false;
    bytes_=std::move(wire);size_=offset;std::strcpy(digest_,digest);std::strcpy(archive_,job.archive);mask_=job.required_entries;
    n=size_;std::strcpy(out,digest_);return true;
}
bool ApplicationArchive::read_at(size_t off,uint8_t* output,size_t n) noexcept {
    if(!bytes_||!output||n>512||off>size_||n>size_-off) return false;
    std::memcpy(output,bytes_.get()+off,n);return true;
}
}
