#include "w3_backup_runtime.h"
#include "w3_backup_client.h"
#include "w3_station_pair_client.h"
#include <esp_random.h>
#include <WiFi.h>
#include <mbedtls/sha256.h>
#include <cJSON.h>
#include <cstring>
#include <cstdio>
#include <cmath>
#include <new>
#if __has_include("w3_backup_server_local.h")
#include "w3_backup_server_local.h"
#else
#define W3_BACKUP_ENABLED false
#define W3_BACKUP_ORIGIN ""
#define W3_BACKUP_STATION_TOKEN ""
#define W3_BACKUP_SERVICE_ID ""
#define W3_BACKUP_CERTIFICATE_SHA256 ""
#define W3_BACKUP_CA_PEM ""
#endif
#ifndef W3_BACKUP_ENABLED
#ifdef W3_BACKUP_SYNTHETIC_ENABLED
#define W3_BACKUP_ENABLED W3_BACKUP_SYNTHETIC_ENABLED
#else
#define W3_BACKUP_ENABLED false
#endif
#endif
namespace {
using namespace w3backup;
W3BackupConfig config{W3_BACKUP_ENABLED,W3_BACKUP_ORIGIN,nullptr,W3_BACKUP_SERVICE_ID,W3_BACKUP_CERTIFICATE_SHA256,W3_BACKUP_CA_PEM};
bool hex(const char* s,size_t n) {
    if(!s||std::strlen(s)!=n) return false;
    for(size_t i=0;i<n;++i) if(!((s[i]>='0'&&s[i]<='9')||(s[i]>='a'&&s[i]<='f'))) return false;
    return true;
}
AppSettingsReader application_reader=nullptr;
AppSettingsExport application_preview;
ApplicationArchive source(application_preview);
char paired_token[44]{};
W3BackupIdentity identity{}; // loaded from logical provisioning, never from declared-header defaults
static_assert(!kApplicationBackupDeliveryAllowed,"Application delivery must remain closed in MVP-R7");
BackupBinding binding{};BackupJob job{};
alignas(BackupClient) uint8_t client_storage[sizeof(BackupClient)]{};
BackupClient* client=nullptr;
enum Phase {Poll,Status,Upload,Blocked};Phase phase=Blocked;
bool begun=false,configured=false,pending=false,have_job=false;
bool provisioning_dirty=false;
uint32_t epoch=0,due=0;W3BgKind expected=W3_BG_BACKUP_POLL;
char expected_url[208]{};const char* info="DISABLED";

const cJSON* field(const cJSON* p,const char* key) {return cJSON_GetObjectItemCaseSensitive(p,key);}
const char* str(const cJSON* p,const char* key) {
    const auto* n=field(p,key);return cJSON_IsString(n)?n->valuestring:nullptr;
}
bool eq(const char* a,const char* b) {return a&&b&&std::strcmp(a,b)==0;}
bool copy(char* out,size_t cap,const char* s) {
    if(!s||std::strlen(s)>=cap) return false;
    std::strcpy(out,s);return true;
}
bool number(const cJSON* obj,const char* key,uint32_t expected_value) {
    const auto* n=field(obj,key);return cJSON_IsNumber(n)&&n->valuedouble==double(expected_value);
}
// Bound nesting BEFORE cJSON allocates/parses; reject duplicate object keys.
bool precheck(const char* s) {
    size_t n=std::strlen(s);if(!n||n>=4096||std::strstr(s,"\\u0000")) return false;
    int depth=0;bool quoted=false,escaped=false;
    for(size_t i=0;i<n;++i) {
        char c=s[i];if(quoted) {if(escaped) escaped=false;else if(c=='\\') escaped=true;else if(c=='"') quoted=false;}
        else if(c=='"') quoted=true;
        else if(c=='{'||c=='[') {if(++depth>8) return false;}
        else if(c=='}'||c==']') {if(--depth<0) return false;}
    }return !quoted&&depth==0;
}
bool unique(const cJSON* n,unsigned depth=0) {
    if(!n||depth>8) return false;
    if(!cJSON_IsObject(n)&&!cJSON_IsArray(n)) return true;
    unsigned count=0;
    for(const cJSON* p=n->child;p;p=p->next) {
        if(++count>32||!unique(p,depth+1)) return false;
        if(cJSON_IsObject(n)) for(const cJSON* q=p->next;q;q=q->next) if(p->string&&q->string&&eq(p->string,q->string)) return false;
    }return true;
}
bool parse_job(const cJSON* n,BackupJob& out) {
    if(!cJSON_IsObject(n)||cJSON_GetArraySize(n)!=9||!eq(str(n,"archive_id"),str(n,"request_id"))||
       !hex(str(n,"archive_id"),32)||!number(n,"station_id",binding.station)||
       !eq(str(n,"controller_id"),binding.controller)||!eq(str(n,"service_id"),config.service_id)||
       !eq(str(n,"source_layout"),binding.layout)||!cJSON_IsFalse(field(n,"execution_allowed"))) return false;
    const auto* fw=field(n,"source_firmware");
    if(!cJSON_IsObject(fw)||cJSON_GetArraySize(fw)!=4||!eq(str(fw,"version"),identity.firmware_version)||
       !eq(str(fw,"app_sha256"),identity.firmware_sha256)||
       !eq(str(fw,"chip"),"esp32s3")||!number(fw,"nvs_schema",identity.nvs_schema)) return false;
    const auto* entries=field(n,"required_entries");if(!cJSON_IsArray(entries)) return false;
    uint32_t mask=0;const char* names[]={"nvs","ffat","settings","calibration","nfc_journal","hw1_journal"};
    for(const auto* p=entries->child;p;p=p->next) {
        if(!cJSON_IsString(p)) return false;
        unsigned i=0;for(;i<6&&!eq(p->valuestring,names[i]);++i) {}
        if(i==6||(mask&(1u<<i))) return false;
        mask|=1u<<i;
    }
    if(!mask||(mask&~28u)) return false;
    out=BackupJob{};out.binding=binding;out.required_entries=mask;
    return copy(out.archive,sizeof out.archive,str(n,"archive_id"));
}
bool accept_receipt(const cJSON* r) {
    return cJSON_IsObject(r)&&eq(str(r,"archive_id"),job.archive)&&number(r,"station_id",binding.station)&&
        eq(str(r,"controller_id"),binding.controller)&&eq(str(r,"server_id"),binding.service)&&
        hex(str(r,"wire_sha256"),64)&&client->receipt(job,str(r,"wire_sha256"));
}
void blocked(const char* why) {if(client) client->cancel();phase=Blocked;info=why;}
}

