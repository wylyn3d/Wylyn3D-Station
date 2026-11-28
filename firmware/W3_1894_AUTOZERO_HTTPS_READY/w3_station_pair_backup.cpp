#include "w3_station_pair_client.h"
#include "w3_backup_runtime.h"
#include <Preferences.h>
#include <esp_app_desc.h>
#include <cJSON.h>
#include <cstring>
#include <cmath>

// Extension of the existing pairing module, NOT a second pairing protocol or
// manager. The existing Backup service owns issuance/approval/revocation.
namespace W3Pair {
namespace {
constexpr char ns[]="w3auth",key[]="backup";
BackupReleaseLookup release_lookup=nullptr;
bool eq(const char* a,const char* b) {return a&&b&&std::strcmp(a,b)==0;}
bool hex(const char* p,size_t n) {
    if(!p) return false;
    for(size_t i=0;i<n;++i) if(!((p[i]>='0'&&p[i]<='9')||(p[i]>='a'&&p[i]<='f'))) return false;
    return p[n]==0;
}
bool label(const char* p,size_t lo,bool dots=false) {
    if(!p) return false;
    size_t n=0;
    for(;n<65&&p[n];++n) {
        char c=p[n];
        if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='_'||c=='-'||(dots&&c=='.'))) return false;
    }
    return n>=lo&&n<=64;
}
const cJSON* field(const cJSON* p,const char* name) {return cJSON_GetObjectItemCaseSensitive(p,name);}
const char* str(const cJSON* p,const char* name) {
    const auto* value=field(p,name);return cJSON_IsString(value)?value->valuestring:nullptr;
}
cJSON* parse(const char* p) {
    if(!p||!p[0]||std::strlen(p)>1024||std::strstr(p,"\\u0000")) return nullptr;
    bool quoted=false,escaped=false;int depth=0;
    for(size_t i=0;p[i];++i) {
        const char c=p[i];
        if(quoted) {if(escaped) escaped=false;else if(c=='\\') escaped=true;else if(c=='"') quoted=false;}
        else if(c=='"') quoted=true;
        else if(c=='['||c==']') return nullptr;
        else if(c=='{') {if(++depth>1) return nullptr;}
        else if(c=='}') {if(--depth<0) return nullptr;}
    }
    if(quoted||depth) return nullptr;
    const char* end=nullptr;auto* root=cJSON_ParseWithLengthOpts(p,std::strlen(p)+1,&end,1);
    if(!root||!cJSON_IsObject(root)) {cJSON_Delete(root);return nullptr;}
    // The fixed record/receipt is flat, scalar and unique; no arbitrary nesting.
    for(const auto* a=root->child;a;a=a->next) {
        if(!cJSON_IsString(a)&&!cJSON_IsNumber(a)) {cJSON_Delete(root);return nullptr;}
        for(const auto* b=a->next;b;b=b->next) if(eq(a->string,b->string)) {cJSON_Delete(root);return nullptr;}
    }
    return root;
}
bool receipt_fields(const cJSON* p,uint32_t& station,const char*& controller) {
    const auto* id=field(p,"station_id");controller=str(p,"controller_id");const char* token=str(p,"token");
    if(!cJSON_IsNumber(id)||id->valuedouble<1||id->valuedouble>4294967295.||
       std::floor(id->valuedouble)!=id->valuedouble||!label(controller,8)||!hex(str(p,"service_id"),32)||
       !token||std::strlen(token)!=43) return false;
    for(size_t i=0;i<43;++i) {
        char c=token[i];if(!((c>='a'&&c<='z')||(c>='A'&&c<='Z')||(c>='0'&&c<='9')||c=='-'||c=='_')) return false;
    }
    station=static_cast<uint32_t>(id->valuedouble);return true;
}
bool add(cJSON* root,const char* name,cJSON* value) {
    if(!value) return false;
    if(cJSON_AddItemToObject(root,name,value)) return true;
    cJSON_Delete(value);return false;
}
}

