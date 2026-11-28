#include "w3_station_pair_client.h"
#include "w3_backup_runtime.h"
#include "w3_backup_pinned_tls.h"
#include "w3_serial_http_client.h"
#include <WiFi.h>
#include <esp_app_desc.h>
#include <cJSON.h>
#include <cstring>
#include <cmath>
#include <cstdio>
#include <time.h>

namespace W3Pair {
namespace {
const char* handoff="BACKUP_HANDOFF_MISSING";
BackupReleaseProfile remote_profile{};
bool profile_ready=false;
uint32_t next_profile=0;
bool eq(const char* a,const char* b) {return a&&b&&std::strcmp(a,b)==0;}
bool hex(const char* s,size_t n) {
    if(!s||std::strlen(s)!=n) return false;
    for(size_t i=0;i<n;++i) if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return false;
    return true;
}
const cJSON* field(const cJSON* p,const char* key) {return cJSON_GetObjectItemCaseSensitive(p,key);}
const char* str(const cJSON* p,const char* key) {auto* n=field(p,key);return cJSON_IsString(n)?n->valuestring:nullptr;}
bool unique(const cJSON* root) {
    for(auto* a=root->child;a;a=a->next) {
        if(cJSON_IsObject(a)&&!unique(a)) return false;
        for(auto* b=a->next;b;b=b->next) if(eq(a->string,b->string)) return false;
    }
    return true;
}
cJSON* parse(const char* raw) {
    if(!raw||!raw[0]||std::strlen(raw)>2048||std::strstr(raw,"\\u0000")) return nullptr;
    bool quote=false,escape=false;int depth=0;
    for(size_t i=0;raw[i];++i) {
        const char c=raw[i];
        if(quote) {if(escape) escape=false;else if(c=='\\') escape=true;else if(c=='"') quote=false;}
        else if(c=='"') quote=true;
        else if(c=='['||c==']') return nullptr;
        else if(c=='{') {if(++depth>2) return nullptr;}
        else if(c=='}') {if(--depth<0) return nullptr;}
    }
    if(quote||depth) return nullptr;
    auto* root=cJSON_ParseWithLengthOpts(raw,std::strlen(raw)+1,nullptr,1);
    if(!cJSON_IsObject(root)||!unique(root)) {cJSON_Delete(root);return nullptr;}
    return root;
}
bool trust_valid(const W3BackupConfig& trust) {
    return trust.enabled&&w3_backup_origin_valid(trust.origin)&&hex(trust.service_id,32)&&
        hex(trust.certificate_sha256,64)&&trust.ca_pem&&trust.ca_pem[0];
}
// Same CA/pin, serialized HTTP and no-redirect rules as the R7 worker. No
// raw storage/Station I/O, no logs of capabilities, no HTTP fallback.
int request(const char* route,const char* token,const char* body,char (&out)[1025]) {
    const auto& trust=w3_backup_runtime_trust();out[0]=0;
    if(!trust_valid(trust)||WiFi.status()!=WL_CONNECTED||time(nullptr)<1760000000) return -1;
    char url[208]{};
    if(std::snprintf(url,sizeof url,"%s%s",trust.origin,route)>=int(sizeof url)) return -1;
    BackupPinnedTLS ssl(trust.certificate_sha256);ssl.setCACert(trust.ca_pem);ssl.setHandshakeTimeout(12);
    W3SerialHTTPClient http;http.setConnectTimeout(3000);http.setTimeout(4500);
    http.setReuse(false);http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    if(!http.begin(ssl,String(url))) return -1;
    http.addHeader("Accept","application/json");
    if(token) http.addHeader("Authorization",String("Bearer ")+token);
    if(body) http.addHeader("Content-Type","application/json");
    int code=body?http.POST(reinterpret_cast<uint8_t*>(const_cast<char*>(body)),std::strlen(body)):http.GET();
    if(code==200) {
        const int length=http.getSize();
        if(length<=0||length>=int(sizeof out)) code=-413;
        else if(http.getStream().readBytes(reinterpret_cast<uint8_t*>(out),size_t(length))!=size_t(length)||
                std::memchr(out,0,size_t(length))) code=-400;
        else out[length]=0;
    }
    http.end();return code;
}
bool cached_lookup(const char* elf,BackupReleaseProfile& out) {
    if(!profile_ready||!eq(elf,remote_profile.linked_elf_sha256)) return false;
    out=remote_profile;return true;
}
bool running_elf(char (&out)[65]) {
    auto* d=esp_app_get_description();if(!d||d->magic_word!=ESP_APP_DESC_MAGIC_WORD) return false;
    unsigned nz=0,nf=0;constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<32;++i) {const auto b=d->app_elf_sha256[i];nz|=b;nf|=b^255u;out[2*i]=digits[b>>4];out[2*i+1]=digits[b&15];}
    out[64]=0;return nz&&nf;
}
bool copy(char* dst,size_t size,const char* value) {
    if(!value||std::strlen(value)>=size) return false;
    std::strcpy(dst,value);return true;
}
}

