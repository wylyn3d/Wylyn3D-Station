#include "w3_background_network.h"
#include "w3_tls_trust_store.h"
#include "w3_bridge_runtime.h"
#include "w3_backup_runtime.h"
#include <HTTPClient.h>
#include "w3_backup_pinned_tls.h"
#include "w3_serial_http_client.h"
#include <WiFi.h>
#include <time.h>
#include <freertos/FreeRTOS.h>
#include <freertos/queue.h>
#include <freertos/task.h>
#include <string.h>
#include <stdlib.h>
#include <atomic>
#include <new>
#include <esp_heap_caps.h>

namespace {
struct Request {
    W3BgKind kind;
    uint32_t epoch;
    char url[208];
    char token[65];
    char payload[256];
    char push_token[65];
    char peer_pin[65];
    const uint8_t* immutable_body;
    size_t body_length;
    const char* ca_pem;
};

static QueueHandle_t requests = nullptr;
static QueueHandle_t responses = nullptr;
static std::atomic<TaskHandle_t> worker_handle{nullptr};
static bool initialized = false;
static bool request_pending = false; // app_task only, includes result not yet consumed
static std::atomic<bool> stop_requested{false};
// Set only while no worker task exists. No implicit fallback to a new TLS
// socket while in the shared mode.
static std::atomic<bool> shared_tls_mode{false};
static W3BgSharedTlsHandler shared_tls_handler=nullptr;
// P5 : le snapshot JSON n'a pas besoin de RAM DMA/interne.
// Allouer la copie de 4 KiB en PSRAM AVANT de lancer le worker TLS.
static W3BgResult* result_storage = nullptr;

// HTTPClient calls this virtual overload BEFORE transmitting any HTTP headers.
// Each reconnect is pinned as well; redirects are explicitly disabled below.


static void worker(void*) {
    Request req;
    while (true) {
        // P3 : cooperative shutdown, never delete a task during TLS/HTTP.
        if (stop_requested.load()) break;
        if (xQueueReceive(requests, &req, pdMS_TO_TICKS(100)) != pdTRUE)
            continue;
        // A waiting, not-yet-executed read-only job may be discarded.
        if (stop_requested.load()) break;
        W3BgResult* result=result_storage;
        memset(result, 0, sizeof(*result));
        result->kind=req.kind;
        result->epoch=req.epoch;
        memcpy(result->url, req.url, sizeof(result->url));
        uint32_t started=millis();
        int code=-1;
        // P23: the entire request runs on the existing verified socket.
        result->code=-1; // callback refusal can never become a false HTTP 0
        // Absolutely NO second handshake and NO fallback if the context
        // becomes unsafe while this queued job is waiting.
        if (shared_tls_mode.load(std::memory_order_acquire)) {
            if (req.kind<=W3_BG_DUAL && shared_tls_handler)
                (void)shared_tls_handler(req.kind,req.url,req.token,
                    req.payload,req.push_token,result);
            else result->code=-1;
            result->duration_ms=millis()-started;
            if (result->code < 0) {
                result->internal_free=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
                result->internal_largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
                result->wifi_status=(int)WiFi.status();
            }
            xQueueSend(responses,&result,pdMS_TO_TICKS(1500));
            continue;
        }
        // P18: ordinary standalone TLS used only when no shared socket.
        const bool backup=req.kind>=W3_BG_BACKUP_POLL&&req.kind<=W3_BG_BACKUP_UPLOAD;
        BackupPinnedTLS ssl(req.peer_pin);
        W3SerialHTTPClient http;
        http.setConnectTimeout(3000);
        http.setTimeout(4500);
        http.setReuse(false);
        // FIX-N: never follow an HTTP redirect which might forward the
        // bearer token or scale push token to a different origin.
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        const bool tls = strncmp(req.url,"https://",8)==0;
        bool begun = false;
        // Meme CA et meme garde d'horloge que le transport synchrone.
        // Aucune voie insecure, aucun fallback HTTP.
        const char* ca=backup?req.ca_pem:w3_tls_trust_ca_pem();
        if (tls && ca && ca[0] && time(nullptr)>=1760000000) {
            ssl.setCACert(ca);
            ssl.setHandshakeTimeout(12);
            begun = http.begin(ssl, String(req.url));
        } else if (!backup && !tls && strncmp(req.url,"http://",7)==0 &&
                   w3_bridge_url_allowed(String(req.url)))
            begun = http.begin(req.url);
        if (begun) {
            if (req.token[0])
                http.addHeader("Authorization",String("Bearer ")+req.token);
            if(req.kind==W3_BG_BACKUP_UPLOAD) {
                http.addHeader("Content-Type","application/octet-stream");
                code=http.POST(const_cast<uint8_t*>(req.immutable_body),req.body_length);
            } else if (req.kind==W3_BG_LIVE) {
                http.addHeader("Content-Type","application/json");
                if (req.push_token[0])
                    http.addHeader("X-W3-Scale-Token", req.push_token);
                code=http.POST((uint8_t*)req.payload,strlen(req.payload));
            } else {
                code=http.GET();
            }
            if (code<0 && tls && req.kind==W3_BG_HEALTH) {
                char ssl_detail[160]={0};
                const int ssl_code=ssl.lastError(ssl_detail,sizeof(ssl_detail));
                Serial.printf("[W3 P18] BG-HEALTH SSL code=%d info=%s int_free=%u largest=%u\n",
                    ssl_code,ssl_detail[0]?ssl_detail:"(aucun detail)",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            }
            if (code==200 && req.kind!=W3_BG_HEALTH && req.kind!=W3_BG_LIVE) {
                if(backup) {
                    const int n=http.getSize();
                    if(n<=0||size_t(n)>=sizeof result->body) code=-413;
                    else {
                        size_t got=http.getStream().readBytes(reinterpret_cast<uint8_t*>(result->body),size_t(n));
                        if(got!=size_t(n)||memchr(result->body,0,size_t(n))) code=-400;
                        else result->body[n]=0;
                    }
                } else {
                    const String body=http.getString();
                    if (body.length() >= sizeof(result->body)) code=-413;
                    else memcpy(result->body,body.c_str(),body.length()+1);
                }
            }
            http.end();
        }
        // P17 : une seule sonde TCP peu frequente APRES fermeture HTTPS.
        // Le port est celui de l'URL HTTPS configuree, pas le port Bridge HTTP.
        // Pas de nouveau TLS, pas de POST, aucune modification d'etat serveur.
        if (code==-1 && req.kind==W3_BG_HEALTH && WiFi.status()==WL_CONNECTED) {
            static uint32_t last_probe_ms=0;
            const uint32_t now=millis();
            if (!last_probe_ms || (uint32_t)(now-last_probe_ms)>=15000UL) {
                last_probe_ms=now;
                uint32_t tcp_ms=0;
                const int tcp=w3_bridge_tcp_probe(req.url, tcp_ms);
                Serial.printf("[W3 P17] bg-health HTTPS=-1 TCP=%d t=%lums int_free=%u largest=%u\n",
                    tcp,(unsigned long)tcp_ms,
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            }
        }
        result->code=code;
        result->duration_ms=millis()-started;
        if (code < 0) {
            result->internal_free=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            result->internal_largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            result->wifi_status=(int)WiFi.status();
        }
        // File de pointeurs : aucune copie de 4 Ko sur la pile FreeRTOS.
        // Never hold the worker stack indefinitely on a full result queue.
        xQueueSend(responses,&result,pdMS_TO_TICKS(1500));
    }
    worker_handle.store(nullptr);
    stop_requested.store(false);
    // P16: le worker IDLE emploie la meme politique de pile PSRAM que le
    // catalogue P14. La suppression doit utiliser l'API correspondant a la
    // methode de creation, sous peine de corrompre le tas FreeRTOS.
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    vTaskDeleteWithCaps(nullptr);
#else
    vTaskDelete(nullptr);
#endif
}
} // namespace

void w3_bg_set_shared_tls_handler(W3BgSharedTlsHandler handler) {
    if (!worker_handle.load()) shared_tls_handler=handler;
}

bool w3_bg_is_shared() {
    return shared_tls_mode.load(std::memory_order_acquire) && w3_bg_active();
}

static bool w3_bg_begin_mode(bool share_socket) {
    if (share_socket && !shared_tls_handler) return false;
#if !defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) || !CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    // With only 7 KiB contiguous heap, a 10 KiB internal task stack is unsafe.
    if (share_socket) return false;
#endif
    if (worker_handle.load() || stop_requested.load())
        return worker_handle.load() != nullptr && !stop_requested.load();
    if (!initialized) {
        requests=xQueueCreate(1,sizeof(Request));
        responses=xQueueCreate(1,sizeof(W3BgResult*));
        if (!requests || !responses) return false;
        initialized=true;
    }
    // P5 : si la PSRAM est indisponible, pas de worker susceptible de
    // prendre les derniers blocs TLS internes. Le fallback reste local.
    if (!result_storage) {
        void* mem=heap_caps_malloc(sizeof(W3BgResult),
            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (!mem) return false;
        result_storage=new (mem) W3BgResult();
    }
    // Restart only when the previous task has ended, never on a live queue.
    shared_tls_mode.store(share_socket,std::memory_order_release);
    xQueueReset(requests);
    xQueueReset(responses);
    request_pending=false;
    TaskHandle_t created=nullptr;
    // P16: anciennement 10 KiB pris en RAM INTERNE. Sur P15, le plus gros
    // bloc (31732 octets) reste sous le seuil 33000 apres le catalogue,
    // empechant DEFINITIVEMENT la reprise des sondes HTTPS.
    // Sous IDF/Arduino avec piles externes autorisees, pile en PSRAM comme
    // w3_catalog_p14 (verifie sur le Waveshare reel en P14/P15).
    // Conserver le repli d'origine sur les compilations sans cette capacite.
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    const bool stack_psram=true;
    const BaseType_t ok=xTaskCreatePinnedToCoreWithCaps(
        worker,"w3_https_bg",10240,nullptr,1,&created,1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    const bool stack_psram=false;
    const BaseType_t ok=xTaskCreatePinnedToCore(
        worker,"w3_https_bg",10240,nullptr,1,&created,1);
#endif
    if (ok==pdPASS) worker_handle.store(created);
    Serial.printf("[W3 P16] bg-task pile=%s rc=%d int_free=%u largest=%u psram_free=%u\n",
        stack_psram ? "PSRAM-10240" : "INTERNE-10240",(int)ok,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    if (ok!=pdPASS) shared_tls_mode.store(false,std::memory_order_release);
    return ok==pdPASS;
}

bool w3_bg_begin() { return w3_bg_begin_mode(false); }
bool w3_bg_begin_shared() { return w3_bg_begin_mode(true); }

bool w3_bg_ready() { return worker_handle.load()!=nullptr && !stop_requested.load(); }

bool w3_bg_active() { return worker_handle.load()!=nullptr; }
bool w3_bg_has_pending() {return request_pending;}

void w3_bg_stop_async() {
    if (worker_handle.load()) stop_requested.store(true);
}

bool w3_bg_submit(W3BgKind kind,uint32_t epoch,const String& url,
                  const String& token,const String& payload,const String& push_token) {
    if (!w3_bg_ready() || request_pending || kind>W3_BG_DUAL || !w3_bridge_url_allowed(url) ||
        url.length()>=208 || token.length()>=65 ||
        payload.length()>=256 || push_token.length()>=65) return false;
    Request job={};
    job.kind=kind;
    job.epoch=epoch;
    memcpy(job.url,url.c_str(),url.length()+1);
    memcpy(job.token,token.c_str(),token.length()+1);
    memcpy(job.payload,payload.c_str(),payload.length()+1);
    memcpy(job.push_token,push_token.c_str(),push_token.length()+1);
    if(xQueueSend(requests,&job,0)!=pdTRUE) return false;
    request_pending=true;return true;
}

bool w3_bg_submit_backup(W3BgKind kind,uint32_t epoch,const char* url,const char* origin,
                        const char* token,const char* pin,const char* ca,const uint8_t* body,size_t length) {
    // Backup uses a different pinned identity, NEVER the Bridge catalogue TLS.
    if(w3_bg_is_shared()||!w3_bg_ready()||request_pending||!w3_backup_url_valid(origin,url,kind)||strlen(url)>=208||
       !token||strlen(token)!=43||!pin||strlen(pin)!=64||!ca||!ca[0]||length>16384||
       (kind==W3_BG_BACKUP_UPLOAD?(!body||length<12):(body||length))) return false;
    Request job{};job.kind=kind;job.epoch=epoch;
    strcpy(job.url,url);strcpy(job.token,token);strcpy(job.peer_pin,pin);
    job.immutable_body=body;job.body_length=length;
    job.ca_pem=ca;
    if(xQueueSend(requests,&job,0)!=pdTRUE) return false;
    request_pending=true;return true;
}

W3BgResult* w3_bg_receive() {
    if (!w3_bg_ready()) return nullptr;
    W3BgResult* result=nullptr;
    if(xQueueReceive(responses,&result,0)!=pdTRUE) return nullptr;
    request_pending=false;return result;
}

void w3_bg_release(W3BgResult* result) { (void)result; /* static BSS */ }

const char* w3_bg_name(W3BgKind kind) {
    switch(kind) {
        case W3_BG_HEALTH: return "health";
        case W3_BG_LIVE: return "live";
        case W3_BG_SYNC: return "sync";
        case W3_BG_DIRTY: return "dirty";
        case W3_BG_DUAL: return "dual";
        case W3_BG_BACKUP_POLL:return "backup-poll";
        case W3_BG_BACKUP_STATUS:return "backup-status";
        case W3_BG_BACKUP_UPLOAD:return "backup-upload";
    }
    return "unknown";
}