bool stage_backup_receipt(const char* raw,const W3BackupConfig& trust,uint32_t approved_station,const char* approved_controller) {
    if(w3_backup_runtime_enabled()) return false; // no credential switch during a live session
    if(!w3_backup_origin_valid(trust.origin)||!hex(trust.service_id,32)||!hex(trust.certificate_sha256,64)||
       !trust.ca_pem||!trust.ca_pem[0]||!approved_station||!label(approved_controller,8)) return false;
    auto* root=parse(raw);uint32_t station=0;const char* controller=nullptr;
    bool valid=root&&cJSON_GetArraySize(root)==4&&receipt_fields(root,station,controller)&&
        station==approved_station&&eq(controller,approved_controller)&&eq(str(root,"service_id"),trust.service_id);
    if(valid) valid=add(root,"schema",cJSON_CreateNumber(1))&&add(root,"origin",cJSON_CreateString(trust.origin))&&
        add(root,"certificate_sha256",cJSON_CreateString(trust.certificate_sha256));
    char* encoded=valid?cJSON_PrintUnformatted(root):nullptr;
    bool stored=false;
    if(encoded&&std::strlen(encoded)<=1024) {
        Preferences prefs;
        if(prefs.begin(ns,false)) {
            const size_t n=prefs.putString(key,encoded);
            char check[1025]{};
            const size_t read=prefs.getString(key,check,sizeof check);prefs.end();
            const size_t length=std::strlen(encoded);
            stored=n==length&&read==length+1&&std::memcmp(check,encoded,length+1)==0;
        }
    }
    cJSON_free(encoded);cJSON_Delete(root);
    if(stored) w3_backup_runtime_provisioning_updated();
    return stored;
}
BackupProvisionStatus load_backup_association(const W3BackupConfig& trust,BackupAssociation& out) {
    out=BackupAssociation{};
    Preferences prefs;
    if(!prefs.begin(ns,true)) return BackupProvisionStatus::StorageUnavailable;
    // ESP32 3.3.12 getStringLength/getString(buffer) INCLUDE the NUL. Use the
    // bounded overload, not Preferences' String overload and its length-sized VLA.
    // Never touch the legacy "token" key.
    const size_t length=prefs.getStringLength(key);
    if(!length) {prefs.end();return BackupProvisionStatus::MissingReceipt;}
    char raw[1025]{};
    if(length>sizeof raw) {prefs.end();return BackupProvisionStatus::CorruptReceipt;}
    const size_t read=prefs.getString(key,raw,sizeof raw);prefs.end();
    if(read!=length) return BackupProvisionStatus::StorageUnavailable;
    if(length<=1||raw[length-1]!=0||std::strlen(raw)+1!=length) return BackupProvisionStatus::CorruptReceipt;
    auto* root=parse(raw);uint32_t station=0;const char* controller=nullptr;
    const auto* schema=root?field(root,"schema"):nullptr;
    if(!root||cJSON_GetArraySize(root)!=7||!cJSON_IsNumber(schema)||schema->valuedouble!=1||!receipt_fields(root,station,controller)) {
        cJSON_Delete(root);return BackupProvisionStatus::CorruptReceipt;
    }
    if(!eq(str(root,"origin"),trust.origin)||!eq(str(root,"service_id"),trust.service_id)||
       !eq(str(root,"certificate_sha256"),trust.certificate_sha256)) {
        cJSON_Delete(root);return BackupProvisionStatus::WrongServer;
    }
    auto* receipt=cJSON_CreateObject();
    bool valid=receipt&&add(receipt,"controller_id",cJSON_CreateString(controller))&&
        add(receipt,"service_id",cJSON_CreateString(str(root,"service_id")))&&
        add(receipt,"station_id",cJSON_CreateNumber(station))&&add(receipt,"token",cJSON_CreateString(str(root,"token")));
    char* encoded=valid?cJSON_PrintUnformatted(receipt):nullptr;
    if(encoded&&std::strlen(encoded)<sizeof out.receipt) {
        out.identity.station_id=station;std::strcpy(out.identity.controller_id,controller);std::strcpy(out.receipt,encoded);
    } else valid=false;
    cJSON_free(encoded);cJSON_Delete(receipt);cJSON_Delete(root);
    return valid?BackupProvisionStatus::Ready:BackupProvisionStatus::CorruptReceipt;
}
void attach_backup_release_lookup(BackupReleaseLookup lookup) {
    release_lookup=lookup;w3_backup_runtime_provisioning_updated();
}
BackupProvisionStatus resolve_backup_profile(W3BackupIdentity& identity) {
    const auto* desc=esp_app_get_description();
    if(!desc||desc->magic_word!=ESP_APP_DESC_MAGIC_WORD) return BackupProvisionStatus::RuntimeElfUnavailable;
    unsigned nonzero=0,not_ff=0;char elf[65]{};constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<32;++i) {
        uint8_t b=desc->app_elf_sha256[i];nonzero|=b;not_ff|=b^255u;
        elf[2*i]=digits[b>>4];elf[2*i+1]=digits[b&15];
    }
    if(!nonzero||!not_ff) return BackupProvisionStatus::RuntimeElfUnavailable;
    BackupReleaseProfile profile{};
    if(!release_lookup||!release_lookup(elf,profile)) return BackupProvisionStatus::MissingReleaseBinding;
    // The lookup MUST come from an already authenticated/approved release source.
    // Matching ELF is necessary; it is NOT authentication of an arbitrary mapping.
    if(!std::memchr(profile.linked_elf_sha256,0,65)||!std::memchr(profile.image_sha256,0,65)||
       !std::memchr(profile.version,0,65)||!eq(elf,profile.linked_elf_sha256)||
       !hex(profile.image_sha256,64)||!label(profile.version,1,true)||!profile.nvs_schema)
        return BackupProvisionStatus::InvalidReleaseBinding;
    std::strcpy(identity.firmware_sha256,profile.image_sha256);std::strcpy(identity.firmware_version,profile.version);
    identity.nvs_schema=profile.nvs_schema;return BackupProvisionStatus::Ready;
}
const char* backup_provision_status_name(BackupProvisionStatus s) {
    switch(s) {
        case BackupProvisionStatus::Ready:return "PROVISIONING_READY_FOR_REMOTE_CHECK";
        case BackupProvisionStatus::MissingReceipt:return "BACKUP_RECEIPT_MISSING";
        case BackupProvisionStatus::CorruptReceipt:return "BACKUP_RECEIPT_CORRUPT";
        case BackupProvisionStatus::WrongServer:return "BACKUP_SERVER_MISMATCH";
        case BackupProvisionStatus::StorageUnavailable:return "BACKUP_PROVISION_STORAGE_UNAVAILABLE";
        case BackupProvisionStatus::RuntimeElfUnavailable:return "RUNNING_ELF_ID_UNAVAILABLE";
        case BackupProvisionStatus::MissingReleaseBinding:return "PROFILE_RELEASE_BINDING_MISSING";
        case BackupProvisionStatus::InvalidReleaseBinding:return "PROFILE_RELEASE_BINDING_INVALID";
    }
    return "PROVISIONING_REFUSED";
}
}
