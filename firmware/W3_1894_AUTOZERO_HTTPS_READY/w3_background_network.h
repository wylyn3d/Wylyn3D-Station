#pragma once
#include <Arduino.h>

// Messages snapshots. Seule app_task peut soumettre et consommer.
// Le worker n'a aucun acces aux etats de la station et ne peut jamais
// toucher LVGL, PN532, I2C, NVS ou les informations d'une bobine.
enum W3BgKind : uint8_t {
    W3_BG_HEALTH=0, W3_BG_LIVE=1, W3_BG_SYNC=2,
    W3_BG_DIRTY=3, W3_BG_DUAL=4,
    W3_BG_BACKUP_POLL=5, W3_BG_BACKUP_STATUS=6, W3_BG_BACKUP_UPLOAD=7
};

struct W3BgResult {
    W3BgKind kind;
    uint32_t epoch;
    uint32_t duration_ms;
    int code;
    uint32_t internal_free;
    uint32_t internal_largest;
    int wifi_status;
    char url[208];
    char body[4096];
};

// P23: normal BACKGROUND worker may share the CA-verified catalogue socket
// at HOME, instead of starting a second mbedTLS negotiation. The delegate
// is owned by app.cpp and is called ONLY for W3_BG_HEALTH..W3_BG_DUAL.
// It must not touch NVS, LVGL, PN532 or mutable scale state.
using W3BgSharedTlsHandler = bool (*)(W3BgKind kind,
    const char* url,const char* token,const char* payload,
    const char* push_token,W3BgResult* result);
void w3_bg_set_shared_tls_handler(W3BgSharedTlsHandler handler);
bool w3_bg_begin_shared();
bool w3_bg_is_shared();
bool w3_bg_begin();
bool w3_bg_ready();
bool w3_bg_active();  // Task exists, including cooperative shutdown.
bool w3_bg_has_pending(); // app_task admission: one request/result at a time
void w3_bg_stop_async();  // Non-blocking. Join by polling w3_bg_active().
bool w3_bg_submit(W3BgKind kind, uint32_t epoch, const String& url,
                  const String& token, const String& payload,
                  const String& push_token = String());
W3BgResult* w3_bg_receive();  // non bloquant, retourne un objet a liberer
void w3_bg_release(W3BgResult* result);
const char* w3_bg_name(W3BgKind kind);
bool w3_bg_submit_backup(W3BgKind,uint32_t epoch,const char* url,const char* origin,
                        const char* station_token,const char* certificate_sha256,const char* ca_pem,
                        const uint8_t* immutable_body=nullptr,size_t length=0);