bool process_backup_pair_status(const char* raw) {
    if(w3_backup_runtime_enabled()) {handoff="BACKUP_SESSION_ALREADY_ACTIVE";return false;}
    auto* root=parse(raw);const auto* offer=root?field(root,"backup_pairing"):nullptr;
    const auto& trust=w3_backup_runtime_trust();const auto* station=offer?field(offer,"station_id"):nullptr;
    if(!root||!cJSON_IsTrue(field(root,"paired"))||!cJSON_IsObject(offer)||cJSON_GetArraySize(offer)!=5||
       !trust_valid(trust)||!eq(str(offer,"service_id"),trust.service_id)||!hex(str(offer,"pairing_id"),32)||
       !cJSON_IsNumber(station)||station->valuedouble<1||station->valuedouble>4294967295.||
       std::floor(station->valuedouble)!=station->valuedouble) {
        cJSON_Delete(root);handoff="BACKUP_HANDOFF_MISSING_OR_INVALID";return false;
    }
    const char* code=str(offer,"code");const char* controller=str(offer,"controller_id");
    if(!code||std::strlen(code)!=8||!controller||std::strlen(controller)<8||std::strlen(controller)>64) {
        cJSON_Delete(root);handoff="BACKUP_HANDOFF_INVALID";return false;
    }
    for(size_t i=0;i<8;++i) if(code[i]<'0'||code[i]>'9') {cJSON_Delete(root);handoff="BACKUP_HANDOFF_INVALID";return false;}
    for(size_t i=0;controller[i];++i) {
        const char c=controller[i];
        if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='_'||c=='-')) {
            cJSON_Delete(root);handoff="BACKUP_HANDOFF_INVALID";return false;
        }
    }
    char route[96]{},body[224]{},receipt[1025]{};
    std::snprintf(route,sizeof route,"/v1/pairings/%s/redeem",str(offer,"pairing_id"));
    std::snprintf(body,sizeof body,"{\"code\":\"%s\",\"station_id\":%.0f,\"controller_id\":\"%s\"}",code,station->valuedouble,controller);
    const int status=request(route,nullptr,body,receipt);
    const bool saved=status==200&&stage_backup_receipt(receipt,trust,static_cast<uint32_t>(station->valuedouble),controller);
    cJSON_Delete(root);
    handoff=saved?"BACKUP_SERVER_RECEIPT_STORED":"BACKUP_REDEEM_REFUSED_OR_ACK_LOST";
    return saved;
}
const char* backup_handoff_status() {return handoff;}

bool service_backup_profile() {
    const auto& trust=w3_backup_runtime_trust();
    if(!trust_valid(trust)||w3_backup_runtime_enabled()||w3_bg_has_pending()||!w3_bg_ready()) return false;
    const uint32_t now=millis();if(next_profile&&int32_t(now-next_profile)<0) return false;
    BackupAssociation association;
    if(load_backup_association(trust,association)!=BackupProvisionStatus::Ready) return false;
    char elf[65]{};if(!running_elf(elf)) return false;
    next_profile=now+5000;
    auto* receipt=parse(association.receipt);const char* token=receipt?str(receipt,"token"):nullptr;
    char route[112]{},raw[1025]{};
    std::snprintf(route,sizeof route,"/v1/firmware-profiles/%s",elf);
    const int status=token?request(route,token,nullptr,raw):-1;cJSON_Delete(receipt);
    auto* root=status==200?parse(raw):nullptr;
    const auto* profile=root?field(root,"profile"):nullptr;const auto* station=root?field(root,"station_id"):nullptr;
    const auto* schema=profile?field(profile,"nvs_schema"):nullptr;
    BackupReleaseProfile candidate{};
    const bool valid=root&&cJSON_GetArraySize(root)==4&&cJSON_IsNumber(station)&&
        station->valuedouble==association.identity.station_id&&eq(str(root,"controller_id"),association.identity.controller_id)&&
        eq(str(root,"service_id"),trust.service_id)&&cJSON_IsObject(profile)&&cJSON_GetArraySize(profile)==4&&
        eq(str(profile,"linked_elf_sha256"),elf)&&hex(str(profile,"image_sha256"),64)&&
        cJSON_IsNumber(schema)&&schema->valuedouble>=1&&schema->valuedouble<=65535&&std::floor(schema->valuedouble)==schema->valuedouble&&
        copy(candidate.linked_elf_sha256,sizeof candidate.linked_elf_sha256,str(profile,"linked_elf_sha256"))&&
        copy(candidate.image_sha256,sizeof candidate.image_sha256,str(profile,"image_sha256"))&&
        copy(candidate.version,sizeof candidate.version,str(profile,"version"));
    if(valid) {
        candidate.nvs_schema=static_cast<uint16_t>(schema->valuedouble);
        remote_profile=candidate;profile_ready=true;attach_backup_release_lookup(cached_lookup);
        // Existing R8 resolver checks the release version format again before startup.
    }
    cJSON_Delete(root);return true; // network slot consumed, even on a refusal
}
}
