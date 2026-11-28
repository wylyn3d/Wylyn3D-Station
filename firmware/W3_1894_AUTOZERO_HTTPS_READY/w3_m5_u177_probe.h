#pragma once
#include <stdint.h>
#include "w3_u177_gap_snapshot.h"

void w3_m5_u177_probe();
void w3_m5_u177_service();
// Etat d'affichage uniquement, decouple du moteur de transactions NFC.
struct W3M5U177View {
    bool online = false;
    bool valid = false;
    bool stable = false;
    bool tare_ok = false;
    // Tare volontaire sur une charge : affiche le net en local, jamais
    // un zero physique valide pour le stock/NFC.
    bool local_tare_with_load = false;
    bool cal_ok = false;
    bool fault = false;
    int raw = 0;
    int fault_count = 0;
    float weight_g = 0.0f;
    float instant_g = 0.0f;
    float range_g = 0.0f;
    // 0 = aucune lecture confirmee depuis la derniere tare/calibration.
    uint32_t confirmed_ms = 0;
};
void w3_m5_u177_get_view(W3M5U177View& out);
// app_task only, RAM copy; never reads I2C or changes the peripheral.
void w3_m5_u177_backup_gap(W3U177GapObservation& out);
bool w3_m5_u177_consume_changed();
void w3_m5_u177_touch_tare();
// V1.8.89 : interface tactile du protocole V1.8.88 (meme controles RAW/GAP/NVS).
enum class W3U177ZeroAction : uint8_t { Prepare, Load, Confirm, Cancel };
struct W3U177ZeroStatus {
    uint8_t stage = 0;       // 0=inactif, 1=vide, 2=masse, 3=tare en cours
    uint32_t remaining_s = 0;
    char message[160] = {};
};
bool w3_m5_u177_zero_action(W3U177ZeroAction action);
void w3_m5_u177_zero_status(W3U177ZeroStatus& out);

// Reference RAW d'un plateau vide sauvegardee apres une tare MANUELLE validee.
// Sans reference ou en cas de doute : NE PAS deroger au garde-fou classique.
enum class W3U177ZeroMatch : uint8_t { NoReference, Match, Mismatch, ReadError };
W3U177ZeroMatch w3_m5_u177_check_saved_empty_raw(int32_t& delta);
// Assistant tactile de calibration : le GAP n'est ecrit qu'a l'etape finale.
const char* w3_m5_u177_cal_last_error();
bool w3_m5_u177_cal_tare();
bool w3_m5_u177_cal_measure(float reference_g, float& measured_g, float& old_gap, float& proposed_gap);
bool w3_m5_u177_cal_apply(float reference_g, float old_gap, float proposed_gap, float& verified_weight_g);

// Calibration asynchrone : aucune acquisition longue dans le handler tactile.
// 1=tare, 2=mesure de reference, 3=application/verification.
struct W3M5U177CalProgress {
    uint32_t sequence = 0;
    bool busy = false;
    bool finished = false;
    bool success = false;
    uint8_t operation = 0;
    uint8_t collected = 0;
    uint8_t total = 18;
    uint8_t valid = 0;
    float measured_g = 0.0f;
    float old_gap = 0.0f;
    float proposed_gap = 0.0f;
    float verified_g = 0.0f;
    char status[128] = {};
};
bool w3_m5_u177_cal_start_tare(bool saveManualZeroReference = true);
bool w3_m5_u177_cal_start_measure(float reference_g);
bool w3_m5_u177_cal_start_apply(float reference_g, float old_gap, float proposed_gap);
void w3_m5_u177_cal_tick();
void w3_m5_u177_cal_get_progress(W3M5U177CalProgress& out);
bool w3_m5_u177_cal_busy();
