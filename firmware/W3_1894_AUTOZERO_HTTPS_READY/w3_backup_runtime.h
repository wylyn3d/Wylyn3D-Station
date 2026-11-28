#pragma once
#include "w3_background_network.h"
#include "w3_backup_app_export.h"
#include "w3_backup_application_archive.h"
struct W3BackupConfig {
    bool enabled;
    const char* origin;       // user's own HTTPS server origin, no trailing slash
    const char* station_token; // separate Backup pairing, NEVER the legacy Bridge token
    const char* service_id;
    const char* certificate_sha256;
    const char* ca_pem;       // dedicated user Backup CA, immutable for this boot
};
// Import the EXISTING /v1/pairings/{id}/redeem response, with locally approved
// identity and server trust already configured. Not a Bridge-token conversion.
// RAM only, before begin(); remote authorization is rechecked by authenticated
// job/status requests before data preparation. No NVS write or auto enrollment.
bool w3_backup_runtime_install_pairing(const char* receipt_json,const W3BackupIdentity& expected);
// Existing pairing module notifies a changed logical receipt/profile source.
// app_task only. Startup still validates the stored record and actual ELF link.
void w3_backup_runtime_provisioning_updated();
void w3_backup_runtime_begin(); // app_task, logical receipt + cached profile; no HTTP
void w3_backup_runtime_poll();  // app_task, handles worker shutdown, no HTTP
bool w3_backup_runtime_service(); // idle slot: bounded provisioning HTTPS, then async client enqueue
bool w3_backup_runtime_consume(const W3BgResult&); // before legacy Bridge dispatch
const char* w3_backup_runtime_status();
unsigned w3_backup_runtime_synthetic_exports();
size_t w3_backup_runtime_prepared_bytes();
bool w3_backup_runtime_enabled();
const W3BackupConfig& w3_backup_runtime_trust(); // trusted app-task provisioning only
bool w3_backup_runtime_needs_network(); // TLS clock bootstrap also before profile fetch
// Register once from app_task before post-boot start. A bound authenticated
// request prepares the LOCAL R6 snapshot/archive; ESP32 egress remains closed.
void w3_backup_runtime_register_application_reader(w3backup::AppSettingsReader);
const w3backup::AppSettingsExport& w3_backup_runtime_application_preview();
bool w3_backup_origin_valid(const char*);
bool w3_backup_url_valid(const char* origin,const char* url,W3BgKind);
#if defined(P28J_BACKUP_ARDUINO_SHIMS)
#if defined(__XTENSA__) || defined(ESP_PLATFORM)
#error "P28J_BACKUP_ARDUINO_SHIMS is host-test-only"
#endif
void w3_backup_runtime_test_config(const W3BackupConfig&);
void w3_backup_runtime_test_target_gate();
#endif