bool w3_backup_origin_valid(const char* s) {
    if(!s||std::strncmp(s,"https://",8)!=0||std::strlen(s)>120||!s[8]) return false;
    for(size_t i=8;s[i];++i) if(!((s[i]>='a'&&s[i]<='z')||(s[i]>='A'&&s[i]<='Z')||
        (s[i]>='0'&&s[i]<='9')||s[i]=='.'||s[i]=='-'||s[i]==':')) return false;
    return true;
}
bool w3_backup_url_valid(const char* origin,const char* url,W3BgKind kind) {
    if(!w3_backup_origin_valid(origin)||!url||std::strncmp(origin,url,std::strlen(origin))!=0) return false;
    const char* path=url+std::strlen(origin);
    if(kind==W3_BG_BACKUP_POLL) return eq(path,"/v1/backup-requests/next");
    if(kind==W3_BG_BACKUP_UPLOAD) return eq(path,"/v1/backups");
    const char* prefix="/v1/backup-requests/";
    return kind==W3_BG_BACKUP_STATUS&&std::strncmp(path,prefix,std::strlen(prefix))==0&&hex(path+std::strlen(prefix),32);
}
bool w3_backup_runtime_install_pairing(const char* raw,const W3BackupIdentity& expected_identity) {
    if(begun) return false;
    std::memset(paired_token,0,sizeof paired_token);
    if(!expected_identity.station_id || !std::memchr(expected_identity.controller_id,0,sizeof expected_identity.controller_id) ||
       !raw || !precheck(raw)) return false;
    const char* end=nullptr; cJSON* root=cJSON_ParseWithLengthOpts(raw,std::strlen(raw)+1,&end,1);
    bool valid=root && cJSON_IsObject(root) && unique(root) && cJSON_GetArraySize(root)==4 &&
        number(root,"station_id",expected_identity.station_id) &&
        eq(str(root,"controller_id"),expected_identity.controller_id) &&
        hex(config.service_id,32) && eq(str(root,"service_id"),config.service_id);
    const char* token=valid?str(root,"token"):nullptr;
    valid=valid && token && std::strlen(token)==43;
    if(valid) for(size_t i=0;i<43;++i) {
        char c=token[i];if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_')) {valid=false;break;}
    }
    if(valid) {
        identity=expected_identity;std::strcpy(paired_token,token);config.station_token=paired_token;
    }
    cJSON_Delete(root);return valid;
}
void w3_backup_runtime_begin() {
    if(begun) return;
    if(!config.enabled) return;
    provisioning_dirty=false;
    // Single provisioning path: existing pairing module's logical record,
    // then a qualified release lookup linked to the actual SDK ELF descriptor.
    // Old R7 private-header/declared profile fields cannot bypass these checks.
    W3Pair::BackupAssociation association;
    auto state=W3Pair::load_backup_association(config,association);
    if(state!=W3Pair::BackupProvisionStatus::Ready) {info=W3Pair::backup_provision_status_name(state);return;}
    state=W3Pair::resolve_backup_profile(association.identity);
    if(state!=W3Pair::BackupProvisionStatus::Ready) {info=W3Pair::backup_provision_status_name(state);return;}
    if(!w3_backup_runtime_install_pairing(association.receipt,association.identity)) {info="BACKUP_RECEIPT_INVALID";return;}
    if(!w3_backup_origin_valid(config.origin)||!hex(config.service_id,32)||!hex(config.certificate_sha256,64)||
       !config.station_token||std::strlen(config.station_token)!=43||!config.ca_pem||!config.ca_pem[0]) {info="CONFIG_MISSING";return;}
    for(size_t i=0;i<43;++i) {char c=config.station_token[i];if(!((c>='A'&&c<='Z')||(c>='a'&&c<='z')||(c>='0'&&c<='9')||c=='-'||c=='_')) {info="CONFIG_INVALID";return;}}
    uint8_t nonce[16]{};esp_fill_random(nonce,sizeof nonce);
    char session[33]{};constexpr char digits[]="0123456789abcdef";
    for(size_t i=0;i<16;++i) {session[2*i]=digits[nonce[i]>>4];session[2*i+1]=digits[nonce[i]&15];}
    std::memset(nonce,0,sizeof nonce);
    if(!source.configure(identity,session,config.service_id)) {info="IDENTITY_INVALID";return;}
    source.reader(application_reader);
    binding.station=identity.station_id;copy(binding.controller,sizeof binding.controller,identity.controller_id);
    copy(binding.service,sizeof binding.service,config.service_id);copy(binding.firmware_profile,sizeof binding.firmware_profile,source.profile());
    copy(binding.layout,sizeof binding.layout,source.layout());
    client=new(client_storage) BackupClient(binding,source);w3_backup_client_attach_synthetic(client);
    begun=true;configured=true;phase=Poll;info="ASSOCIATION_PENDING_REMOTE_CHECK";
}
void w3_backup_runtime_poll() {
    if(!begun&&provisioning_dirty&&config.enabled) {
        w3_backup_runtime_begin();
        if(configured) w3_backup_client_postboot_ready();
    }
    if(configured&&pending&&!w3_bg_active()) {
        // Worker has fully stopped: its payload pointer is no longer in use.
        pending=false;client->network_error();phase=have_job?Status:Poll;due=millis()+5000;info="RETRY_STATUS";
    }
}
bool w3_backup_runtime_service() {
    if(!configured) return W3Pair::service_backup_profile();
    if(!configured||phase==Blocked||pending||!w3_bg_ready()||w3_bg_has_pending()||WiFi.status()!=WL_CONNECTED) return false;
    uint32_t now=millis();if(due&&int32_t(now-due)<0) return false;
    const uint8_t* body=nullptr;size_t length=0;W3BgKind kind=W3_BG_BACKUP_POLL;
    char url[208]{};
    if(phase==Poll) std::snprintf(url,sizeof url,"%s/v1/backup-requests/next",config.origin);
    else if(phase==Status) {kind=W3_BG_BACKUP_STATUS;std::snprintf(url,sizeof url,"%s/v1/backup-requests/%s",config.origin,job.archive);}
    else {
        if(client->state()==ClientState::Paused&&client->offer(job)!=ClientReason::None) {blocked("RETRY_REFUSED");return false;}
        if(client->state()==ClientState::Preparing) return false;
        if(client->state()!=ClientState::Ready) {blocked("EXPORT_REFUSED");return false;}
        if(!source.synthetic()) {phase=Blocked;info="APPLICATION_DELIVERY_CLOSED";return false;}
        // Advance the existing C++ stream locally; the worker receives only a
        // stable immutable byte snapshot, never the client/source object.
        uint8_t chunk[BackupClient::kChunk];size_t n=0,total=0;
        while(client->read_chunk(chunk,sizeof chunk,n)) total+=n;
        if(total!=client->length()||client->state()!=ClientState::AwaitingReceipt) {blocked("EXPORT_READ_ERROR");return false;}
        kind=W3_BG_BACKUP_UPLOAD;std::snprintf(url,sizeof url,"%s/v1/backups",config.origin);
        body=source.data();length=client->length();
    }
    if(!w3_bg_submit_backup(kind,epoch+1,url,config.origin,config.station_token,config.certificate_sha256,config.ca_pem,body,length)) {
        if(kind==W3_BG_BACKUP_UPLOAD) {client->network_error();phase=Status;}
        return false;
    }
    ++epoch;expected=kind;std::strcpy(expected_url,url);pending=true;info="HTTPS_PENDING";return true;
}
bool w3_backup_runtime_consume(const W3BgResult& result) {
    if(result.kind<W3_BG_BACKUP_POLL||result.kind>W3_BG_BACKUP_UPLOAD) return false;
    if(!configured||!pending||result.epoch!=epoch||result.kind!=expected||!eq(result.url,expected_url)) return true;
    pending=false;due=millis()+5000;
    if(result.code!=200) {
        if(have_job) client->network_error();
        phase=have_job?Status:Poll;info="HTTPS_ERROR";
        if(result.code==401||result.code==403||result.code==409) blocked("SERVER_REFUSED");
        return true;
    }
    if(!precheck(result.body)) {blocked("INVALID_JSON");return true;}
    const char* end=nullptr;
    cJSON* root=cJSON_ParseWithLengthOpts(result.body,std::strlen(result.body)+1,&end,1);
    if(!root||!cJSON_IsObject(root)||!unique(root)) {cJSON_Delete(root);blocked("INVALID_JSON");return true;}
    if(expected==W3_BG_BACKUP_POLL) {
        const auto* request=field(root,"request");
        if(cJSON_GetArraySize(root)!=1) blocked("INVALID_JOB");
        else if(cJSON_IsNull(request)) {phase=Poll;info="IDLE";}
        else {
            BackupJob candidate{};
            if(!parse_job(request,candidate)) blocked("JOB_REFUSED");
            else {
                // No capture yet: recheck active association, user consent and
                // cancellation using the existing authenticated status endpoint.
                job=candidate;have_job=true;phase=Status;due=0;info="CHECKING_USER_REQUEST";
            }
        }
    } else if(expected==W3_BG_BACKUP_STATUS) {
        const char* state=str(root,"state");
        if(!cJSON_IsFalse(field(root,"execution_allowed"))) blocked("INVALID_STATUS");
        else if(eq(state,"CANCELLED")||eq(state,"EXPIRED")) {client->cancel();have_job=false;phase=Poll;info="CANCELLED";}
        else if(eq(state,"WAITING_FOR_STATION")) {
            if(client->offer(job)!=ClientReason::None) blocked("JOB_REFUSED");
            else {phase=Upload;due=0;info="PREPARING_ASSOCIATED_DATA";}
        }
        else if(eq(state,"BACKUP_VERIFIED")&&accept_receipt(field(root,"receipt"))) {have_job=false;phase=Poll;info="DELIVERED";}
        else blocked("INVALID_RECEIPT");
    } else if(accept_receipt(root)) {have_job=false;phase=Poll;info="DELIVERED";}
    else blocked("INVALID_RECEIPT");
    cJSON_Delete(root);return true;
}
const char* w3_backup_runtime_status() {return info;}
unsigned w3_backup_runtime_synthetic_exports() {return source.captures();}
size_t w3_backup_runtime_prepared_bytes() {return source.size();}
bool w3_backup_runtime_enabled() {return configured;}
const W3BackupConfig& w3_backup_runtime_trust() {return config;}
bool w3_backup_runtime_needs_network() {return config.enabled;}
void w3_backup_runtime_provisioning_updated() {if(!begun) provisioning_dirty=true;}
void w3_backup_runtime_register_application_reader(w3backup::AppSettingsReader reader) {
    if(!begun) {application_reader=reader;source.reader(reader);}
}
const w3backup::AppSettingsExport& w3_backup_runtime_application_preview() {return application_preview;}
#if defined(P28J_BACKUP_ARDUINO_SHIMS)
void w3_backup_runtime_test_config(const W3BackupConfig& value) {if(!begun) config=value;}
void w3_backup_runtime_test_target_gate() {source.force_target_gate();}
#endif
