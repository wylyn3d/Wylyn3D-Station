#include "w3_backup_postboot.h" // BACKUP-OTA-R4: post-boot, native admission closed.
#include "w3_backup_runtime.h" // MVP-R3: synthetic backup via the existing idle HTTPS worker.
#include <new>
#include <atomic>
#include <utility>
#include "w3_log.h"
#include <Arduino.h>
#include <esp_random.h>
#include <WiFi.h>
#include <HTTPClient.h>
#include "w3_serial_http_client.h"
#include <NetworkClientSecure.h>
#include "esp_heap_caps.h"
#include <sdkconfig.h>
#include <time.h>
#include "w3_tls_trust_store.h"
#include "ESP_I2S.h"
#include "es8311.h"
#include <math.h>
#include <string.h>
#include <Preferences.h>

#include "lvgl_port.h"
#include "wylyn3d_v03_config.h"
#include "w3_bridge_runtime.h"
#include "w3_setup_serial_status.h"
#include "w3_setup_wifi_usb.h"
#include "w3_setup_wifi_hook.h"
#include "w3_station_pair_client.h"
#include "wylyn3d_v03_ui.h"
#include "wylyn3d_v03_app.h"
#include "w3_nfc.h"
#include "w3_p34_pair_dwell.h" // P34: read-only UID continuity; RF driver unchanged
#include "w3_scale.h"
#include "w3_m5_u177_probe.h"
#include "w3_offline_weight_queue.h"
#include "w3_weight_ack_queue.h"
#include "w3_background_network.h"

#define W3_BRIDGE_HEALTH_URL \
    w3_bridge_url("/api/health")

#define W3_BRIDGE_DUAL_STATUS_URL \
    w3_bridge_url("/api/nfc/dual/status")

#define W3_BRIDGE_DUAL_EVENT_URL \
    w3_bridge_url("/api/nfc/dual/event")

#define W3_BRIDGE_DUAL_WRITE_JOB_BASE_URL \
    w3_bridge_url("/api/nfc/dual/write-job")

#define W3_BRIDGE_DUAL_WRITE_RESULT_URL \
    w3_bridge_url("/api/nfc/dual/write-result")

#define W3_BRIDGE_SYNC_STATUS_URL \
    w3_bridge_url("/api/offline-weight/sync-status")

#define W3_BRIDGE_WEIGHT_DIRTY_URL \
    w3_bridge_url("/api/station/nfc/weight-dirty")

#define W3_BRIDGE_EXISTING_SPOOLS_URL \
    w3_bridge_url("/api/station/spools")

#define W3_BRIDGE_QUEUE_NFC_WRITE_URL \
    w3_bridge_url("/api/spool/queue-nfc-write")

#define W3_BRIDGE_PRODUCT_OPTIONS_URL \
    w3_bridge_url("/api/station/product-options")

#define W3_BRIDGE_PRODUCT_FAVORITE_TOGGLE_URL \
    w3_bridge_url("/api/station/product-favorites/toggle")

#define W3_BRIDGE_PRODUCT_FACET_FAVORITE_TOGGLE_URL \
    w3_bridge_url("/api/station/product-facet-favorites/toggle")

#define W3_BRIDGE_NFC_PROBE_URL \
    w3_bridge_url("/api/station/nfc/probe")

#define W3_BRIDGE_NFC_PROBE_BAMBU_KEYS_BASE_URL \
    w3_bridge_url("/api/station/nfc/probe/bambu-keys")

#define W3_BRIDGE_EXTERNAL_CREATE_URL \
    w3_bridge_url("/api/station/nfc/external-create")

#define W3_BRIDGE_NFC_SESSION_START_URL \
    w3_bridge_url("/api/station/nfc/session/start")

#define W3_BRIDGE_SPOOL_IDENTIFY_URL \
    w3_bridge_url("/api/spool/identify")

#define W3_BRIDGE_TAG_RELEASE_URL \
    w3_bridge_url("/api/tags/release")





namespace {


static TaskHandle_t app_task_handle = nullptr;
// Last validated server response only; never a complete or portable NFC DB.
static w3backup::NfcAssociationHint w3_backup_last_nfc_hint;
static String w3_backup_hint_bridge; // scope check only; never serialized
static uint32_t w3_p3_last_stop_ms = 0; // declare early: preflight must wait for stack reclamation
static bool w3_p3_stop_announced = false;
// P6: timings for creation, not state used to authorize NFC writing.
static uint32_t w3_p6_create_opened_ms = 0;
static uint32_t w3_p6_create_confirm_ms = 0;
static bool w3_p6_create_done_logged = false;

// WYLYN3D_AUDIO_ES8311_V1
// Waveshare ESP32-S3-Touch-LCD-3.5B
// ES8311 : I2C interne SDA=8 / SCL=7
// I2S    : MCLK=44 BCLK=13 LRCK=15 DOUT=16 DIN=14
static I2SClass w3_audio_i2s;
static es8311_handle_t w3_audio_codec = nullptr;
static bool w3_audio_ready = false;

static int w3_audio_volume = 50;
static bool w3_audio_volume_loaded = false;
// P7: notification de pesee silencieuse, independante du volume general.
// Key NVS distincte et opt-in acoustique par niveau 0; 20% par defaut.
static int w3_audio_weigh_volume = 20;
static bool w3_audio_weigh_volume_loaded = false;
// P9A: le numero de revision Bridge peut rester identique pendant deux
// passages distincts. Un bip au maximum par passage PHYSIQUE, et non par
// couple (spool, revision). Rearmement apres retrait valide et NVS Stock OK.
static bool w3_audio_weigh_signaled_this_pass = false;
// P8 : chrono mesurant le traitement APRES la premiere paire NFC complete.
// Ne jamais inclure dans ce chrono le temps de presentation manuelle des tags.
static uint32_t w3_p8_pair_ready_at_ms = 0;


static void w3_audio_weigh_volume_load() {
    if (w3_audio_weigh_volume_loaded) return;
    w3_audio_weigh_volume_loaded = true;
    Preferences prefs;
    if (prefs.begin("w3audio", true)) {
        const int saved = prefs.getInt("weighvol", 20);
        prefs.end();
        if (saved == 0 || saved == 10 || saved == 20 || saved == 25)
            w3_audio_weigh_volume = saved;
    }
    W3_LOG.printf("[W3 AUDIO-P7] Fin pesee volume NVS=%d%%\n", w3_audio_weigh_volume);
}

static bool w3_audio_weigh_volume_save() {
    Preferences prefs;
    if (!prefs.begin("w3audio", false)) return false;
    const size_t written = prefs.putInt("weighvol", w3_audio_weigh_volume);
    const int confirmed = prefs.getInt("weighvol", -1);
    prefs.end();
    return written == sizeof(int32_t) && confirmed == w3_audio_weigh_volume;
}


static void w3_audio_volume_load() {
    if (w3_audio_volume_loaded)
        return;

    w3_audio_volume_loaded = true;
    w3_audio_volume = 50;

    Preferences prefs;

    if (prefs.begin("w3audio", false)) {
        int stored =
            prefs.getInt("vol", 50);

        prefs.end();

        if (stored >= 0 && stored <= 100)
            w3_audio_volume = stored;
    }

    // Nos seuls niveaux utilisateur :
    // 0 / 25 / 50 / 75 / 100.
    if (w3_audio_volume <= 12)
        w3_audio_volume = 0;
    else if (w3_audio_volume <= 37)
        w3_audio_volume = 25;
    else if (w3_audio_volume <= 62)
        w3_audio_volume = 50;
    else if (w3_audio_volume <= 82)
        w3_audio_volume = 75;
    else if (w3_audio_volume <= 95)
        w3_audio_volume = 90;
    else
        w3_audio_volume = 100;

    W3_LOG.printf(
        "[W3 AUDIO] volume NVS=%d%%\n",
        w3_audio_volume
    );
}

static bool w3_audio_volume_save() {
    Preferences prefs;

    if (!prefs.begin("w3audio", false))
        return false;

    prefs.putInt(
        "vol",
        w3_audio_volume
    );

    const int verified =
        prefs.getInt("vol", -1);

    prefs.end();

    return verified == w3_audio_volume;
}

static bool w3_audio_apply_volume() {
    if (!w3_audio_codec)
        return false;

    int applied = -1;

    esp_err_t err =
        es8311_voice_volume_set(
            w3_audio_codec,
            w3_audio_volume,
            &applied
        );

    if (err != ESP_OK) {
        W3_LOG.printf(
            "[W3 AUDIO] volume FAILED err=%d\n",
            static_cast<int>(err)
        );
        return false;
    }

    err =
        es8311_voice_mute(
            w3_audio_codec,
            w3_audio_volume == 0
        );

    if (err != ESP_OK) {
        W3_LOG.printf(
            "[W3 AUDIO] mute FAILED err=%d\n",
            static_cast<int>(err)
        );
        return false;
    }

    W3_LOG.printf(
        "[W3 AUDIO] volume applique=%d%% mute=%s\n",
        applied,
        w3_audio_volume == 0 ? "oui" : "non"
    );

    return true;
}

static constexpr uint32_t W3_AUDIO_RATE = 16000;
static constexpr int W3_AUDIO_MCLK = 44;
static constexpr int W3_AUDIO_BCLK = 13;
static constexpr int W3_AUDIO_LRCK = 15;
static constexpr int W3_AUDIO_DOUT = 16;
static constexpr int W3_AUDIO_DIN = 14;

static bool w3_audio_begin() {
    if (w3_audio_ready)
        return true;

    w3_audio_volume_load();
    w3_audio_weigh_volume_load();

    // Le bus I2C interne 8/7 est deja initialise par la pile Waveshare.
    // On ne rappelle volontairement PAS Wire.begin() ici.
    w3_audio_codec =
        es8311_create(
            I2C_NUM_0,
            ES8311_ADDRRES_0
        );

    if (!w3_audio_codec) {
        W3_LOG.println(
            "[W3 AUDIO] ES8311 create FAILED"
        );
        return false;
    }

    const es8311_clock_config_t clockConfig = {
        .mclk_inverted = false,
        .sclk_inverted = false,
        .mclk_from_mclk_pin = true,
        .mclk_frequency = W3_AUDIO_RATE * 256,
        .sample_frequency = W3_AUDIO_RATE
    };

    esp_err_t err =
        es8311_init(
            w3_audio_codec,
            &clockConfig,
            ES8311_RESOLUTION_16,
            ES8311_RESOLUTION_16
        );

    if (err != ESP_OK) {
        W3_LOG.printf(
            "[W3 AUDIO] ES8311 init FAILED err=%d\n",
            static_cast<int>(err)
        );
        return false;
    }

    if (!w3_audio_apply_volume())
        return false;

    err =
        es8311_microphone_config(
            w3_audio_codec,
            false
        );

    if (err != ESP_OK) {
        W3_LOG.printf(
            "[W3 AUDIO] codec config FAILED err=%d\n",
            static_cast<int>(err)
        );
        return false;
    }

    w3_audio_i2s.setPins(
        W3_AUDIO_BCLK,
        W3_AUDIO_LRCK,
        W3_AUDIO_DOUT,
        W3_AUDIO_DIN,
        W3_AUDIO_MCLK
    );

    if (
        !w3_audio_i2s.begin(
            I2S_MODE_STD,
            W3_AUDIO_RATE,
            I2S_DATA_BIT_WIDTH_16BIT,
            I2S_SLOT_MODE_STEREO,
            I2S_STD_SLOT_BOTH
        )
    ) {
        W3_LOG.println(
            "[W3 AUDIO] I2S begin FAILED"
        );
        return false;
    }

    w3_audio_ready = true;

    W3_LOG.println(
        "[W3 AUDIO] ES8311 + I2S READY"
    );

    return true;
}


static void w3_audio_beep(
    uint16_t frequency_hz = 1200,
    uint16_t duration_ms = 120
) {
    if (!w3_audio_ready)
        return;

    static constexpr size_t CHUNK_FRAMES = 64;

    int16_t pcm[CHUNK_FRAMES * 2];

    const uint32_t totalFrames =
        (W3_AUDIO_RATE * duration_ms) / 1000;

    uint32_t frameIndex = 0;

    while (frameIndex < totalFrames) {
        const size_t frames =
            min(
                static_cast<uint32_t>(CHUNK_FRAMES),
                totalFrames - frameIndex
            );

        for (size_t i = 0; i < frames; ++i) {
            const float phase =
                6.28318530718f *
                static_cast<float>(frequency_hz) *
                static_cast<float>(frameIndex + i) /
                static_cast<float>(W3_AUDIO_RATE);

            const int16_t sample =
                static_cast<int16_t>(
                    sinf(phase) * 6500.0f
                );

            pcm[i * 2] = sample;
            pcm[i * 2 + 1] = sample;
        }

        const size_t bytes =
            frames * 2 * sizeof(int16_t);

        w3_audio_i2s.write(
            pcm,
            bytes
        );

        frameIndex += frames;
    }

    // Petit silence terminal pour eviter un clic sec.
    memset(
        pcm,
        0,
        sizeof(pcm)
    );

    for (int i = 0; i < 5; ++i) {
        w3_audio_i2s.write(
            pcm,
            sizeof(pcm)
        );
    }

    W3_LOG.println(
        "[W3 AUDIO] BEEP"
    );
}

// P20R1: bip seulement apres deux confirmations NFC physiques :
// - parcours M : deux ACK HTTP=200 individuels, LEFT puis RIGHT ;
// - parcours N : deux relectures + ACK de lot persiste en NVS.
// Ne modifie aucune autorisation NFC ni aucune transaction Bambuddy.
static void w3_audio_weigh_success_signal(int spool_id, uint32_t revision,
                                         bool batch_ack_nvs = false) {
    if (spool_id <= 0 || revision == 0) return;
    if (w3_audio_weigh_signaled_this_pass) return;
    // Un seul bip par passage physique, meme si la revision Bridge est identique.
    w3_audio_weigh_signaled_this_pass = true;
    if (w3_p8_pair_ready_at_ms) {
        W3_LOG.printf("[W3 BENCH-P8] paire NFC complete -> %s en %lums spool=%d rev=%lu\n",
            batch_ack_nvs ? "ACK NVS" : "ACK HTTP LEFT+RIGHT",
            (unsigned long)(millis() - w3_p8_pair_ready_at_ms),
            spool_id, (unsigned long)revision);
    }

    w3_audio_weigh_volume_load();
    if (!w3_audio_ready || !w3_audio_codec || w3_audio_weigh_volume == 0) {
        W3_LOG.printf("[W3 AUDIO-P7] pesee OK spool=%d rev=%lu, bip %s\n",
            spool_id, (unsigned long)revision,
            w3_audio_weigh_volume == 0 ? "muet" : "indisponible");
        return;
    }

    int applied = -1;
    esp_err_t err = es8311_voice_volume_set(
        w3_audio_codec, w3_audio_weigh_volume, &applied);
    if (err == ESP_OK) err = es8311_voice_mute(w3_audio_codec, false);
    if (err != ESP_OK) {
        W3_LOG.printf("[W3 AUDIO-P7] echec volume codec err=%d\n", (int)err);
        w3_audio_apply_volume();
        return;
    }

    // Un seul bip court (~100 ms) apres validation des deux tags et NVS.
    // Fonction existante, aucun nouveau buffer ou worker audio.
    w3_audio_beep(1300, 100);
    w3_audio_apply_volume(); // restaure exactement le volume/mute general.
    W3_LOG.printf("[W3 AUDIO-P7] FIN PESEE spool=%d rev=%lu volume=%d%% -> retrait autorise\n",
        spool_id, (unsigned long)revision, w3_audio_weigh_volume);
}

// NFC local de la station : deux PN532 en HSU/UART materiel.
// - LEFT  : Serial1 RX=47 / TX=48 ;
// - RIGHT : Serial2 RX=41 / TX=18 ;
// - GPIO8/7 reste reserve aux peripheriques internes du Waveshare ;
// - aucun PN532 n'utilise I2C ;
// - le driver ne porte aucune logique Bambuddy/NDEF. L'application ne consomme
//   ici que les evenements physiques PRESENT / REMOVED et les UID.
static w3::Nfc nfc;
static w3::Scale scale;
static w3::OfflineWeightQueue offline_weight_queue;
static w3::WeightAckQueue weight_ack_queue;
static bool nfc_left_logged_present = false;
static bool nfc_right_logged_present = false;
static uint8_t nfc_left_logged_uid[10] = {};
static uint8_t nfc_right_logged_uid[10] = {};
static uint8_t nfc_left_logged_uid_length = 0;
static uint8_t nfc_right_logged_uid_length = 0;
static bool nfc_pair_ready_logged = false;
static bool nfc_scanning_active = false;
// Keep the readers running through transient Wi-Fi/I2C gaps while loaded.
static uint32_t nfc_last_valid_load_ms = 0;

// La maintenance NFC force les PN532 a scanner,
// independamment du poids present sur la balance.
static bool nfc_maintenance_scan_active = false;

// V1.8.43 : resultat du dernier probe universel.
// Une creation Wylyn3D automatique n'est autorisee que si le Bridge
// a repondu et a explicitement indique que le tag n'est PAS externe.
static bool nfc_probe_last_response_valid = false;
static bool nfc_probe_last_external_candidate = false;
static bool nfc_probe_last_safe_to_overwrite = false;

// Evite de rouvrir Nouvelle bobine en boucle si l'utilisateur annule
// alors que la meme paire de tags est toujours physiquement presente.
static String nfc_auto_create_pair_latch;

// start_demo() est defini plus bas dans le fichier.
static void start_demo();

// V1.8.43 : un format externe (Bambu, OpenSpool, OpenTag3D, TigerTag) peut
// n'avoir qu'un seul tag. On laisse 1,2 s a une eventuelle paire Wylyn3D pour
// apparaitre avant de lancer la reconnaissance single-tag en lecture seule.
static String nfc_single_uid;
static uint32_t nfc_single_since_ms = 0;
static bool nfc_single_handled = false;
static constexpr uint32_t NFC_SINGLE_EXTERNAL_STABLE_MS = 1200;

static uint32_t nfc_weight_hold_until_ms = 0;
// V1.8.94F : mesure de reactivite physique des lecteurs, sans impact
// sur les conditions d'identification, de tare ni d'ecriture NFC.
static uint32_t nfc_scan_wake_ms = 0;
static bool nfc_scan_first_uid_logged = false;
static uint32_t nfc_manual_until_ms = 0;
static bool nfc_ui_state_known = false;
static bool nfc_ui_last_active = false;
static bool nfc_ui_last_manual = false;

// Etat de transport des evenements physiques vers le Bridge.
// Le Bridge n'accepte /api/nfc/dual/event que pendant une session write_tag
// active : on ne publie donc rien au repos. L'etat est re-synchronise a
// chaque nouvelle session afin de ne pas perdre un tag deja pose.
struct W3NfcBridgeSideState {
    bool known = false;
    bool present = false;
    uint8_t uid[10] = {};
    uint8_t uid_length = 0;
    uint32_t retry_after_ms = 0;

    // Etat d'ecriture physique pour la session courante.
    // Une verification reussie n'est jamais reecrite si le POST result echoue :
    // on memorise l'UID et on retente seulement l'acquittement HTTP.
    String job_token;
    bool result_blocked = false;
    bool write_complete = false;
    bool failed_this_presence = false;
    uint32_t write_retry_after_ms = 0;
    bool physical_verified = false;
    uint8_t verified_uid[10] = {};
    uint8_t verified_uid_length = 0;
    uint32_t result_retry_after_ms = 0;
    uint32_t present_since_ms = 0;
};

static W3NfcBridgeSideState nfc_bridge_left;
static W3NfcBridgeSideState nfc_bridge_right;
static String nfc_preflight_pair;
static bool nfc_preflight_allowed = false;
static bool nfc_preflight_cancelled = false;
static uint32_t nfc_preflight_retry_ms = 0;
static String nfc_recycle_plan;
static String nfc_recycle_pair;
static bool bridge_1831_capable = false;
static uint32_t capabilities_retry_ms = 0;

static bool nfc_bridge_session_active = false;
static int nfc_bridge_session_spool_id = 0;

// WYLYN3D_NFC_COMPLETION_BEEP_V1
// Evite tout double bip si le Bridge/status est relu plusieurs fois.
static bool nfc_completion_beep_sent = false;
// Le dialogue est sans effet sur la session serveur jusqu'a confirmation.
static bool nfc_cancel_dialog_open = false;
static int nfc_cancel_dialog_spool_id = 0;
static constexpr uint32_t NFC_BRIDGE_RETRY_MS = 1000;

static bool wifi_ok = false;
static bool bridge_ok = false;

enum W3WifiState : uint8_t {
    W3_WIFI_DISABLED = 0,
    W3_WIFI_IDLE,
    W3_WIFI_CONNECTING,
    W3_WIFI_WAIT_RETRY,
    W3_WIFI_CONNECTED
};

static W3WifiState wifi_state = W3_WIFI_IDLE;
static uint32_t wifi_connect_started_ms = 0;
static uint32_t wifi_next_retry_ms = 0;
static bool wifi_config_warning_logged = false;
static constexpr uint32_t WIFI_CONNECT_TIMEOUT_MS = 15000;
static constexpr uint32_t WIFI_RETRY_DELAY_MS = 10000;

// V1.8.50 : identifiants Wi-Fi runtime.
// La source normale devient le NVS "w3wifi".
// Les macros du config.h ne servent plus que de migration temporaire.
static String wifi_ssid;
static String wifi_password;
static bool wifi_credentials_loaded = false;
static bool wifi_credentials_from_nvs = false;

// V1.8.50 - scan Wi-Fi assistant
static constexpr int WIFI_SCAN_MAX_NETWORKS = 12;

static bool wifi_scan_requested = false;
static bool wifi_scan_running = false;

static bool wifi_setup_screen_active = false;
static bool wifi_setup_connecting = false;
// Only first-time, physically attached USB devices may stage credentials.
static w3setup::Session w3_usb_wifi_session;
static bool w3_usb_wifi_connect_attempt = false;
static bool w3_usb_wifi_host_committed = false;
static uint32_t w3_usb_wifi_started_ms = 0;
// After sending credentials, the installer may still cancel with the nonce.
// The initial session nonce is consumed; this ticket allows ONLY cancellation.
static char w3_usb_wifi_cancel_nonce[17] = {};
static void w3_usb_wifi_forget_cancel_nonce() {
    w3setup::wipe(w3_usb_wifi_cancel_nonce, sizeof w3_usb_wifi_cancel_nonce);
}
static bool w3_usb_wifi_nonce_matches(const char* candidate) {
    if (!candidate || strlen(candidate) != 16) return false;
    uint8_t diff = 0;
    for (size_t i=0;i<16;++i) diff |= (uint8_t)(w3_usb_wifi_cancel_nonce[i] ^ candidate[i]);
    return diff == 0;
}
static void w3_usb_wifi_abort_for_touchscreen();
static int wifi_setup_selected_index = -1;

// Evite de rouvrir en boucle l'assistant Bridge.
// Il sera repropose au prochain redemarrage tant qu'aucun Bridge n'est sauve.
static bool bridge_setup_auto_prompted = false;

static int wifi_scan_count = 0;

static String wifi_scan_ssid[WIFI_SCAN_MAX_NETWORKS];
static int32_t wifi_scan_rssi[WIFI_SCAN_MAX_NETWORKS] = {};
static bool wifi_scan_open[WIFI_SCAN_MAX_NETWORKS] = {};
static String wifi_scan_label[WIFI_SCAN_MAX_NETWORKS];

static uint32_t last_bridge_check = 0;
static uint8_t bridge_fail_count = 0;
static uint32_t last_dual_status_check = 0;
static bool dual_status_known = false;
static bool dual_pending = false;
static int dual_spool_id = 0;
// WYLYN3D_SINGLE_OR_DUAL_HMI_V1
static int dual_required_tags = 2;
static bool dual_left_known = false;
static bool dual_left_verified = false;
static bool dual_right_known = false;
static bool dual_right_verified = false;
static bool live_session_screen = false;
static int nfc_session_spool_id = 0;
static bool nfc_session_owned = false;
static bool nfc_session_completed = false;
static bool nfc_session_seen_pending = false;
static uint32_t nfc_session_stable_since_ms = 0;
static int nfc_session_left_ui_state = -1;
static int nfc_session_right_ui_state = -1;

static uint32_t last_sync_status_check = 0;
static bool health_known = false;
static int health_protocol_version = 0;
static int health_pending_weight_states = 0;
static int health_registered_devices = 0;
static int health_uid_cache_entries = 0;
static int health_uid_cache_revision = 0;
static bool health_bambuddy_writes_enabled = false;
static bool manual_health_screen = false;
static bool offline_alert_screen = false;
static bool manual_scale_screen = false;
// Assistant V1.8.89 : affichage sous controle app, moteur zero dans U177.
static bool zero_touch_active = false;
static bool zero_touch_processing = false;
static int zero_touch_result = 0;  // 0=en cours, 4=OK, 5=echec
static String zero_touch_result_message;
static String zero_touch_feedback;
static uint32_t zero_touch_last_ui_ms = 0;
// V1.8.76 : ouverture de la page Balance sur nouvelle charge stable.
// Anti-reouverture : une seule fois par passage; rearmement plateau vide.
static constexpr float AUTO_SCALE_SHOW_G = 30.0f;
static constexpr float AUTO_SCALE_EMPTY_G = 20.0f;
static constexpr uint32_t AUTO_SCALE_STABLE_MS = 0UL; // UI: premier echantillon exploitable; NFC exige le poids stable
static constexpr uint32_t AUTO_SCALE_REARM_MS = 300UL; // retour UI seulement apres plateau vide + tags absents
static bool auto_scale_armed = true;
// V1.8.85 : retour a Station prete apres retrait, UNIQUEMENT si Balance
// a ete ouverte automatiquement (pas depuis le menu ni la calibration).
static bool auto_scale_opened = false;
// N4: A zero/tare is not proof of a physically removed spool. Once an
// operator starts a tare (or silent autozero starts), keep an automatically
// opened Balance screen until a NEW valid load has been observed. Also only
// close it shortly after a real load-to-empty transition, not minutes later.
static bool auto_scale_zero_hold = false;
static uint32_t auto_scale_last_loaded_ms = 0;
static uint32_t auto_scale_loaded_since_ms = 0;
static uint32_t auto_scale_empty_since_ms = 0;

static void auto_scale_disarm() {
    auto_scale_armed = false;
    auto_scale_loaded_since_ms = 0;
    auto_scale_empty_since_ms = 0;
}

// Assistant de calibration local : jamais de poids transmis au Bridge/NFC.
static int cal_step = 0;
static char cal_ref_text[8] = {};
static float cal_reference_g = 0.0f;
static float cal_measured_g = 0.0f;
static float cal_old_gap = 0.0f;
static float cal_new_gap = 0.0f;
static float cal_verified_g = 0.0f;
static String cal_status;
// V1.8.65 : 5 s apres confirmation de bobine posee. Le GAP ne change pas.
static bool cal_wait_active = false;
static uint32_t cal_wait_start_ms = 0;
static int cal_wait_last_seconds = -1;
// Tare automatique securisee : tentative des 4 s si le U177 a deja
// confirme un plateau vide stable; essai possible jusqu'a 35 s.
// Conserver le controle de charge et les 2 x 18 mesures de verification.
// Ne jamais effectuer une tare automatique avec une bobine apparente.
static constexpr uint32_t AUTO_TARE_START_DELAY_MS = 4000UL;
static uint32_t auto_tare_start_ms = 0;
static bool auto_tare_pending = true;
// V1.8.94 : nouvelle fonction INDEPENDANTE de l'auto-tare de demarrage.
// Desactivee par defaut; flag NVS w3autoz0/enabled. Ne touche pas ZERO RAW NVS.
static bool zero_auto_enabled = false;
// Ready means effective startup setting initialized, NOT persistence attested.
static bool w3_backup_auto_zero_ready = false;
static bool zero_auto_silent_busy = false;
static uint32_t zero_auto_stable_since_ms = 0;
static uint32_t zero_auto_last_tare_ms = 0;
static uint32_t zero_auto_inhibit_until_ms = 0;
static uint32_t zero_auto_last_seen_ms = 0;
static float zero_auto_last_instant_g = 0.0f;
static constexpr uint32_t ZERO_AUTO_HOLD_MS = 12000UL;
static constexpr uint32_t ZERO_AUTO_COOLDOWN_MS = 120000UL;
static constexpr float ZERO_AUTO_THRESHOLD_G = 1.0f;
static constexpr float ZERO_AUTO_EMPTY_LIMIT_G = 30.0f;

static bool tare_overlay_active = false;
static bool tare_overlay_automatic = false;
static uint32_t tare_overlay_until_ms = 0;

static constexpr int W3_EXISTING_SPOOL_MAX = 64;
static String existing_spool_labels[W3_EXISTING_SPOOL_MAX];
static const char* existing_spool_items[W3_EXISTING_SPOOL_MAX] = {};
static int existing_spool_ids[W3_EXISTING_SPOOL_MAX] = {};
// P21D : source de verite du Bridge, pas les anciens marqueurs NVS.
// 0 classique, 1 prepare, 2 pese pour encodage, 3 termine.
static uint8_t existing_spool_prepare_state[W3_EXISTING_SPOOL_MAX] = {};
static int w3_p21d_selected_prepare_state = 0;
static uint32_t w3_p21d_complete_home_after_ms = 0;
static int w3_p21d_complete_spool_id = 0;
// W3_P23A_DEST_PREPARE: only a prepared spool, authorized by P21D,
// may request an explicit destination after the TWO verified NFC ACKs.
// A cancellation never assigns stock; the existing NVS queue owns persistence.
static int w3_p23a_prepared_dest_spool = 0;
// P21E: the authoritative final write-result was ACKed. No automatic
// re-identification of these freshly encoded tags until BOTH readers are
// empty AND the U177 has confirmed an empty platter continuously for 1.5s.
static bool w3_p21e_post_encode_hold = false;
static uint32_t w3_p21e_unload_since_ms = 0;


static int existing_spool_count = 0;
static bool existing_spool_selector_open = false;
// FIX-N-RF1-UI1 : restaurer Accueil apres une selection ouverte depuis Produit.
static bool existing_spool_from_product = false;
// WYLYN3D_EXISTING_SPOOL_TAG_COUNT_UI_V1
static int existing_spool_selected_id = 0;

// Une creation de session NFC existante est acceptee immediatement par le
// Bridge, mais son pending Bambuddy peut devenir visible quelques secondes
// plus tard. Pendant cette courte fenetre, le POST queue-nfc-write est notre
// preuve d'autorisation et un GET /dual/status pending=false est transitoire.
static bool existing_spool_waiting_pending = false;
static int existing_spool_waiting_spool_id = 0;
static uint32_t existing_spool_pending_grace_until_ms = 0;
static bool existing_spool_pending_wait_logged = false;
static constexpr uint32_t EXISTING_SPOOL_PENDING_GRACE_MS = 12000;

// P21F: the already-open "Attribuer NFC / A peser" modal owns the next
// physical pair. Detection may continue for the manually queued NFC jobs,
// but the automatic "unknown pair -> Nouvelle bobine" workflow MUST NOT
// start while this modal/list is open. P21E missed this UI-only ownership.
static bool w3_p21f_manual_assignment_ui_active() {
    return existing_spool_selector_open || existing_spool_selected_id > 0;
}


// V1.8.37 â€” suivi explicite des copies NFC dont le poids est en retard sur
// Bambuddy. L'etat durable reste dans le Bridge; le S3 ne garde qu'un cache UI.
static constexpr int W3_NFC_DIRTY_MAX = 16;
struct W3NfcDirtyItem {
    int spool_id = 0;
    int revision = 0;
    int remaining_g = 0;
    String left_uid;
    String right_uid;
    String label;
    bool left_verified = false;
    bool right_verified = false;
};
static W3NfcDirtyItem nfc_dirty_items[W3_NFC_DIRTY_MAX];
static int nfc_dirty_count = 0;
static int nfc_dirty_total = 0;
static uint32_t nfc_dirty_last_check_ms = 0;
static bool nfc_dirty_screen = false;
static int nfc_dirty_selected_index = -1;
static bool nfc_dirty_left_done = false;
static bool nfc_dirty_right_done = false;
static bool nfc_dirty_refused = false;
static uint32_t nfc_dirty_retry_ms = 0;
static bool offline_saved_screen = false;
static int offline_saved_gross_g = 0;

// Balance : etat et transport encapsules dans w3_scale.

static int extract_json_int(const String &body, const char *key);
static bool extract_json_bool(const String &body, const char *key, bool *found);
static void dest_new_spool(int spool_id);
static void dest_removed_service();
// Called directly by the NFC+U177 confirmed-unload event; never waits for HTTP.
static bool dest_commit_confirmed_unload(int expected_spool);
static void dest_retry_service();
static void dest_handle_action(W3V03Action action);
static void dest_sleep_service();
static bool dest_waiting_for_unload();
static String extract_json_string(const String &body, const char *key);
static String json_unescape(const String &src);
static bool json_array_bounds(const String &body, const char *key, int &begin, int &end);
static bool next_object_in_array(const String &body, int array_end, int &cursor, String &object);
static bool json_object_string(const String &obj, const char *key, String &value);
static int json_object_int(const String &obj, const char *key, int fallback);
static String json_escape(const String &value);
static void nfc_external_prefill_open(
    const String &response,
    const char *side,
    const String &uid_compact
);

enum DemoState {
    D_HOME = 0,
    D_WEIGHT_RAMP,
    D_WEIGHT_STABLE,
    D_WAIT_CONFIRM,
    D_LEFT_WRITE,
    D_LEFT_DONE,
    D_RIGHT_WRITE,
    D_DONE,
    D_FINISHED
};

static DemoState demo_state = D_HOME;
static uint32_t state_started = 0;
static int demo_weight = 0;

// -----------------------------------------------------------------------------
// Produit V0.7.4.9 â€” pesee reelle, creation Bambuddy et ecriture physique
// duale via le Bridge et les deux PN532 locaux du S3.
// -----------------------------------------------------------------------------
static constexpr int PRODUCT_MAX_SELECTOR_ITEMS = 256;
// Bambuddy renvoie actuellement 153 marques. La capacite doit suivre celle du
// selecteur pour ne pas tronquer silencieusement la fin du catalogue.
static constexpr int PRODUCT_MAX_BRANDS = PRODUCT_MAX_SELECTOR_ITEMS;
static constexpr int PRODUCT_MAX_RAW_MATERIALS = 192;
static constexpr int PRODUCT_MAX_MATERIALS = 128;
static constexpr int PRODUCT_MAX_SUBTYPES = 128;
static constexpr int PRODUCT_MAX_COLORS = PRODUCT_MAX_SELECTOR_ITEMS;
static constexpr int W3_P27_COLOR_PAGE_SIZE = 240;
static_assert(W3_P27_COLOR_PAGE_SIZE+2 <= PRODUCT_MAX_SELECTOR_ITEMS, "W3 P27 pages exceed selector capacity");
static constexpr int PRODUCT_MAX_CORES = 128;

struct ProductColorOption {
    String name;
    String hex;
};

struct ProductCoreOption {
    int id = 0;
    String name;
    int weight_g = 0;
};

enum ProductSelectorKind {
    PRODUCT_SELECTOR_NONE = 0,
    PRODUCT_SELECTOR_BRAND,
    PRODUCT_SELECTOR_MATERIAL,
    PRODUCT_SELECTOR_SUBTYPE,
    PRODUCT_SELECTOR_COLOR,
    PRODUCT_SELECTOR_CORE
};

static String product_brands[PRODUCT_MAX_BRANDS];
static int product_brand_count = 0;
static String product_raw_materials[PRODUCT_MAX_RAW_MATERIALS];
static int product_raw_material_count = 0;
static String product_materials[PRODUCT_MAX_MATERIALS];
static int product_material_count = 0;
static String product_subtypes[PRODUCT_MAX_SUBTYPES];
static int product_subtype_count = 0;
static ProductColorOption product_colors[PRODUCT_MAX_COLORS];
static int product_color_count = 0;
static int product_color_total = 0;
static int product_color_page_offset = 0;
static int product_color_prev_choice_idx = -1;
static int product_color_next_choice_idx = -1;
static ProductCoreOption product_cores[PRODUCT_MAX_CORES];
static ProductCoreOption product_all_cores[PRODUCT_MAX_CORES];
static int product_core_count = 0;

// V1.8.47 : favoris des bobines physiques.
// Stockage local NVS par ID de mandrin Bambuddy.
static int product_all_core_count = 0;
static int product_favorite_core_ids[PRODUCT_MAX_CORES] = {};
static int product_favorite_core_count = 0;
static bool product_core_favorites_loaded = false;

// V1.8.48 : ne jamais deplacer la liste sous le doigt
// pendant l'ajout/retrait d'un favori.
static bool product_core_order_dirty = false;

// V1.8.39 â€” favoris indÃ©pendants par facette. Le Bridge applique d'abord
// les contraintes en cascade puis remonte les valeurs favorites compatibles
// en tÃªte de chaque liste. Une Ã©toile/bouton dans le sÃ©lecteur permet de
// basculer le favori sans sÃ©lectionner la valeur.
static String product_favorite_brands[PRODUCT_MAX_BRANDS];
static int product_favorite_brand_count = 0;
static String product_favorite_materials[PRODUCT_MAX_MATERIALS];
static int product_favorite_material_count = 0;
static String product_favorite_subtypes[PRODUCT_MAX_SUBTYPES];
static int product_favorite_subtype_count = 0;
static ProductColorOption product_favorite_colors[PRODUCT_MAX_COLORS];
static int product_favorite_color_count = 0;
static bool product_favorites_only = false;
static bool product_current_favorite = false;
static int product_favorites_count = 0;
// P21: nominal configurable, jamais confondu avec le poids MESURE.
static int w3_p21_nominal_weight_g = 1000;
static bool w3_p21_commit_ambiguous = false;
static bool product_preparation_mode = false;
static uint32_t product_preparation_stable_since_ms = 0;

static String product_brand;
static String product_material;
static String product_subtype;
static String product_color;
static String product_color_hex;
static String product_core;
static int product_core_catalog_id = 0;
static int product_core_weight_g = 0;
static int product_core_catalog_weight_g = 0;
static bool product_loading = false;
static bool product_ready = false;
// P12 : une ouverture hors ligne reste recuperable apres reconnexion.
static bool w3_p12_catalog_retry_needed = false;
static uint32_t w3_p12_last_catalog_retry_ms = 0;
static String product_message;
static ProductSelectorKind product_selector = PRODUCT_SELECTOR_NONE;

// V1.8.41+ : un tag externe reconnu (Bambu / OpenSpool / OpenTag3D /
// TigerTag lorsque ses IDs sont resolus) peut pre-remplir Nouvelle bobine.
// Son UID est memorise separement et reste strictement READ-ONLY : aucun
// chemin d'encodage PN532 ne doit etre arme.
struct W3ExternalReadOnlyCreateState {
    bool active = false;
    String uid;
    String protocol;
    String side;
    int nominal_weight_g = 1000;
    int core_weight_hint_g = 0;
};
static W3ExternalReadOnlyCreateState external_create;

// V1.8.33 â€” recyclage d'une paire de tags existante vers une nouvelle bobine.
// Aucun effet serveur n'est declenche avant la confirmation produit finale.
struct W3RecycleCreateState {
    bool sync_blocked = false;
    bool offer_active = false;
    bool product_mode = false;
    int old_spool_id = 0;
    int gross_weight_g = 0;
    String pair;
    String left_uid;
    String right_uid;

    // V1.8.43 : informations de l'ancienne bobine utilisees uniquement
    // comme pre-remplissage. L'utilisateur peut ensuite tout modifier.
    String prefill_brand;
    String prefill_material;
    String prefill_subtype;
    String prefill_color;
    String prefill_color_hex;
    int prefill_core_weight_g = 0;
    int nominal_weight_g = 1000;
};

static W3RecycleCreateState recycle_create;

// Tampons persistants du selecteur. Dans la V0.7.5.2, deux tableaux locaux
// de 256 elements etaient alloues sur la pile de la tache (8 Ko), ce qui
// pouvait provoquer un ecrasement de pile avant meme que LVGL affiche les
// 153 marques. Ils vivent maintenant en memoire statique.
static const char *product_selector_items[PRODUCT_MAX_SELECTOR_ITEMS];
static String product_selector_display[PRODUCT_MAX_SELECTOR_ITEMS];
static bool product_selector_favorite_flags[PRODUCT_MAX_SELECTOR_ITEMS];

// V0.7.5.4 : ce tableau etait encore local dans product_load_leaf_context().
// 128 objets Arduino String sur la pile de w3_hmi_app (8 Ko) suffisaient a
// declencher le canari de pile avant meme l'ouverture du selecteur.
// Il est maintenant persistant, comme les autres catalogues produit.
static String product_direct_subtypes[PRODUCT_MAX_SUBTYPES];


static void ui_network() {
    lvgl_port_lock(-1);
    w3v03_ui_set_network(wifi_ok, bridge_ok);
    lvgl_port_unlock();
}

static void ui_stage(W3V03Stage stage) {
    lvgl_port_lock(-1);
    w3v03_ui_set_stage(stage);
    lvgl_port_unlock();
}

static void ui_weight(int g, bool stable) {
    lvgl_port_lock(-1);
    w3v03_ui_set_weight(g, stable);
    lvgl_port_unlock();
}


static void ui_product() {
    lvgl_port_lock(-1);
    w3v03_ui_set_product(
        product_brand.c_str(),
        product_material.c_str(),
        product_subtype.c_str(),
        product_color.c_str(),
        product_color_hex.c_str(),
        product_core.c_str(),
        product_core_weight_g,
        product_core_catalog_weight_g,
        demo_weight,
        product_loading,
        product_ready,
        product_favorites_only,
        product_current_favorite,
        product_favorites_count,
        product_preparation_mode,
        w3_p21_nominal_weight_g,
        product_message.c_str()
    );
    lvgl_port_unlock();
}

static void ui_calibration() {
    W3M5U177CalProgress p;
    w3_m5_u177_cal_get_progress(p);
    lvgl_port_lock(-1);
    int wait_seconds = -1;
    if (cal_wait_active && cal_step == 2) {
        const uint32_t elapsed = (uint32_t)(millis() - cal_wait_start_ms);
        wait_seconds = elapsed >= 5000UL ? 0 : 5-(int)(elapsed / 1000UL);
    }
    w3v03_ui_cal_show(cal_step, cal_ref_text, cal_measured_g, cal_old_gap,
                      cal_new_gap, cal_verified_g, cal_status.c_str(),
                      p.busy, p.collected, p.total, p.valid, wait_seconds);
    lvgl_port_unlock();
}

// Actualisation de l'assistant tactile (sans I2C dans le rendu LVGL).
static void ui_zero_recovery() {
    if (!zero_touch_active) return;
    W3U177ZeroStatus z;
    w3_m5_u177_zero_status(z);
    W3M5U177CalProgress p;
    w3_m5_u177_cal_get_progress(p);
    if (zero_touch_processing && p.finished) {
        zero_touch_processing = false;
        zero_touch_result = p.success ? 4 : 5;
        zero_touch_result_message = p.success
            ? "Zero confirme et reference RAW sauvegardee."
            : String(p.status);
        W3_LOG.printf("[W3 ZERO-TOUCH] %s : %s\n",
            p.success ? "OK" : "ECHEC", p.status);
    }
    int step = 0;
    String message;
    if (zero_touch_result) {
        step = zero_touch_result;
        message = zero_touch_result_message;
    } else if (zero_touch_processing) {
        step = 3;
        message = p.status;
    } else {
        step = z.stage == 1 ? 1 : z.stage == 2 ? 2 : 0;
        // Un timeout efface l'etape RAM : ne pas conserver un ancien
        // message de refus qui pourrait masquer cette information.
        if (step == 0 && strstr(z.message, "Delai depasse"))
            zero_touch_feedback = z.message;
        message = zero_touch_feedback.length() ? zero_touch_feedback :
                  step == 0 ? "Retirez tout objet puis confirmez." : String(z.message);
    }
    lvgl_port_lock(-1);
    w3v03_ui_zero_recovery_show(step, message.c_str(),
        (step == 1 || step == 2) ? (int)z.remaining_s : -1);
    lvgl_port_unlock();
}

static void zero_touch_service() {
    if (!zero_touch_active) return;
    const uint32_t now = millis();
    W3M5U177CalProgress p;
    w3_m5_u177_cal_get_progress(p);
    if (zero_touch_processing && p.finished) {
        ui_zero_recovery();
        zero_touch_last_ui_ms = now;
    } else if ((uint32_t)(now - zero_touch_last_ui_ms) >= 1000UL) {
        zero_touch_last_ui_ms = now;
        ui_zero_recovery();
    }
}

// Stabilisation visible du plateau pendant 5 s. Aucun delay bloquant,
// aucune ecriture de GAP et demarrage automatique des lectures ensuite.
static void cal_wait_service() {
    if (!cal_wait_active) return;
    if (!manual_scale_screen || cal_step != 2 || w3_m5_u177_cal_busy()) {
        cal_wait_active = false;
        return;
    }

    W3M5U177View state;
    w3_m5_u177_get_view(state);
    if (!state.online || !state.valid || state.weight_g < 50.0f) {
        cal_wait_active = false;
        cal_status = "Masse retiree. Reposez-la puis recommencez.";
        ui_calibration();
        return;
    }

    const uint32_t elapsed = (uint32_t)(millis() - cal_wait_start_ms);
    if (elapsed >= 5000UL) {
        cal_wait_active = false;
        if (w3_m5_u177_cal_start_measure(cal_reference_g)) {
            cal_status = "Acquisition du poids...";
            W3_LOG.println("[W3 M5 U177] Attente 5 s terminee : mesure automatique");
        } else {
            cal_status = "Lecture impossible. Reposer la masse et reessayer.";
        }
        ui_calibration();
        return;
    }
    const int seconds = 5-(int)(elapsed / 1000UL);
    if (seconds != cal_wait_last_seconds) {
        cal_wait_last_seconds = seconds;
        ui_calibration();
    }
}

// Lancement non bloquant. Aucun effacement NVS, aucune ecriture de GAP.
static void tare_start_ui(bool automatic) {
    if (w3_m5_u177_cal_start_tare(!automatic)) {
        // A manual/startup tare must not masquerade as a physical unload.
        auto_scale_zero_hold = true;
        if (auto_scale_opened)
            W3_LOG.println("[W3 AUTO-SCALE] tare en cours : Balance conservee");
        tare_overlay_active = true;
        tare_overlay_automatic = automatic;
        tare_overlay_until_ms = 0;
        W3_LOG.println(automatic ?
            "[W3 M5 U177] AUTO TARE : controle plateau vide lance" :
            "[W3 M5 U177] TARE TACTILE : controle plateau vide lance");
        W3M5U177CalProgress p;
        w3_m5_u177_cal_get_progress(p);
        lvgl_port_lock(-1);
        w3v03_ui_tare_progress(automatic ? "Tare automatique" : "Tare en cours",
                               p.status, p.busy, p.success,p.collected,p.total);
        lvgl_port_unlock();
    } else W3_LOG.println("[W3 M5 U177] TARE : impossible (capteur ou operation occupee)");
}

static void tare_auto_service() {
    if (!auto_tare_pending) return;
    if (!auto_tare_start_ms) auto_tare_start_ms = millis();
    const uint32_t elapsed = (uint32_t)(millis() - auto_tare_start_ms);
    if (elapsed < AUTO_TARE_START_DELAY_MS) return; // laisser le U177 stabiliser ses premieres lectures
    if (elapsed > 35000UL) {
        auto_tare_pending=false;
        W3_LOG.println("[W3 M5 U177] AUTO TARE : ignoree, pas de zero stable en 35 s");
        return;
    }
    // Une seule tentative au demarrage; ne pas tarer une bobine.
    if (w3_m5_u177_cal_busy() || cal_wait_active || nfc_session_owned) return;
    W3M5U177View v;
    w3_m5_u177_get_view(v);
    if (!v.online || !v.valid || !v.cal_ok || !v.stable || v.fault) return;
    // V1.8.80 : un zero logiciel decale de 33 g ne suffit PAS pour
    // conclure a une charge. Comparer le RAW actuel au plateau vide
    // explicitement enregistre apres une tare manuelle validee.
    // Le resultat doit etre coherent ET la machine de tare doit continuer
    // a imposer 18+18 echantillons, confirmation RAW et verification du zero.
    // V1.8.93 : tolerance RAW ~100g ; attention a une petite charge oubliee.
    int32_t rawDelta = 0;
    const W3U177ZeroMatch empty = w3_m5_u177_check_saved_empty_raw(rawDelta);
    if (empty == W3U177ZeroMatch::ReadError) return; // I2C : reessayer, sans ecriture.
    if (empty == W3U177ZeroMatch::Mismatch) {
        auto_tare_pending = false;
        W3_LOG.printf("[W3 M5 U177] AUTO TARE : RAW differents (delta=%ld), abandon securise\n",
                      (long)rawDelta);
        return;
    }
    if (empty == W3U177ZeroMatch::NoReference) {
        auto_tare_pending = false;
        W3_LOG.println("[W3 M5 U177] AUTO TARE : pas de reference plateau vide NVS. Premiere tare MANUELLE obligatoire.");
        return;
    }
    if (empty == W3U177ZeroMatch::Match && fabsf(v.weight_g) > 100.0f) {
        auto_tare_pending = false;
        W3_LOG.printf("[W3 M5 U177] AUTO TARE : reference RAW OK mais %.2f g > 100 g : refus\n",
                      (double)v.weight_g);
        return;
    }
    if (empty == W3U177ZeroMatch::Match) {
        W3_LOG.printf("[W3 M5 U177] AUTO TARE : plateau vide confirme RAW delta=%ld, poids affiche %.2f g\n",
                      (long)rawDelta, (double)v.weight_g);
    }
    auto_tare_pending=false;
    tare_start_ui(true);
}

// Zero automatique de DERIVE : uniquement apres 12 s de calme a vide.
// Sur rupture brusque, abandon et pause 30 s; sur charge >30 g, jamais de tare.
// La reference RAW NVS n'est pas re-enregistree ici : seul manuel le peut.
static void zero_auto_service() {
    if (!zero_auto_enabled || auto_tare_pending || zero_auto_silent_busy ||
        w3_m5_u177_cal_busy() || tare_overlay_active || cal_wait_active ||
        zero_touch_active || nfc_session_owned || dual_pending ||
        nfc_maintenance_scan_active || scale.isSimulated()) {
        zero_auto_stable_since_ms = 0;
        zero_auto_last_seen_ms = 0;
        return;
    }
    const uint32_t now = millis();
    W3M5U177View v;
    w3_m5_u177_get_view(v);
    if (!v.online || !v.valid || !v.tare_ok || !v.cal_ok || !v.stable ||
        v.fault || !isfinite(v.weight_g) || !isfinite(v.instant_g) ||
        fabsf(v.weight_g) > ZERO_AUTO_EMPTY_LIMIT_G ||
        fabsf(v.instant_g) > ZERO_AUTO_EMPTY_LIMIT_G ||
        fabsf(v.instant_g - v.weight_g) > 1.5f || v.range_g > 1.5f ||
        (uint32_t)(now - v.confirmed_ms) > 2500UL) {
        zero_auto_stable_since_ms = 0;
        zero_auto_last_seen_ms = 0;
        return;
    }
    // Une variation >3g entre lectures n'est pas interpretee comme derive.
    if (zero_auto_last_seen_ms &&
        (uint32_t)(now - zero_auto_last_seen_ms) < 4000UL &&
        fabsf(v.instant_g - zero_auto_last_instant_g) > 3.0f) {
        zero_auto_inhibit_until_ms = now + 30000UL;
        zero_auto_stable_since_ms = 0;
    }
    zero_auto_last_seen_ms = now;
    zero_auto_last_instant_g = v.instant_g;
    if ((int32_t)(now - zero_auto_inhibit_until_ms) < 0) return;
    if (!zero_auto_stable_since_ms) zero_auto_stable_since_ms = now;
    if ((uint32_t)(now - zero_auto_stable_since_ms) < ZERO_AUTO_HOLD_MS ||
        fabsf(v.weight_g) < ZERO_AUTO_THRESHOLD_G ||
        (zero_auto_last_tare_ms &&
         (uint32_t)(now - zero_auto_last_tare_ms) < ZERO_AUTO_COOLDOWN_MS)) return;
    int32_t raw_delta = 0;
    if (w3_m5_u177_check_saved_empty_raw(raw_delta) != W3U177ZeroMatch::Match) {
        zero_auto_stable_since_ms = 0;
        zero_auto_inhibit_until_ms = now + 30000UL;
        W3_LOG.println("[W3 ZERO AUTO] REFUS : RAW/GAP plateau vide non confirmes");
        return;
    }
    // Ne PAS utiliser tare_start_ui() : mode silencieux, aucune modale.
    if (w3_m5_u177_cal_start_tare(false)) {
        // Correction de derive a vide : ne jamais declencher un retour accueil.
        auto_scale_zero_hold = true;
        if (auto_scale_opened)
            W3_LOG.println("[W3 AUTO-SCALE] autozero : Balance conservee, pas de nouveau retrait");
        zero_auto_silent_busy = true;
        zero_auto_last_tare_ms = now;
        zero_auto_stable_since_ms = 0;
        W3_LOG.printf("[W3 ZERO AUTO] Correction derive %.2f g, RAW delta=%ld\n",
                      (double)v.weight_g, (long)raw_delta);
    }
}

// Les operations de tare/calibration avancent par echantillons dans la boucle
// principale. Cette fonction affiche l'avancement sans bloquer LVGL.
static void cal_progress_service() {
    static uint32_t seen_sequence = 0;
    static uint32_t last_ui_ms = 0;
    W3M5U177CalProgress p;
    w3_m5_u177_cal_get_progress(p);
    const uint32_t now = millis();
    if (zero_auto_silent_busy) {
        if (p.finished && !p.busy) {
            zero_auto_silent_busy = false;
            zero_auto_stable_since_ms = 0;
            zero_auto_last_seen_ms = 0;
            seen_sequence = p.sequence;
            W3_LOG.printf("[W3 ZERO AUTO] %s : %s\n", p.success ? "OK" : "ECHEC", p.status);
        }
        return;
    }
    // La tare de la page Balance et celle de demarrage reutilisent le meme
    // automate que la calibration, mais avec une fenetre modale independante.
    if (tare_overlay_active) {
        if (p.sequence != seen_sequence && (!p.busy || (uint32_t)(now-last_ui_ms)>=350UL)) {
            seen_sequence=p.sequence;
            last_ui_ms=now;
            lvgl_port_lock(-1);
            w3v03_ui_tare_progress(tare_overlay_automatic ? "Tare automatique" : "Tare de la balance",p.status,p.busy,p.success,
                                   p.collected,p.total);
            lvgl_port_unlock();
            if (p.finished) {
                W3_LOG.printf("[W3 M5 U177] TARE UI %s : %s\n",
                    p.success?"OK":"ECHEC",p.status);
                tare_overlay_until_ms=now+(p.success?1800UL:4500UL);
            }
        }
        if (tare_overlay_until_ms && (int32_t)(now-tare_overlay_until_ms)>=0) {
            tare_overlay_active=false;
            tare_overlay_until_ms=0;
            lvgl_port_lock(-1);
            w3v03_ui_tare_hide();
            lvgl_port_unlock();
        }
        return;
    }
    if (zero_touch_active) return;
    if (p.sequence == seen_sequence || !manual_scale_screen) return;
    if (p.busy && (uint32_t)(now - last_ui_ms) < 350UL) return;
    seen_sequence = p.sequence;
    last_ui_ms = now;
    cal_status = p.status;
    if (p.finished) {
        if (p.success) {
            if (p.operation == 1) {
                cal_step = 1;
            } else if (p.operation == 2) {
                cal_measured_g = p.measured_g;
                cal_old_gap = p.old_gap;
                cal_new_gap = p.proposed_gap;
                cal_step = 3;
            } else if (p.operation == 3) {
                cal_verified_g = p.verified_g;
                cal_step = 4;
            }
        } else if (p.operation == 3) {
            // Un echec de verification impose une nouvelle mesure et
            // empeche un second appui direct sur APPLIQUER.
            cal_step = 2;
        }
    }
    ui_calibration();
}

static void ui_scale() {
    // Affichage local : valeurs directes du U177 (live + confirmees).
    // Les transactions utilisent exclusivement w3::ScaleState.weight_g
    // sous conditions strictes de fraicheur et stabilite.
    W3M5U177View m5;
    w3_m5_u177_get_view(m5);
    lvgl_port_lock(-1);
    w3v03_ui_set_scale(
        m5.online, m5.valid, m5.tare_ok, m5.cal_ok,
        m5.stable, m5.fault, m5.raw, m5.fault_count,
        m5.weight_g, m5.instant_g, m5.range_g,
        m5.online ? (m5.local_tare_with_load ?
                         "U177 : tare en charge, pesee locale uniquement" :
                         (m5.tare_ok ? "M5 U177 : poids reel" : "M5 U177 : tare requise"))
                  : "M5 U177 : attente capteur"
    );
    lvgl_port_unlock();
}


// V1.8.76 : ouvrir Balance uniquement depuis l'accueil, sur charge stable.
// Le seuil de 30 g sert seulement a l'ergonomie et ne change ni NFC ni pesage.
// Le changement de page ne doit jamais effacer un popup NFC ou interrompre
// une session active / un assistant de tare/calibration / un menu utilisateur.
// Option de protection, sans secrets livres dans le ZIP.
// Definir W3_SCALE_PUSH_TOKEN dans un fichier local si besoin.
#if __has_include("w3_scale_push_token_local.h")
#include "w3_scale_push_token_local.h"
#endif
#ifndef W3_SCALE_PUSH_TOKEN
#define W3_SCALE_PUSH_TOKEN ""
#endif

// W3 1.8.79: lecture seule Web - n'envoie jamais de mesure a Bambuddy.
// Transport HTTP via la tache application (coeur 0), pas de Wire/I2C ici.
// Pendant les transactions NFC/tare/calibration, on saute cette telemetrie.
static void scale_live_web_service() {
    static uint32_t last_attempt_ms = 0;
    const uint32_t now = millis();
    if (last_attempt_ms && (uint32_t)(now - last_attempt_ms) < 2000UL)
        return;
    if (!wifi_ok || !bridge_ok || !w3_bridge_configured() ||
        scale.isSimulated() || nfc_session_owned ||
        nfc_bridge_session_active || dual_pending ||
        nfc_maintenance_scan_active || w3_m5_u177_cal_busy())
        return;
    last_attempt_ms = now;
    const w3::ScaleState& s = scale.state();
    const bool ready = s.online && s.valid && s.tare_ok && s.cal_ok &&
                       !s.fault && !auto_tare_pending;
    String payload;
    payload.reserve(165);
    payload = "{\"source\":\"u177\",\"weight_g\":";
    payload += ready ? String(s.weight_g, 2) : String("null");
    payload += ",\"online\":";
    payload += s.online ? "true" : "false";
    payload += ",\"valid\":";
    payload += ready ? "true" : "false";
    payload += ",\"stable\":";
    payload += (ready && s.stable) ? "true" : "false";
    payload += ",\"tare_ok\":";
    payload += s.tare_ok ? "true" : "false";
    payload += ",\"cal_ok\":";
    payload += s.cal_ok ? "true" : "false";
    payload += ",\"fault\":";
    payload += s.fault ? "true" : "false";
    payload += "}";
    W3SerialHTTPClient http;
    http.setConnectTimeout(300);
    http.setTimeout(650);
    if (!w3_bridge_http_begin(http, w3_bridge_url("/api/station/scale/live")))
        return;
    http.addHeader("Content-Type", "application/json");
    if (strlen(W3_SCALE_PUSH_TOKEN) > 0)
        http.addHeader("X-W3-Scale-Token", W3_SCALE_PUSH_TOKEN);
    const int code = W3_AUTH_POST(http, payload);
    http.end();
    if (code != 200) {
        static uint32_t last_warn_ms = 0;
        if (!last_warn_ms || (uint32_t)(now - last_warn_ms) >= 30000UL) {
            W3_LOG.printf("[W3 SCALE-LIVE] Bridge HTTP %d\n", code);
            last_warn_ms = now;
        }
    }
}

static void auto_scale_screen_service() {
    // This manual modal is not a newly detected bobine; keep the UI visible.
    if (w3_p21f_manual_assignment_ui_active()) return;
    // The prior P21D returned home then immediately reopened Balance when
    // the new NFC tags and spool were still on the station.
    if (w3_p21e_post_encode_hold) return;
    const w3::ScaleState& s = scale.state();
    const bool trustworthy = !scale.isSimulated() &&
        s.online && s.valid && s.tare_ok && s.cal_ok &&
        !s.fault && !auto_tare_pending && !w3_m5_u177_cal_busy();
    if (!trustworthy) {
        auto_scale_loaded_since_ms = 0;
        auto_scale_empty_since_ms = 0;
        return;
    }

    const uint32_t now = millis();
    if (isfinite(s.weight_g) && s.weight_g >= AUTO_SCALE_SHOW_G &&
        s.weight_g <= 5000.0f) {
        auto_scale_last_loaded_ms = now;
        // A fresh valid load arms a fresh unload cycle.
        auto_scale_zero_hold = false;
    }
    // Return to Home only on a recent genuine loaded -> empty transition.
    // Autozero may restore a stable zero long after the spool was removed;
    // that is a calibration event, not a new unload event.
    const bool recent_real_load = auto_scale_last_loaded_ms != 0 &&
        (uint32_t)(now - auto_scale_last_loaded_ms) <= 12000UL;
    if (s.stable && fabsf(s.weight_g) <= AUTO_SCALE_EMPTY_G) {
        if (auto_scale_empty_since_ms == 0) auto_scale_empty_since_ms = now;
        if ((uint32_t)(now - auto_scale_empty_since_ms) >= AUTO_SCALE_REARM_MS) {
            auto_scale_armed = true;
            // Retour automatique uniquement apres 1,5 s de plateau stable
            // et vide, sans interrompre une tare, une calibration, un popup
            // ni une transaction d'encodage NFC.
            if (auto_scale_opened && manual_scale_screen && demo_state == D_HOME &&
                recent_real_load && !auto_scale_zero_hold &&
                !dest_waiting_for_unload() &&
                !nfc.left().tag().present && !nfc.right().tag().present &&
                !nfc_session_owned && !dual_pending && !tare_overlay_active &&
                !cal_wait_active && !w3_m5_u177_cal_busy() &&
                !recycle_create.offer_active && !recycle_create.product_mode &&
                !nfc_dirty_screen && nfc_dirty_selected_index < 0) {
                lvgl_port_lock(-1);
                const bool on_scale = w3v03_ui_is_scale_unobstructed();
                if (on_scale) w3v03_ui_set_stage(W3V03_STAGE_HOME);
                lvgl_port_unlock();
                if (on_scale) {
                    manual_scale_screen = false;
                    auto_scale_opened = false;
                    W3_LOG.printf("[W3 AUTO-SCALE] retrait reel confirme, tags absents -> Accueil (%lums)\n",
                                  (unsigned long)(millis() - auto_scale_empty_since_ms));
                    ui_scale();
                }
            }
        }
        auto_scale_loaded_since_ms = 0;
        return;
    }
    auto_scale_empty_since_ms = 0;
    // V1.8.94L : affichage seul des la charge confirmee par l'U177.
    // NE change PAS le preflight NFC, le poids stable obligatoire, ni
    // les autorisations d'ecriture / Bambuddy. On n'attend plus que
    // l'identification HTTPS ait fini pour montrer la page Balance.
    if (!isfinite(s.weight_g) || s.weight_g < AUTO_SCALE_SHOW_G ||
        s.weight_g > 5000.0f || !auto_scale_armed) {
        auto_scale_loaded_since_ms = 0;
        return;
    }
    if (auto_scale_loaded_since_ms == 0) auto_scale_loaded_since_ms = now;
    if ((uint32_t)(now - auto_scale_loaded_since_ms) < AUTO_SCALE_STABLE_MS)
        return;

    // manual_health_screen peut rester vrai apres un retour depuis les reglages
    // sur des versions precedentes. Le controle du stage HOME ci-dessous
    // suffit a empecher le basculement depuis une autre page.
    if (demo_state != D_HOME || manual_scale_screen ||
        live_session_screen || offline_alert_screen || offline_saved_screen ||
        nfc_dirty_screen || existing_spool_selector_open ||
        wifi_setup_screen_active || nfc_maintenance_scan_active ||
        nfc_session_owned || dual_pending || recycle_create.offer_active ||
        recycle_create.product_mode || tare_overlay_active || cal_wait_active ||
        nfc_dirty_selected_index >= 0) return;

    // Ne changer de page que lorsque l'accueil est effectivement affiche
    // ET qu'aucun popup modal n'est pose dessus.
    lvgl_port_lock(-1);
    const bool can_open = w3v03_ui_is_home_unobstructed();
    if (can_open) w3v03_ui_set_stage(W3V03_STAGE_SCALE);
    lvgl_port_unlock();
    if (!can_open) {
        static uint32_t last_auto_view_warning_ms = 0;
        if (!last_auto_view_warning_ms || (uint32_t)(now-last_auto_view_warning_ms)>=5000UL) {
            W3_LOG.println("[W3 AUTO-SCALE] attente page accueil libre avant ouverture Balance");
            last_auto_view_warning_ms=now;
        }
        return;
    }

    const uint32_t ui_open_delay = millis() - auto_scale_loaded_since_ms;
    manual_scale_screen = true;
    auto_scale_opened = true;
    manual_health_screen = false;
    offline_alert_screen = false;
    auto_scale_disarm();
    W3_LOG.printf("[W3 AUTO-SCALE] ouverture Balance rapide : %.1f g confirmes (stable=%s, +%lums)\n",
                  (double)s.weight_g, s.stable ? "oui" : "non",
                  (unsigned long)ui_open_delay);
    ui_scale();
}

static bool deadline_active(uint32_t now, uint32_t deadline_ms) {
    return deadline_ms != 0 && (int32_t)(deadline_ms - now) > 0;
}

static void ui_nfc_mode(bool active, bool manual_override) {
    if (
        nfc_ui_state_known &&
        nfc_ui_last_active == active &&
        nfc_ui_last_manual == manual_override
    ) return;

    nfc_ui_state_known = true;
    nfc_ui_last_active = active;
    nfc_ui_last_manual = manual_override;

    lvgl_port_lock(-1);
    w3v03_ui_set_nfc_mode(active, manual_override);
    lvgl_port_unlock();
}

static void ui_bridge_session(
    bool known,
    bool pending,
    int spool_id
) {
    lvgl_port_lock(-1);
    w3v03_ui_set_bridge_session(
        known,
        pending,
        spool_id
    );
    lvgl_port_unlock();
}

static void ui_live_session() {
    lvgl_port_lock(-1);
    w3v03_ui_set_live_session(
        dual_spool_id,
        dual_left_known,
        dual_left_verified,
        dual_right_known,
        dual_right_verified
    );
    lvgl_port_unlock();
}


static void ui_health() {
    lvgl_port_lock(-1);
    w3v03_ui_set_health(
        bridge_ok,
        health_known,
        health_protocol_version,
        health_pending_weight_states,
        health_registered_devices,
        health_uid_cache_entries,
        health_uid_cache_revision,
        health_bambuddy_writes_enabled
    );
    lvgl_port_unlock();
}

static void ui_show_health() {
    lvgl_port_lock(-1);
    w3v03_ui_set_health(
        bridge_ok,
        health_known,
        health_protocol_version,
        health_pending_weight_states,
        health_registered_devices,
        health_uid_cache_entries,
        health_uid_cache_revision,
        health_bambuddy_writes_enabled
    );
    w3v03_ui_set_stage(W3V03_STAGE_HEALTH);
    lvgl_port_unlock();
}

static void ui_encoding(int left_state, int right_state) {
    lvgl_port_lock(-1);
    w3v03_ui_set_encoding(left_state, right_state);
    lvgl_port_unlock();
}

static void handle_action(W3V03Action action);

static W3V03Action ui_take_action() {
    // IMPORTANT:
    // w3v03_ui_take_action() ne touche a AUCUN objet LVGL.
    // Il lit seulement un entier 32 bits alimente par le callback tactile.
    // Ne surtout pas prendre le mutex LVGL ici : cela creait une
    // contention permanente entre la tache reseau et la tache LVGL/touch.
    return w3v03_ui_take_action();
}

static bool service_ui_action_if_pending(const char* checkpoint) {
    const W3V03Action action = ui_take_action();
    if (action == W3V03_ACTION_NONE)
        return false;

    const uint32_t started = millis();
    W3_LOG.printf(
        "[W3 HMI] ACTION handle=%d checkpoint=%s ms=%lu\n",
        (int)action,
        checkpoint ? checkpoint : "?",
        (unsigned long)started
    );

    handle_action(action);

    W3_LOG.printf(
        "[W3 HMI] ACTION done=%d elapsed=%lu ms\n",
        (int)action,
        (unsigned long)(millis() - started)
    );
    return true;
}

static void nfc_print_uid(const uint8_t* uid, uint8_t uid_length) {
    for (uint8_t i = 0; i < uid_length; ++i) {
        if (i) W3_LOG.print(' ');
        if (uid[i] < 0x10) W3_LOG.print('0');
        W3_LOG.print(uid[i], HEX);
    }
}

static String nfc_uid_string(const uint8_t* uid, uint8_t uid_length) {
    static const char* hex = "0123456789ABCDEF";
    String out;
    if (uid_length > 0)
        out.reserve((uid_length * 3) - 1);

    for (uint8_t i = 0; i < uid_length; ++i) {
        if (i) out += ' ';
        out += hex[(uid[i] >> 4) & 0x0F];
        out += hex[uid[i] & 0x0F];
    }
    return out;
}

static void nfc_bridge_reset_side(W3NfcBridgeSideState& state) {
    state.known = false;
    state.present = false;
    state.uid_length = 0;
    state.retry_after_ms = 0;
    memset(state.uid, 0, sizeof(state.uid));
    state.job_token = "";
    state.result_blocked = false;
    state.write_complete = false;
    state.failed_this_presence = false;
    state.write_retry_after_ms = 0;
    state.physical_verified = false;
    state.verified_uid_length = 0;
    state.result_retry_after_ms = 0;
    state.present_since_ms = 0;
    memset(state.verified_uid, 0, sizeof(state.verified_uid));
}

static void nfc_bridge_reset_session() {
    nfc_bridge_reset_side(nfc_bridge_left);
    nfc_bridge_reset_side(nfc_bridge_right);
    nfc_bridge_session_active = false;
    nfc_bridge_session_spool_id = 0;
    nfc_completion_beep_sent = false;
    nfc_preflight_pair = "";
    nfc_preflight_allowed = false;
    nfc_preflight_cancelled = false;
    nfc_recycle_plan = "";
}

static bool nfc_bridge_post_event(
    const char* side,
    bool present,
    const uint8_t* uid,
    uint8_t uid_length
) {
    if (!wifi_ok || !bridge_ok || !dual_pending || dual_spool_id <= 0)
        return false;

    String payload = "{";
    payload += "\"side\":\"" + String(side) + "\",";
    if (uid && uid_length > 0)
        payload += "\"uid\":\"" + nfc_uid_string(uid, uid_length) + "\",";
    else
        payload += "\"uid\":null,";
    payload += "\"level\":\"info\",";
    payload += "\"code\":\"";
    payload += present ? "tag_present" : "tag_removed";
    payload += "\",";
    payload += "\"message\":null";
    payload += "}";

    W3SerialHTTPClient http;
    http.setTimeout(1200);
    if (!w3_bridge_http_begin(http, W3_BRIDGE_DUAL_EVENT_URL)) {
        W3_LOG.printf("[W3 NFC->BRIDGE] %s %s begin failed\n",
                      side, present ? "tag_present" : "tag_removed");
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = http.getString();
    http.end();

    W3_LOG.printf(
        "[W3 NFC->BRIDGE] %s %s HTTP %d",
        side,
        present ? "tag_present" : "tag_removed",
        code
    );
    if (uid && uid_length > 0) {
        W3_LOG.print(" UID=");
        W3_LOG.print(nfc_uid_string(uid, uid_length));
    }
    W3_LOG.println();

    if (code >= 200 && code < 300)
        return true;

    // 409 signifie que la session write_tag a disparu entre le dernier GET
    // de statut et cet evenement. On laisse le prochain poll remettre l'etat
    // a jour, sans transformer cela en panne du Bridge.
    if (code != 409 && body.length()) {
        W3_LOG.print("[W3 NFC->BRIDGE] response: ");
        W3_LOG.println(body);
    }
    return false;
}

static void nfc_bridge_sync_side(
    const char* side,
    const w3::NfcTag& tag,
    W3NfcBridgeSideState& state
) {
    const uint32_t now = millis();
    if (state.retry_after_ms != 0 && (int32_t)(now - state.retry_after_ms) < 0)
        return;

    const bool uid_changed = tag.present && state.known && state.present &&
        (tag.uidLength != state.uid_length ||
         memcmp(tag.uid, state.uid, tag.uidLength) != 0);

    // Au debut d'une session, un tag peut deja etre pose. Le premier passage
    // publie donc l'etat PRESENT sans attendre un nouveau front physique.
    if (!state.known) {
        if (!tag.present) {
            state.known = true;
            state.present = false;
            state.uid_length = 0;
            return;
        }

        if (nfc_bridge_post_event(side, true, tag.uid, tag.uidLength)) {
            state.known = true;
            state.present = true;
            state.uid_length = tag.uidLength;
            memset(state.uid, 0, sizeof(state.uid));
            memcpy(state.uid, tag.uid, tag.uidLength);
            state.retry_after_ms = 0;
            state.failed_this_presence = false;
            state.write_retry_after_ms = 0;
            state.present_since_ms = now;
        } else {
            state.retry_after_ms = now + NFC_BRIDGE_RETRY_MS;
        }
        return;
    }

    if (state.present && (!tag.present || uid_changed)) {
        if (!nfc_bridge_post_event(side, false, state.uid, state.uid_length)) {
            state.retry_after_ms = now + NFC_BRIDGE_RETRY_MS;
            return;
        }

        state.present = false;
        state.uid_length = 0;
        memset(state.uid, 0, sizeof(state.uid));
        state.retry_after_ms = 0;
        state.failed_this_presence = false;
        state.write_retry_after_ms = 0;
        state.present_since_ms = 0;
    }

    if (tag.present && (!state.present || uid_changed)) {
        if (nfc_bridge_post_event(side, true, tag.uid, tag.uidLength)) {
            state.present = true;
            state.uid_length = tag.uidLength;
            memset(state.uid, 0, sizeof(state.uid));
            memcpy(state.uid, tag.uid, tag.uidLength);
            state.retry_after_ms = 0;
            state.failed_this_presence = false;
            state.write_retry_after_ms = 0;
            state.present_since_ms = now;
        } else {
            state.retry_after_ms = now + NFC_BRIDGE_RETRY_MS;
        }
    }
}


static int nfc_hex_nibble(char c) {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
    if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
    return -1;
}

static bool nfc_hex_decode(const String& hex, uint8_t* out, size_t outLength) {
    if (!out || hex.length() != outLength * 2)
        return false;

    for (size_t i = 0; i < outLength; ++i) {
        const int hi = nfc_hex_nibble(hex[i * 2]);
        const int lo = nfc_hex_nibble(hex[i * 2 + 1]);
        if (hi < 0 || lo < 0)
            return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    return true;
}


static String nfc_hex_encode(const uint8_t* data, size_t length) {
    static const char HEX_DIGITS[] = "0123456789ABCDEF";
    String out;
    if (!data || !length) return out;
    out.reserve(length * 2);
    for (size_t i = 0; i < length; ++i) {
        out += HEX_DIGITS[(data[i] >> 4) & 0x0F];
        out += HEX_DIGITS[data[i] & 0x0F];
    }
    return out;
}

// P31: prefer the verified, already-connected HTTP/TLS transport after
// process-weigh. A failed probe MUST leave both NFC tags unmodified.
static bool w3_p31_probe_tls_post(const String& payload, int& code, String& response);
static bool nfc_probe_post_json(const String& payload, String& response) {
    response = "";
    if (!wifi_ok || !bridge_ok) return false;
    int code=-1;
    if (!w3_p31_probe_tls_post(payload,code,response)) {
        const String base=w3_bridge_base_url();
        const size_t largest=heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        // Do not open a SECOND mbedTLS socket if the internal heap is
        // fragmented. A missing probe is NOT permission to erase a tag.
        if (base.startsWith("https://") && largest<60000U) {
            W3_LOG.printf("[W3 P31] NFC probe refusee: pas de TLS reutilisable largest=%u\n",
                (unsigned)largest);
            return false;
        }
        W3SerialHTTPClient http;
        http.setTimeout(5000);
        if (!w3_bridge_http_begin(http, W3_BRIDGE_NFC_PROBE_URL)) return false;
        http.addHeader("Content-Type", "application/json");
        code=W3_AUTH_POST(http,payload);
        if (code>0) response=http.getString();
        http.end();
    }
    W3_LOG.printf("[W3 NFC-PROBE] decode HTTP %d bytes=%u\n", code,
                  static_cast<unsigned>(response.length()));
    return code==200;
}

static bool nfc_probe_fetch_bambu_keys(
    const w3::NfcTag& tag, uint8_t sector0[6], uint8_t sector1[6]
) {
    if (!wifi_ok || !bridge_ok || !tag.present || tag.uidLength != 4) return false;
    String uid = nfc_uid_string(tag.uid, tag.uidLength);
    uid.replace(" ", "");
    String url = String(W3_BRIDGE_NFC_PROBE_BAMBU_KEYS_BASE_URL) + "/" + uid;

    W3SerialHTTPClient http;
    http.setTimeout(3000);
    if (!w3_bridge_http_begin(http, url)) return false;
    const int code = W3_AUTH_GET(http);
    const String body = http.getString();
    http.end();
    if (code != 200) {
        W3_LOG.printf("[W3 NFC-PROBE] Bambu keys HTTP %d\n", code);
        return false;
    }

    const String key0 = extract_json_string(body, "sector0_key");
    const String key1 = extract_json_string(body, "sector1_key");
    return nfc_hex_decode(key0, sector0, 6) && nfc_hex_decode(key1, sector1, 6);
}

template <typename ReaderT>
static void nfc_universal_probe_side(
    const char* side, ReaderT& reader, const w3::NfcTag& tag
) {
    if (!tag.present || !wifi_ok || !bridge_ok) return;

    nfc_probe_last_response_valid = false;
    nfc_probe_last_external_candidate = false;
    nfc_probe_last_safe_to_overwrite = false;

    String uid = nfc_uid_string(tag.uid, tag.uidLength);
    String uidCompact = uid;
    uidCompact.replace(" ", "");
    W3_LOG.printf(
        "[W3 NFC-PROBE] %s UID=%s ATQA=%02X%02X SAK=%02X read-only\n",
        side, uid.c_str(), tag.sensRes[0], tag.sensRes[1], tag.selRes
    );

    // Bambu Lab uses MIFARE Classic 1K (4-byte UID, SAK 0x08).
    if (tag.uidLength == 4 && tag.selRes == 0x08) {
        uint8_t key0[6] = {};
        uint8_t key1[6] = {};
        if (!nfc_probe_fetch_bambu_keys(tag, key0, key1)) {
            W3_LOG.println("[W3 NFC-PROBE] Bambu key derivation unavailable");
            return;
        }

        const uint8_t blocksWanted[] = {1, 2, 4, 5, 6};
        uint8_t blocks[5][16] = {};
        bool ok = true;
        for (size_t i = 0; i < 5; ++i) {
            const uint8_t block = blocksWanted[i];
            const uint8_t* key = block < 4 ? key0 : key1;
            if (!reader.readMifareClassicBlock(block, key, blocks[i])) {
                W3_LOG.printf("[W3 NFC-PROBE] MIFARE read failed block=%u\n", block);
                ok = false;
                break;
            }
        }
        if (!ok) return;

        String payload = "{";
        payload += "\"side\":\"" + String(side) + "\",";
        payload += "\"uid\":\"" + uidCompact + "\",";
        payload += "\"technology\":\"mifare_classic_1k\",";
        payload += "\"tag_kind\":\"MIFARE Classic 1K\",";
        payload += "\"sel_res\":" + String(tag.selRes) + ",";
        payload += "\"mifare_blocks\":{";
        for (size_t i = 0; i < 5; ++i) {
            if (i) payload += ',';
            payload += "\"" + String(blocksWanted[i]) + "\":\"";
            payload += nfc_hex_encode(blocks[i], 16);
            payload += "\"";
        }
        payload += "}}";

        String response;
        if (nfc_probe_post_json(payload, response)) {
            W3_LOG.print("[W3 NFC-PROBE] RESULT ");
            W3_LOG.println(response);
            nfc_external_prefill_open(response, side, uidCompact);
        }
        return;
    }

    // NTAG21x / NFC Forum Type 2: read enough user memory for TigerTag,
    // OpenSpool, current OpenTag3D core fields and the Wylyn3D combined NDEF.
    const w3::Ntag21xKind kind = reader.identifyNtag21x();
    size_t bytesToRead = 0;
    if (kind == w3::Ntag21xKind::NTAG213) bytesToRead = 144;
    else if (kind == w3::Ntag21xKind::NTAG215) bytesToRead = 504;
    else if (kind == w3::Ntag21xKind::NTAG216) bytesToRead = 888;

    if (bytesToRead == 0) {
        W3_LOG.printf("[W3 NFC-PROBE] unsupported ISO14443A tag kind=%s\n",
                      w3::ntag21xKindName(kind));
        return;
    }

    uint8_t* userData = static_cast<uint8_t*>(malloc(bytesToRead));
    if (!userData) {
        W3_LOG.printf("[W3 NFC-PROBE] allocation %u bytes failed\n",
                      static_cast<unsigned>(bytesToRead));
        return;
    }
    const bool readOk = reader.readUserPages(4, userData, bytesToRead);
    if (!readOk) {
        free(userData);
        W3_LOG.printf("[W3 NFC-PROBE] Type2 read failed kind=%s\n",
                      w3::ntag21xKindName(kind));
        return;
    }

    String payload = "{";
    payload += "\"side\":\"" + String(side) + "\",";
    payload += "\"uid\":\"" + uidCompact + "\",";
    payload += "\"technology\":\"type2\",";
    payload += "\"tag_kind\":\"" + String(w3::ntag21xKindName(kind)) + "\",";
    payload += "\"sel_res\":" + String(tag.selRes) + ",";
    payload += "\"user_data_hex\":\"" + nfc_hex_encode(userData, bytesToRead) + "\"}";
    free(userData);

    String response;
    if (nfc_probe_post_json(payload, response)) {
        W3_LOG.print("[W3 NFC-PROBE] RESULT ");
        W3_LOG.println(response);
        nfc_external_prefill_open(response, side, uidCompact);
    }
}

static bool nfc_bridge_post_write_result(
    const char* side,
    const uint8_t* uid,
    uint8_t uid_length,
    bool success,
    const char* message
) {
    if (!wifi_ok || !bridge_ok || !dual_pending || dual_spool_id <= 0 ||
        !uid || uid_length == 0) {
        return false;
    }

    String payload = "{";
    payload += "\"side\":\"" + String(side) + "\",";
    payload += "\"spool_id\":" + String(dual_spool_id) + ",";
    payload += "\"uid\":\"" + nfc_uid_string(uid, uid_length) + "\",";
    const String& token = strcmp(side, "left") == 0 ? nfc_bridge_left.job_token : nfc_bridge_right.job_token;
    payload += "\"job_token\":\"" + token + "\",";
    payload += "\"success\":";
    payload += success ? "true" : "false";
    payload += ",\"message\":";
    if (message && *message)
        payload += "\"" + json_escape(String(message)) + "\"";
    else
        payload += "null";
    payload += "}";

    W3SerialHTTPClient http;
    http.setTimeout(1800);
    if (!w3_bridge_http_begin(http, W3_BRIDGE_DUAL_WRITE_RESULT_URL)) {
        W3_LOG.printf("[W3 NFC-WRITE] %s result begin failed\n", side);
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = http.getString();
    http.end();

    W3_LOG.printf(
        "[W3 NFC-WRITE] %s write-result success=%s HTTP %d\n",
        side, success ? "true" : "false", code
    );

    if (code >= 200 && code < 300) {
        // Le second write-result renvoie complete ET consomme le pending.
        // Ne jamais exiger de representer des tags deja retires.
        if (success && !nfc_session_owned && live_session_screen &&
            extract_json_string(body,"status")=="complete" &&
            extract_json_int(body,"spool_id")==dual_spool_id) {
            w3_p21d_complete_spool_id=dual_spool_id;
            w3_p21e_post_encode_hold=true;
            w3_p21e_unload_since_ms=0;
            W3_LOG.printf("[W3 P21E] fin NFC spool=%d: attente retrait complet avant rearmement\n",dual_spool_id);
            w3_p21d_complete_home_after_ms=millis()+1800UL;
            W3_LOG.printf("[W3 P21D] dual verified spool=%d -> home after 1800ms\n",
                          dual_spool_id);
        }
        return true;
    }

    if (code >= 400 && code < 500 && code != 408 && code != 429) {
        W3NfcBridgeSideState& blocked = strcmp(side, "left") == 0 ? nfc_bridge_left : nfc_bridge_right;
        blocked.result_blocked = true;
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_notice("Le Bridge a refuse le resultat. Encodage suspendu. Verifier la session dans le Bridge.", false);
        lvgl_port_unlock();
    }
    if (body.length()) {
        W3_LOG.print("[W3 NFC-WRITE] result response: ");
        W3_LOG.println(body);
    }
    return false;
}

static bool nfc_same_uid(const w3::NfcTag& tag, const uint8_t* uid, uint8_t uidLength) {
    return tag.present && uid && uidLength > 0 &&
           tag.uidLength == uidLength &&
           memcmp(tag.uid, uid, uidLength) == 0;
}

struct W3NfcWriteJob {
    const char* side = nullptr;
    w3::NfcHsuReader* reader = nullptr;
    W3NfcBridgeSideState* state = nullptr;

    uint8_t uid[10] = {};
    uint8_t uid_length = 0;

    int start_page = 0;
    int end_page = 0;
    int write_bytes = 0;
    uint8_t* write_data = nullptr;

    uint32_t cycle_start_ms = 0;
    uint32_t job_http_ms = 0;

    bool already_matches = false;
    bool write_ok = false;
    bool verify_ok = false;

    uint32_t precheck_ms = 0;
    uint32_t write_ms = 0;
    uint32_t verify_ms = 0;
    uint32_t physical_ms = 0;

    volatile bool worker_done = false;
};


// WYLYN3D_DUAL_PHYSICAL_PARALLEL_V1
//
// Phase 1 : preparation Bridge, volontairement sequentielle.
// Aucune ecriture physique n'est faite ici.
static bool nfc_bridge_prepare_write_side(
    const char* side,
    w3::NfcHsuReader& reader,
    const w3::NfcTag& tag,
    W3NfcBridgeSideState& state,
    bool bridgeVerifiedKnown,
    bool bridgeVerified,
    W3NfcWriteJob& job
) {
    w3_backup_last_nfc_hint = w3backup::NfcAssociationHint{};
    if (state.write_complete || state.result_blocked)
        return false;

    const uint32_t now = millis();

    // Si l'ecriture physique a deja ete verifiee, ne jamais reecrire
    // uniquement parce que l'acquittement HTTP a echoue.
    if (state.physical_verified) {
        if (
            state.result_retry_after_ms != 0 &&
            (int32_t)(now - state.result_retry_after_ms) < 0
        ) {
            return false;
        }

        if (nfc_bridge_post_write_result(
                side,
                state.verified_uid,
                state.verified_uid_length,
                true,
                nullptr
            )) {
            state.write_complete = true;
            state.physical_verified = false;
            state.result_retry_after_ms = 0;
        } else {
            state.result_retry_after_ms =
                millis() + NFC_BRIDGE_RETRY_MS;
        }

        return false;
    }

    if (bridgeVerifiedKnown && bridgeVerified) {
        state.write_complete = true;
        state.physical_verified = false;
        return false;
    }

    if (
        !state.known ||
        !state.present ||
        state.failed_this_presence ||
        !nfc_same_uid(tag, state.uid, state.uid_length)
    ) {
        return false;
    }

    if (
        state.write_retry_after_ms != 0 &&
        (int32_t)(now - state.write_retry_after_ms) < 0
    ) {
        return false;
    }

    static constexpr uint32_t NFC_WRITE_STABLE_MS = 200;

    if (
        state.present_since_ms == 0 ||
        now - state.present_since_ms < NFC_WRITE_STABLE_MS
    ) {
        return false;
    }

    if (state.uid_length != 7) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s REJECT UID=%s: NTAG215 requis (UID %u octets)\n",
            side,
            nfc_uid_string(
                state.uid,
                state.uid_length
            ).c_str(),
            static_cast<unsigned>(
                state.uid_length
            )
        );

        state.failed_this_presence = true;
        return false;
    }

    const w3::Ntag21xKind tagKind =
        reader.identifyNtag21x();

    W3_LOG.printf(
        "[W3 NFC-WRITE] %s tag-type=%s UID=%s\n",
        side,
        w3::ntag21xKindName(tagKind),
        nfc_uid_string(
            state.uid,
            state.uid_length
        ).c_str()
    );

    if (tagKind != w3::Ntag21xKind::NTAG215) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s REJECT: NTAG215 requis, detecte=%s - retirer le tag\n",
            side,
            w3::ntag21xKindName(tagKind)
        );

        state.failed_this_presence = true;
        return false;
    }

    String uidPath =
        nfc_uid_string(
            state.uid,
            state.uid_length
        );

    uidPath.replace(" ", "%20");

    String url =
        String(W3_BRIDGE_DUAL_WRITE_JOB_BASE_URL) +
        "/" + side + "/" + uidPath;

    W3SerialHTTPClient http;
    http.setTimeout(2000);

    if (!w3_bridge_http_begin(http, url)) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s write-job begin failed\n",
            side
        );

        state.write_retry_after_ms =
            now + NFC_BRIDGE_RETRY_MS;

        return false;
    }

    job.cycle_start_ms = millis();
    const uint32_t tJobHttpStart = millis();
    const int code = W3_AUTH_GET(http);
    const String body = http.getString();

    http.end();

    job.job_http_ms =
        millis() - tJobHttpStart;

    W3_LOG.printf(
        "[W3 NFC-TIME] %s write_job_http=%lu ms HTTP=%d\n",
        side,
        static_cast<unsigned long>(
            job.job_http_ms
        ),
        code
    );

    if (code != 200) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s write-job HTTP %d\n",
            side,
            code
        );

        if (body.length()) {
            W3_LOG.print(
                "[W3 NFC-WRITE] write-job response: "
            );
            W3_LOG.println(body);
        }

        if (
            code >= 400 &&
            code < 500 &&
            code != 408 &&
            code != 429
        ) {
            state.failed_this_presence = true;
            state.write_retry_after_ms = 0;
        } else {
            state.write_retry_after_ms =
                now + NFC_BRIDGE_RETRY_MS;
        }

        return false;
    }

    bool pendingFound = false;

    const bool pending =
        extract_json_bool(
            body,
            "pending",
            &pendingFound
        );

    const int spoolId =
        extract_json_int(
            body,
            "spool_id"
        );

    const int startPage =
        extract_json_int(
            body,
            "write_start_page"
        );

    const int endPage =
        extract_json_int(
            body,
            "write_end_page"
        );

    const int writeBytes =
        extract_json_int(
            body,
            "write_bytes"
        );

    const String writeHex =
        extract_json_string(
            body,
            "write_user_data_hex"
        );

    const String jobToken =
        extract_json_string(
            body,
            "job_token"
        );

    if (
        !pendingFound ||
        !pending ||
        spoolId != dual_spool_id ||
        jobToken.length() != 32 ||
        startPage < 4 ||
        endPage < startPage ||
        endPage > 111 ||
        writeBytes <= 0 ||
        writeBytes > 504 ||
        (writeBytes % 4) != 0 ||
        writeHex.length() !=
            static_cast<size_t>(writeBytes) * 2 ||
        endPage !=
            startPage + (writeBytes / 4) - 1
    ) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s job invalide pending=%d spool=%d pages=%d..%d bytes=%d hex=%u\n",
            side,
            pending ? 1 : 0,
            spoolId,
            startPage,
            endPage,
            writeBytes,
            static_cast<unsigned>(
                writeHex.length()
            )
        );

        state.write_retry_after_ms =
            now + NFC_BRIDGE_RETRY_MS;

        return false;
    }

    uint8_t* writeData =
        static_cast<uint8_t*>(
            malloc(
                static_cast<size_t>(
                    writeBytes
                )
            )
        );

    if (!writeData) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s allocation %d bytes impossible\n",
            side,
            writeBytes
        );

        state.write_retry_after_ms =
            now + NFC_BRIDGE_RETRY_MS;

        return false;
    }

    if (
        !nfc_hex_decode(
            writeHex,
            writeData,
            static_cast<size_t>(
                writeBytes
            )
        )
    ) {
        free(writeData);

        W3_LOG.printf(
            "[W3 NFC-WRITE] %s write_user_data_hex invalide\n",
            side
        );

        state.write_retry_after_ms =
            now + NFC_BRIDGE_RETRY_MS;

        return false;
    }

    state.job_token = jobToken;
    state.write_retry_after_ms = 0;

    job.side = side;
    job.reader = &reader;
    job.state = &state;

    job.uid_length = state.uid_length;

    memset(
        job.uid,
        0,
        sizeof(job.uid)
    );

    memcpy(
        job.uid,
        state.uid,
        state.uid_length
    );

    job.start_page = startPage;
    job.end_page = endPage;
    job.write_bytes = writeBytes;
    job.write_data = writeData;

    W3_LOG.printf(
        "[W3 NFC-WRITE] %s PREPARED spool=%d UID=%s pages=%d..%d bytes=%d\n",
        side,
        dual_spool_id,
        nfc_uid_string(
            job.uid,
            job.uid_length
        ).c_str(),
        startPage,
        endPage,
        writeBytes
    );

    return true;
}


// Phase 2 : uniquement PN532 + NTAG.
// Aucun HTTP, aucun LVGL, aucune modification du Bridge.
// FIX-N-RF1: operation physique sequentielle; aucun worker NFC concurrent.
static void nfc_execute_physical_job(
    W3NfcWriteJob& job
) {
    if (
        !job.reader ||
        !job.write_data ||
        job.write_bytes <= 0
    ) {
        job.write_ok = false;
        job.verify_ok = false;
        job.worker_done = true;
        return;
    }

    const uint32_t tPhysicalStart =
        millis();

    const uint32_t tPrecheckStart =
        millis();

    job.already_matches =
        job.reader->verifyUserPages(
            static_cast<uint8_t>(
                job.start_page
            ),
            job.write_data,
            static_cast<size_t>(
                job.write_bytes
            )
        );

    job.precheck_ms =
        millis() - tPrecheckStart;

    job.write_ms = 0;
    job.write_ok =
        job.already_matches;

    if (!job.already_matches) {
        const uint32_t tWriteStart =
            millis();

        job.write_ok =
            job.reader->writeUserPages(
                static_cast<uint8_t>(
                    job.start_page
                ),
                job.write_data,
                static_cast<size_t>(
                    job.write_bytes
                )
            );

        job.write_ms =
            millis() - tWriteStart;
    }

    job.verify_ms = 0;
    job.verify_ok =
        job.already_matches;

    if (
        !job.already_matches &&
        job.write_ok
    ) {
        const uint32_t tVerifyStart =
            millis();

        job.verify_ok =
            job.reader->verifyUserPages(
                static_cast<uint8_t>(
                    job.start_page
                ),
                job.write_data,
                static_cast<size_t>(
                    job.write_bytes
                )
            );

        job.verify_ms =
            millis() - tVerifyStart;
    }

    job.physical_ms =
        millis() - tPhysicalStart;

    W3_LOG.printf(
        "[W3 NFC-TIME] %s bytes=%d precheck=%lu ms write=%lu ms verify=%lu ms physical=%lu ms already=%s\n",
        job.side,
        job.write_bytes,
        static_cast<unsigned long>(
            job.precheck_ms
        ),
        static_cast<unsigned long>(
            job.write_ms
        ),
        static_cast<unsigned long>(
            job.verify_ms
        ),
        static_cast<unsigned long>(
            job.physical_ms
        ),
        job.already_matches
            ? "yes"
            : "no"
    );

    free(job.write_data);
    job.write_data = nullptr;

    job.worker_done = true;
}


// Phase 3 : resultat Bridge.
// Toujours executee dans la tache principale, donc les deux POST
// finaux restent strictement sequentiels.
static void nfc_bridge_finish_write_job(
    W3NfcWriteJob& job
) {
    if (!job.state)
        return;

    W3NfcBridgeSideState& state =
        *job.state;

    if (job.write_ok && job.verify_ok) {
        W3_LOG.printf(
            "[W3 NFC-WRITE] %s VERIFY OK\n",
            job.side
        );

        state.physical_verified = true;
        state.verified_uid_length =
            job.uid_length;

        memset(
            state.verified_uid,
            0,
            sizeof(state.verified_uid)
        );

        memcpy(
            state.verified_uid,
            job.uid,
            job.uid_length
        );

        const uint32_t tResultHttpStart =
            millis();

        const bool resultOk =
            nfc_bridge_post_write_result(
                job.side,
                state.verified_uid,
                state.verified_uid_length,
                true,
                nullptr
            );

        const uint32_t resultHttpMs =
            millis() - tResultHttpStart;

        const uint32_t totalCycleMs =
            millis() - job.cycle_start_ms;

        W3_LOG.printf(
            "[W3 NFC-TIME] %s result_http=%lu ms TOTAL_JOB_TO_ACK=%lu ms\n",
            job.side,
            static_cast<unsigned long>(
                resultHttpMs
            ),
            static_cast<unsigned long>(
                totalCycleMs
            )
        );

        if (resultOk) {
            state.write_complete = true;
            state.physical_verified = false;
            state.result_retry_after_ms = 0;
        } else {
            state.result_retry_after_ms =
                millis() + NFC_BRIDGE_RETRY_MS;
        }

        return;
    }

    const char* errorMessage =
        job.write_ok
            ? "verify_failed"
            : "write_failed";

    W3_LOG.printf(
        "[W3 NFC-WRITE] %s %s - retirer puis representer le tag pour reessayer\n",
        job.side,
        errorMessage
    );

    nfc_bridge_post_write_result(
        job.side,
        job.uid,
        job.uid_length,
        false,
        errorMessage
    );

    state.failed_this_presence = true;
}


// Wrapper historique pour le mode 1 tag.
// Son comportement fonctionnel reste sequentiel.
static void nfc_bridge_write_side(
    const char* side,
    w3::NfcHsuReader& reader,
    const w3::NfcTag& tag,
    W3NfcBridgeSideState& state,
    bool bridgeVerifiedKnown,
    bool bridgeVerified
) {
    W3NfcWriteJob job;

    if (
        !nfc_bridge_prepare_write_side(
            side,
            reader,
            tag,
            state,
            bridgeVerifiedKnown,
            bridgeVerified,
            job
        )
    ) {
        return;
    }

    nfc_execute_physical_job(job);
    nfc_bridge_finish_write_job(job);
}


// FIX-N-RF1: the two PN532 readers face each other in the final scale.
// Physical jobs MUST run serially, so the driver's exclusive RF ownership
// always holds during the full precheck/write/read-back. HTTP remains sequential.
// The original concurrent worker is intentionally removed.
static void nfc_bridge_write_pair_sequential_rf() {
    W3NfcWriteJob leftJob;
    W3NfcWriteJob rightJob;

    const bool leftReady = nfc_bridge_prepare_write_side(
        "left", nfc.left(), nfc.left().tag(), nfc_bridge_left,
        dual_left_known, dual_left_verified, leftJob);
    const bool rightReady = nfc_bridge_prepare_write_side(
        "right", nfc.right(), nfc.right().tag(), nfc_bridge_right,
        dual_right_known, dual_right_verified, rightJob);

    if (!leftReady && !rightReady) return;
    if (!nfc.rfHealthy()) {
        W3_LOG.println("[W3 NFC-RF] write pair refused: RF safety latched");
        if (leftReady && leftJob.write_data) free(leftJob.write_data);
        if (rightReady && rightJob.write_data) free(rightJob.write_data);
        return;
    }

    const uint32_t pairPhysicalStart = millis();
    if (leftReady) nfc_execute_physical_job(leftJob);
    if (rightReady) nfc_execute_physical_job(rightJob);
    W3_LOG.printf("[W3 NFC-RF] PHYSICAL SEQUENTIAL elapsed=%lu ms L=%lu R=%lu\n",
        static_cast<unsigned long>(millis() - pairPhysicalStart),
        static_cast<unsigned long>(leftJob.physical_ms),
        static_cast<unsigned long>(rightJob.physical_ms));

    // Authoritative Bridge ACKs only after *each* physical verify succeeded.
    if (leftReady) nfc_bridge_finish_write_job(leftJob);
    if (rightReady) nfc_bridge_finish_write_job(rightJob);
}


// V1.8.73 : une transaction autoritaire par passage de bobine.
// On ne rearme pas sur un simple clignotement PN532 : les deux tags
// doivent avoir disparu ET la balance etre vide durant 1,5 seconde.
// Tant qu'une mesure Bambuddy n'a pas ete verifiee sur les deux tags,
// son event_id reste fixe, meme si le champ NFC disparait brievement.
static bool w3_u177_auto_authorized = false;
static bool w3_u177_auto_started = false;
static bool w3_u177_auto_completed = false;
static int w3_u177_auto_approved_g = -1;
static int w3_u177_auto_spool_id = 0;
static String w3_u177_auto_pair;
static String w3_u177_display_pair;  // Paire autorisee pour les infos ecran.
static String w3_u177_auto_candidate_pair;
static uint32_t w3_u177_auto_candidate_since_ms = 0;
static uint32_t w3_p34_candidate_last_seen_ms = 0;
static uint8_t w3_p34_candidate_left_uid[7] = {};
static uint8_t w3_p34_candidate_right_uid[7] = {};
static bool w3_p34_candidate_uids_cached = false;
static uint32_t w3_u177_auto_unload_since_ms = 0;
static String w3_u177_auto_weight_event_id;
// Priorite courte aux trois etapes de pesage en ligne, sans toucher
// au protocole autoritaire, aux retries d'echec ni a la verification NFC.
static uint32_t w3_u177_auto_fast_since_ms = 0;

// Fonction definie dans w3_station_sync_internal.h, inclus plus bas.
static String station_pair_key();
static bool w3_u177_auto_weight_ok() {
    const w3::ScaleState& v = scale.state();
    return v.online && v.valid && v.tare_ok && v.cal_ok &&
           v.stable && !v.fault &&
           v.weight_g >= 30.0f && v.weight_g <= 5000.0f;
}
static bool w3_u177_auto_ready() {
    if (!w3_u177_auto_started || w3_u177_auto_completed ||
        !w3_u177_auto_pair.length() ||
        station_pair_key() != w3_u177_auto_pair ||
        !w3_u177_auto_weight_ok()) return false;
    if (w3_u177_auto_approved_g > 0) {
        const int delta = (int)lroundf(scale.state().weight_g) - w3_u177_auto_approved_g;
        if (delta < -W3_U177_AUTO_MAX_DELTA_G ||
            delta > W3_U177_AUTO_MAX_DELTA_G) return false;
    }
    return true;
}
static bool w3_u177_auto_guard() {
    return w3_u177_auto_authorized && w3_u177_auto_spool_id > 0 &&
           w3_u177_auto_ready();
}
// Finalisation d'une session de creation ou refill explicitement confirmee
// et physiquement terminee. Distincte du trigger AUTO "bobine connue".
static bool w3_u177_manual_weight_finalizing() {
    return nfc_session_completed && nfc_session_spool_id > 0 &&
           !nfc_session_owned && !w3_u177_auto_authorized &&
           !recycle_create.sync_blocked && demo_state == D_DONE;
}
#include "w3_u177_online_policy.h"
// FIX-G: the station NFC sync transport is defined after the catalogue TLS
// owner below. station_request() may use it only for allowlisted NFC routes.
static bool w3_p24_nfc_station_request(const char* route,const String& payload,
    String& response,bool get,uint32_t timeout_ms,int& code);
#include "w3_station_sync_internal.h"

// Appeler pendant les phases avec ou sans scan NFC.
static void w3_u177_auto_check_unload() {
    if (!w3_u177_auto_started) return;
    const auto& v = scale.state();
    const bool no_tags = !nfc.left().tag().present && !nfc.right().tag().present;
    const bool really_empty = v.online && v.valid && v.tare_ok && v.cal_ok &&
                              !v.fault && v.weight_g < W3_U177_AUTO_EMPTY_G;
    const uint32_t now = millis();
    if (!w3_u177_online_unload_confirmed(
            no_tags, really_empty, now, W3_U177_AUTO_UNLOAD_MS,
            &w3_u177_auto_unload_since_ms)) return;
    if (weight_sync.measured && (!weight_sync.left_done || !weight_sync.right_done)) {
        if (weight_sync.refused) {
            // Un "pending=false" ne prouve PAS qu'un tag est a jour.
            // Ne pas promettre une reprise DIRTY inexistante : les deux
            // acquittements physiques manquent sur ce passage.
            W3_LOG.printf("[W3 AUTO] NON VERIFIE spool=%d : Bambuddy OK, job NFC absent/refuse, retirer puis reposer pour reprendre\n",
                          w3_u177_auto_spool_id);
        } else {
            W3_LOG.printf("[W3 AUTO] INCOMPLET spool=%d : Bambuddy OK, tags non verifies; verifier NFC DIRTY\n",
                          w3_u177_auto_spool_id);
        }
        nfc_dirty_last_check_ms = 0;
    }
    // L'ancienne affectation est durable AVANT de liberer la session NFC.
    // Sinon une nouvelle bobine peut prendre sa place pendant qu'une seconde
    // boucle attend la stabilite U177 / une requete HTTPS.
    if (!dest_commit_confirmed_unload(w3_u177_auto_spool_id)) {
        static uint32_t last_dest_error_ms=0;
        if (!last_dest_error_ms || (uint32_t)(now-last_dest_error_ms)>=5000UL) {
            W3_LOG.printf("[W3 DEST] BLOQUE : spool=%d non sauve; session NFC NON rearmee\n",
                          w3_u177_auto_spool_id);
            last_dest_error_ms=now;
        }
        return;
    }
    W3_LOG.printf("[W3 AUTO] REARMEMENT apres retrait spool=%d et plateau vide\n",
                  w3_u177_auto_spool_id);
    w3_u177_auto_started = false;
    // Rearmer le bip seulement apres retrait reel + destination Stock en NVS.
    w3_audio_weigh_signaled_this_pass = false;
    w3_u177_auto_authorized = false;
    w3_u177_auto_completed = false;
    w3_u177_auto_approved_g = -1;
    w3_u177_auto_spool_id = 0;
    w3_u177_auto_pair = "";
    w3_u177_display_pair = "";
    w3_u177_auto_candidate_pair = "";
    w3_u177_auto_candidate_since_ms = 0;
    w3_p34_candidate_last_seen_ms = 0;
    w3_p34_candidate_uids_cached = false;
    w3_u177_auto_unload_since_ms = 0;
    w3_u177_auto_weight_event_id = "";
    w3_u177_auto_fast_since_ms = 0;
    w3_p8_pair_ready_at_ms = 0;
    weight_sync = W3WeightSyncState();
    // Apres retrait confirme, ne pas afficher les infos de la bobine
    // precedente lors de la prochaine pesee sans tags.
    lvgl_port_lock(-1);
    w3v03_ui_clear_known_spool();
    lvgl_port_unlock();
}


// V1.8.94P9 : indication NON autoritaire de disponibilite de la balance.
// 0 attente/indisponible, 1 prete, 2 session en cours, 3 pesee finie : retrait.
// Jamais de reset NVS, ni de demarrage NFC, ni de test HTTP dans ce service.
// Seul w3_u177_auto_check_unload() libere une session apres confirmation
// conjointe : tags absents, plateau vide 1,5s, Stock persiste en NVS.
static void w3_p8_ready_indicator_service() {
    const auto& v = scale.state();
    const bool healthy = !scale.isSimulated() && v.online && v.valid &&
        v.tare_ok && v.cal_ok && !v.fault && !auto_tare_pending &&
        !w3_m5_u177_cal_busy() && !tare_overlay_active &&
        !zero_touch_active && !cal_wait_active;
    const bool empty = healthy && v.stable && isfinite(v.weight_g) &&
        fabsf(v.weight_g) <= AUTO_SCALE_EMPTY_G;
    const bool no_tags = !nfc.left().tag().present &&
                         !nfc.right().tag().present;
    const bool normal_session = demo_state == D_HOME &&
        !nfc_session_owned && !dual_pending &&
        !nfc_bridge_session_active &&
        !nfc_maintenance_scan_active &&
        !recycle_create.offer_active && !recycle_create.product_mode &&
        !recycle_create.sync_blocked && !external_create.active &&
        nfc_dirty_selected_index < 0;

    int indicator = 0;
    // Une pesee terminee en NVS reste retirable meme si le Wi-Fi tombe
    // pendant que l'utilisateur decharge : pas de dependance reseau au bip.
    if (normal_session && w3_p21e_post_encode_hold) {
        indicator = 3; // tags graves: retirer sans demarrer une seconde pesee
    } else if (normal_session && w3_u177_auto_started && w3_u177_auto_completed) {
        indicator = 3;
    } else if (normal_session && healthy && wifi_ok && bridge_ok) {
        if (w3_u177_auto_started || dest_waiting_for_unload() ||
            !no_tags || (isfinite(v.weight_g) && v.weight_g >= 25.0f)) {
            indicator = 2; // en cours, NE PAS afficher pret
        } else if (empty && no_tags && !w3_u177_auto_started &&
                   !dest_waiting_for_unload() &&
                   weight_ack_queue.pending() < w3::WEIGHT_ACK_CAPACITY) {
            indicator = 1; // prochain passage autorise ; file ACK non saturee
        }
    }
    static int last_indicator = -1;
    if (indicator == last_indicator) return;
    last_indicator = indicator;
    lvgl_port_lock(-1);
    w3v03_ui_set_next_spool_state(indicator);
    lvgl_port_unlock();
    const char* label = indicator == 1 ? "PRETE" :
        indicator == 2 ? "EN COURS" :
        indicator == 3 ? "RETIREZ" : "ATTENTE";
    W3_LOG.printf("[W3 READY-P8] %s (plateau_vide=%d tags_absents=%d session=%d dest=%d)\n",
        label, (int)empty, (int)no_tags,
        (int)w3_u177_auto_started, (int)dest_waiting_for_unload());
}



static void recycle_clear_after_pair_change() {
    if (!recycle_create.sync_blocked ||
        recycle_create.offer_active ||
        recycle_create.product_mode) {
        return;
    }

    const String current_pair = station_pair_key();
    if (current_pair.length() && current_pair == recycle_create.pair)
        return;

    recycle_create = W3RecycleCreateState();
    weight_sync = W3WeightSyncState();
    W3_LOG.println("[W3 RECYCLE] paire retiree -> verrou poids libere");
}

static void recycle_offer_probable_refill(
    int spool_id,
    const String& left_uid,
    const String& right_uid,
    int weight_g
) {
    if (spool_id <= 0)
        return;

    recycle_create.sync_blocked = true;
    recycle_create.offer_active = true;
    recycle_create.product_mode = false;
    recycle_create.old_spool_id = spool_id;
    recycle_create.gross_weight_g = weight_g;
    recycle_create.left_uid = left_uid;
    recycle_create.right_uid = right_uid;
    recycle_create.pair = left_uid + "/" + right_uid;

    char message[220];
    snprintf(
        message,
        sizeof(message),
        "Recharge probable detectee pour la bobine #%d.\n"
        "Poids brut : %d g.\n"
        "Recycler ces deux tags pour une nouvelle bobine ?",
        spool_id,
        weight_g
    );

    lvgl_port_lock(-1);
    w3v03_ui_show_nfc_notice(message, true);
    lvgl_port_unlock();

    W3_LOG.printf(
        "[W3 RECYCLE] proposition spool=%d weight=%d pair=%s\n",
        spool_id,
        weight_g,
        recycle_create.pair.c_str()
    );
}

static void nfc_audio_notify_existing_nfc_complete() {
    if (
        nfc_completion_beep_sent ||
        !w3_audio_ready ||
        !nfc_bridge_session_active ||
        !live_session_screen
    ) {
        return;
    }

    // Une creation/recharge avec nfc_session_spool_id possede encore
    // une finalisation du bloc poids. Ne surtout pas biper ici.
    if (nfc_session_spool_id > 0)
        return;

    bool complete = false;

    if (dual_required_tags == 1) {
        complete =
            nfc_bridge_left.write_complete ||
            nfc_bridge_right.write_complete;
    } else if (dual_required_tags == 2) {
        complete =
            nfc_bridge_left.write_complete &&
            nfc_bridge_right.write_complete;
    }

    if (!complete)
        return;

    nfc_completion_beep_sent = true;

    W3_LOG.printf(
        "[W3 AUDIO] NFC COMPLETE spool=%d tags=%d -> BEEP\n",
        nfc_bridge_session_spool_id,
        dual_required_tags
    );

    w3_audio_beep();
}


// P21E: leave the UI free but keep the just-encoded pair latched until
// BOTH physical tags and the spool are removed. No HTTP or writes here.
static void w3_p21e_post_encode_unload_service() {
    if (!w3_p21e_post_encode_hold) return;
    const auto &s=scale.state();
    const bool empty=s.online && s.valid && s.tare_ok && s.cal_ok &&
        s.stable && !s.fault && isfinite(s.weight_g) &&
        fabsf(s.weight_g) < W3_U177_AUTO_EMPTY_G;
    const bool no_tags=!nfc.left().tag().present && !nfc.right().tag().present;
    const uint32_t now=millis();
    // Reuse the already validated P20R1 unload gate (continuous 1.5 s).
    if (!w3_u177_online_unload_confirmed(no_tags, empty, now,
            W3_U177_AUTO_UNLOAD_MS, &w3_p21e_unload_since_ms)) return;
    w3_p21e_post_encode_hold=false;
    w3_p21e_unload_since_ms=0;
    w3_u177_auto_candidate_pair="";
    w3_u177_auto_candidate_since_ms=0;
    w3_p34_candidate_last_seen_ms=0;
    w3_p34_candidate_uids_cached=false;
    w3_p8_pair_ready_at_ms=0;
    W3_LOG.println("[W3 P21E] plateau vide + LEFT/RIGHT absents 1.5s -> rearmement AUTO");
}

static void reset_demo(); // P21D: retour accueil suite au dernier ACK Bridge
static void nfc_bridge_service() {
    if (w3_p21d_complete_home_after_ms &&
        (int32_t)(millis()-w3_p21d_complete_home_after_ms)>=0) {
        if (!nfc_session_owned && live_session_screen) {
            const int finished_spool = w3_p21d_complete_spool_id;
            const bool prepared_dest = finished_spool>0 &&
                finished_spool == w3_p23a_prepared_dest_spool;
            // An old or unrelated job must never inherit a prior spool's
            // destination. The token is consumed ONCE after both verified ACKs.
            w3_p23a_prepared_dest_spool = 0;
            W3_LOG.printf("[W3 P21D] FIN double ACK spool=%d -> Station prete\n",
                          finished_spool);
            w3_p21d_complete_home_after_ms=0;
            w3_p21d_complete_spool_id=0;
            nfc_cancel_dialog_open=false;
            nfc_cancel_dialog_spool_id=0;
            lvgl_port_lock(-1);w3v03_ui_close_nfc_notice();lvgl_port_unlock();
            dual_pending=false;
            dual_spool_id=0;
            live_session_screen=false;
            nfc_bridge_reset_session();
            reset_demo();
            if (prepared_dest) {
                // The established V1.8.94J destination flow already knows
                // Stock / External / AMS, validates free slots on the Bridge,
                // and saves the fallback Stock to NVS only on verified unload.
                // There is NO new endpoint and NO unverified AMS placement.
                dest_new_spool(finished_spool);
                W3_LOG.printf("[W3 P23A] double ACK #%d -> destination Stock / Externe / AMS\n",
                              finished_spool);
                dest_handle_action(W3V03_ACTION_DEST_OPEN);
            }
            return;
        }
        w3_p21d_complete_home_after_ms=0;
    }
    // L'utilisateur decide : aucune nouvelle ecriture physique tant que le
    // dialogue d'annulation est visible. Un retour au dialogue reprend.
    if (nfc_cancel_dialog_open) return;
    if (
        !wifi_ok ||
        !bridge_ok ||
        !dual_pending ||
        dual_spool_id <= 0
    ) {
        if (nfc_bridge_session_active)
            nfc_bridge_reset_session();

        return;
    }

    if (
        !nfc_bridge_session_active ||
        nfc_bridge_session_spool_id != dual_spool_id
    ) {
        nfc_bridge_reset_side(nfc_bridge_left);
        nfc_bridge_reset_side(nfc_bridge_right);

        nfc_bridge_session_active = true;
        nfc_bridge_session_spool_id = dual_spool_id;
        nfc_completion_beep_sent = false;

        W3_LOG.printf(
            "[W3 NFC->BRIDGE] session active "
            "spool_id=%d required_tags=%d\n",
            nfc_bridge_session_spool_id,
            dual_required_tags
        );
    }

    /*
     * MODE 2 TAGS
     *
     * On conserve exactement le comportement historique :
     * - paire obligatoire ;
     * - preflight/recycle existant ;
     * - deux preuves physiques.
     */
    if (dual_required_tags == 2) {
        if (
            dual_left_known &&
            dual_left_verified &&
            dual_right_known &&
            dual_right_verified
        ) {
            static uint32_t finalize_retry_ms = 0;

            if (due_ms(finalize_retry_ms)) {
                finalize_retry_ms =
                    millis() + 5000;

                String response;

                station_request(
                    "/api/station/nfc/finalize",
                    "{\"spool_id\":" +
                        String(dual_spool_id) +
                        "}",
                    response
                );
            }

            return;
        }

        if (!nfc_pair_preflight())
            return;

        nfc_bridge_sync_side(
            "left",
            nfc.left().tag(),
            nfc_bridge_left
        );

        nfc_bridge_sync_side(
            "right",
            nfc.right().tag(),
            nfc_bridge_right
        );

        nfc_bridge_write_pair_sequential_rf();

        nfc_audio_notify_existing_nfc_complete();

        return;
    }

    /*
     * MODE 1 TAG
     *
     * Aucun preflight de PAIRE :
     * le Bridge reste autoritaire sur l'UID.
     *
     * Le premier lecteur portant un tag admissible gagne.
     * Si les deux sont poses simultanement, LEFT gagne
     * volontairement pour avoir un comportement deterministe.
     */
    if (dual_required_tags == 1) {
        nfc_bridge_sync_side(
            "left",
            nfc.left().tag(),
            nfc_bridge_left
        );

        nfc_bridge_sync_side(
            "right",
            nfc.right().tag(),
            nfc_bridge_right
        );

        if (nfc.left().tag().present) {
            nfc_bridge_write_side(
                "left",
                nfc.left(),
                nfc.left().tag(),
                nfc_bridge_left,
                dual_left_known,
                dual_left_verified
            );

            nfc_audio_notify_existing_nfc_complete();

            return;
        }

        if (nfc.right().tag().present) {
            nfc_bridge_write_side(
                "right",
                nfc.right(),
                nfc.right().tag(),
                nfc_bridge_right,
                dual_right_known,
                dual_right_verified
            );

            nfc_audio_notify_existing_nfc_complete();

            return;
        }

        return;
    }

    /*
     * Fail closed : une valeur inconnue ne doit jamais
     * declencher une ecriture physique.
     */
    W3_LOG.printf(
        "[W3 NFC-WRITE] required_tags invalide=%d\n",
        dual_required_tags
    );
}

static void nfc_handle_tag_event(const char* side, const w3::NfcTag& tag,
                                 bool& known_present, uint8_t* known_uid,
                                 uint8_t& known_uid_length) {
    const bool uid_changed = tag.present &&
        (tag.uidLength != known_uid_length ||
         memcmp(tag.uid, known_uid, tag.uidLength) != 0);
    const bool changed = (tag.present != known_present) || uid_changed;

    if (!changed)
        return;

    // Si un tag est remplace sans passage observable par l'etat vide,
    // publier d'abord le retrait de l'ancien UID puis la presentation du nouveau.
    if (known_present && (!tag.present || uid_changed)) {
        W3_LOG.printf("[W3 NFC] %s REMOVED UID=", side);
        nfc_print_uid(known_uid, known_uid_length);
        W3_LOG.println();
    }

    if (tag.present) {
        W3_LOG.printf("[W3 NFC] %s PRESENT UID=", side);
        nfc_print_uid(tag.uid, tag.uidLength);
        W3_LOG.printf(" (%u octets)\n", tag.uidLength);
    }

    known_present = tag.present;
    known_uid_length = tag.present ? tag.uidLength : 0;
    memset(known_uid, 0, 10);
    if (tag.present && tag.uidLength > 0)
        memcpy(known_uid, tag.uid, tag.uidLength);
}

// P28: identification read-only may reuse the already CA-verified catalogue
// TLS session. Forward-declared because the session lives later in this TU.
static bool w3_p28_weigh_tls_post(const String& payload,int& code,String& body);

static void nfc_process_weigh_pair(
    const w3::NfcTag& left,
    const w3::NfcTag& right,
    int weight_g
) {
    if (!wifi_ok || !bridge_ok) {
        W3_LOG.println("[W3 WEIGH] skip: Bridge offline");
        return;
    }

    const String left_uid =
        nfc_uid_string(left.uid, left.uidLength);

    const String right_uid =
        nfc_uid_string(right.uid, right.uidLength);

    String payload;
    payload.reserve(160);

    payload =
        "{\"left_uid\":\"" + left_uid +
        "\",\"right_uid\":\"" + right_uid +
        "\",\"weight_g\":" + String(weight_g) +
        "}";

    const String url =
        w3_bridge_base_url() +
        "/api/spool/process-weigh";

    W3_LOG.printf("[W3 PERF-P3] identify TLS mem free=%u largest=%u worker=%d\n",
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (int)w3_bg_active());
    W3_LOG.printf("[W3 WEIGH] POST weight=%d left=%s right=%s\n",
        weight_g, left_uid.c_str(), right_uid.c_str());
    int code=-1;
    String body;
    // P28: do not allocate another mbedTLS session while the catalogue
    // session holds its ~TLS buffers. The authenticated, pinned socket is
    // reused for the bounded read-only identification POST.
    if (!w3_p28_weigh_tls_post(payload,code,body)) {
        const size_t largest=heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (url.startsWith("https://") && largest < 60000U) {
            W3_LOG.printf("[W3 P28] identify differee: pas de TLS reutilisable largest=%u\n",
                (unsigned)largest);
            return; // No write, no retry, no HTTP downgrade.
        }
        W3SerialHTTPClient http;
        http.setTimeout(5000);
        if (!w3_bridge_http_begin(http,url)) {
            W3_LOG.println("[W3 WEIGH] HTTP begin failed");
            return;
        }
        http.addHeader("Content-Type","application/json");
        http.addHeader("Accept","application/json");
        code=W3_AUTH_POST(http,payload);
        if (code>0) body=http.getString();
        http.end();
    }

    W3_LOG.printf(
        "[W3 WEIGH] HTTP %d body=%s\n",
        code,
        body.c_str()
    );

    if (code < 200 || code >= 300) {
        W3_LOG.println("[W3 WEIGH] processing failed");
        return;
    }

    const String action =
        extract_json_string(
            body,
            "suggested_action"
        );

    const int spool_id =
        extract_json_int(
            body,
            "spool_id"
        );

#if W3_U177_ENABLE_AUTO_WRITES != 0
    // /api/spool/process-weigh est une IDENTIFICATION, pas une ecriture.
    // Le Bridge peut repondre "update" avec processed=false ; la vraie
    // synchronisation Bambuddy est /api/station/nfc/weight (ci-dessous).
    String response_left = extract_json_string(body, "left_uid");
    String response_right = extract_json_string(body, "right_uid");
    response_left.replace(" ", "");
    response_right.replace(" ", "");
    response_left.toUpperCase();
    response_right.toUpperCase();
    bool has_active = false, has_external = false;
    const bool active_stock = extract_json_bool(body, "is_active_stock", &has_active);
    const bool external_read_only = extract_json_bool(body, "external_read_only", &has_external);
    const int returned_g = (int)lroundf(extract_json_int(body, "weight_g"));
    const int core_g = extract_json_int(body, "core_weight_g");
    const int remaining_g = (int)lroundf(extract_json_int(body, "measured_remaining_g"));
    String observed_left = left_uid;
    String observed_right = right_uid;
    observed_left.replace(" ", ""); observed_right.replace(" ", "");
    observed_left.toUpperCase(); observed_right.toUpperCase();
    const String status = extract_json_string(body, "status");
    const bool historical_route =
        (action == "create_new" || action == "new_spool_probable_refill");
    if (historical_route) {
        const bool route_ok = w3_u177_online_historical_route_allowed(
            action.c_str(), status.c_str(), spool_id,
            observed_left.c_str(), observed_right.c_str(),
            response_left.c_str(), response_right.c_str(),
            weight_g, returned_g,
            active_stock, external_read_only, has_active && has_external);
        if (!route_ok || !w3_u177_auto_ready()) {
            W3_LOG.printf("[W3 FLOW] REFUS preflight historique action=%s status=%s spool=%d, aucun tag modifie\n",
                action.c_str(), status.c_str(), spool_id);
            weight_notice("Paire/poids non confirmes : pas de creation ni de refill.");
            return;
        }
        // Un passage seulement : aucun renvoi process-weigh lors de la
        // navigation tactile. Les routines historiques restent ci-dessous.
        W3_LOG.printf("[W3 FLOW] ROUTE %s : parcours historique avec confirmation et verifications NFC\n",
            action.c_str());
    } else {
        const bool server_ok = w3_u177_online_response_allowed(
            action.c_str(), spool_id,
            observed_left.c_str(), observed_right.c_str(),
            response_left.c_str(), response_right.c_str(),
            weight_g, returned_g, core_g, remaining_g,
            active_stock, external_read_only, has_active && has_external);
        if (!server_ok || !w3_u177_auto_ready()) {
            W3_LOG.printf(
                "[W3 AUTO] REFUS identify: action=%s spool=%d gross=%d/%d core=%d remaining=%d uid=%s/%s active=%d external=%d\n",
                action.c_str(), spool_id, weight_g, returned_g,
                core_g, remaining_g, response_left.c_str(),
                response_right.c_str(), (int)active_stock, (int)external_read_only);
            weight_notice("Pesee refusee : verifier les tags et la bobine dans Bambuddy.");
            return;
        }
        w3_u177_auto_spool_id = spool_id;
        // Reuse the already validated response/request pair. No extra NFC or
        // network read, no token/payload capture, no restore permission.
        if (w3_bridge_base_url().startsWith("https://") &&
            w3backup::remember_nfc_hint(w3_backup_last_nfc_hint, spool_id,
            observed_left.c_str(), observed_right.c_str(),
            response_left.c_str(), response_right.c_str(), millis()))
            w3_backup_hint_bridge = w3_bridge_base_url();
        dest_new_spool(spool_id);
        w3_u177_auto_authorized = true;
        w3_u177_auto_fast_since_ms = millis();
        w3_u177_display_pair = station_pair_key();
        // /api/spool/process-weigh retourne les metadonnees Bambuddy.
        // On n'utilise que la reponse validee (paire, poids, stock actif).
        const String known_brand = extract_json_string(body, "brand");
        const String known_material = extract_json_string(body, "material");
        const String known_color = extract_json_string(body, "color_name");
        lvgl_port_lock(-1);
        w3v03_ui_set_known_spool(spool_id, known_brand.c_str(),
                                 known_material.c_str(), known_color.c_str(),
                                 remaining_g, core_g);
        lvgl_port_unlock();
        W3_LOG.printf("[W3 NFC-INFO] bobine #%d identifiee : informations affichees sur Balance\n",spool_id);
        W3_LOG.printf(
            "[W3 AUTO] IDENTIFIE spool=%d brut=%d g restant_calcule=%d g : sync Bambuddy puis NTAG\n",
            spool_id, weight_g, remaining_g);
        return;
    }
#endif

    if (action == "updated_and_queued") {
        // Seul ce retour positif du Bridge ouvre la phase tag/poids.
        // Aucune session en attente avant ce retour ne sera traitee.
        if (w3_u177_auto_guard()) {
            w3_u177_auto_authorized = true;
            W3_LOG.printf("[W3 TRIAL] Bridge accepte spool=%d : sync paire autorisee\n", spool_id);
        }
        W3_LOG.printf(
            "[W3 WEIGH] spool=%d updated + NFC queued\n",
            spool_id
        );

        // Force la rÃ©cupÃ©ration rapide de la nouvelle
        // session NFC au lieu d'attendre le poll normal.
        last_dual_status_check = 0;
        return;
    }

    if (action == "new_spool_probable_refill") {
        W3_LOG.printf(
            "[W3 WEIGH] spool=%d probable refill -> recycle required\n",
            spool_id
        );

        recycle_offer_probable_refill(
            spool_id,
            left_uid,
            right_uid,
            weight_g
        );

        // Le Bridge connait deja l'ancienne bobine :
        // conserver ses informations pour pre-remplir le refill.
        recycle_create.prefill_brand =
            extract_json_string(body, "brand");
        recycle_create.prefill_material =
            extract_json_string(body, "material");
        recycle_create.prefill_subtype =
            extract_json_string(body, "subtype");
        recycle_create.prefill_color =
            extract_json_string(body, "color_name");
        recycle_create.prefill_color_hex =
            extract_json_string(body, "rgba");
        recycle_create.prefill_core_weight_g =
            max(0, extract_json_int(body, "core_weight_g"));

        {
            const int nominal =
                extract_json_int(body, "label_weight_g");

            recycle_create.nominal_weight_g =
                nominal > 0 ? nominal : 1000;
        }

        W3_LOG.printf(
            "[W3 RECYCLE] source #%d : %s / %s / %s / %s / tare=%dg / nominal=%dg\n",
            spool_id,
            recycle_create.prefill_brand.c_str(),
            recycle_create.prefill_material.c_str(),
            recycle_create.prefill_subtype.c_str(),
            recycle_create.prefill_color.c_str(),
            recycle_create.prefill_core_weight_g,
            recycle_create.nominal_weight_g
        );

        return;
    }

    if (action == "create_new") {
        W3_LOG.println(
            "[W3 WEIGH] unknown tags -> new spool required"
        );

        // Un seul tag reste strictement READ-ONLY :
        // il peut etre un format externe mais ne doit jamais lancer
        // une creation Wylyn3D.
        if (!left.present || !right.present) {
            if (left.present)
                nfc_universal_probe_side("left", nfc.left(), left);
            else if (right.present)
                nfc_universal_probe_side("right", nfc.right(), right);
            return;
        }

        const String pair = station_pair_key();

        // Cette meme presentation a deja ouvert Nouvelle bobine.
        // Attendre le retrait/changement des tags avant de re-armer.
        if (
            pair.length() &&
            pair == nfc_auto_create_pair_latch
        ) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] paire deja traitee -> attente retrait"
            );
            return;
        }

        // Probe LEFT en lecture seule.
        nfc_universal_probe_side("left", nfc.left(), left);

        const bool left_probe_ok =
            nfc_probe_last_response_valid;
        const bool left_external =
            nfc_probe_last_external_candidate;
        const bool left_safe =
            nfc_probe_last_safe_to_overwrite;

        // Un format externe reconnu garde son propre flux.
        if (left_external || external_create.active) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] LEFT externe -> flux READ-ONLY conserve"
            );
            return;
        }

        // Sans reponse Bridge fiable, surtout ne pas supposer que le tag
        // est vierge ou utilisable comme Wylyn3D.
        if (!left_probe_ok) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] probe LEFT incomplet -> creation differee"
            );
            return;
        }

        // Probe RIGHT en lecture seule.
        nfc_universal_probe_side("right", nfc.right(), right);

        const bool right_probe_ok =
            nfc_probe_last_response_valid;
        const bool right_external =
            nfc_probe_last_external_candidate;
        const bool right_safe =
            nfc_probe_last_safe_to_overwrite;

        if (right_external || external_create.active) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] RIGHT externe -> flux READ-ONLY conserve"
            );
            return;
        }

        if (!right_probe_ok) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] probe RIGHT incomplet -> creation differee"
            );
            return;
        }

        W3_LOG.printf(
            "[W3 AUTO-CREATE] overwrite-safe LEFT=%s RIGHT=%s\n",
            left_safe ? "yes" : "no",
            right_safe ? "yes" : "no"
        );

        if (!left_safe || !right_safe) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] refuse : ecriture non explicitement autorisee par le Bridge"
            );
            return;
        }

        // Derniere barriere physique : le graveur Wylyn3D n'accepte
        // que deux vrais NTAG215.
        const w3::Ntag21xKind left_kind =
            nfc.left().identifyNtag21x();

        const w3::Ntag21xKind right_kind =
            nfc.right().identifyNtag21x();

        W3_LOG.printf(
            "[W3 AUTO-CREATE] types LEFT=%s RIGHT=%s\n",
            w3::ntag21xKindName(left_kind),
            w3::ntag21xKindName(right_kind)
        );

        if (
            left_kind != w3::Ntag21xKind::NTAG215 ||
            right_kind != w3::Ntag21xKind::NTAG215
        ) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] refuse : deux NTAG215 requis"
            );
            return;
        }

        // Les probes et l'identification NTAG prennent du temps : une
        // substitution/disparition de paire annule l'ouverture du parcours.
        if (station_pair_key() != pair) {
            W3_LOG.println("[W3 AUTO-CREATE] paire changee pendant le preflight -> annulation");
            return;
        }

        // Le process-weigh a confirme que les UID sont inconnus,
        // le Bridge a explicitement autorise l'ecriture des deux tags,
        // et le hardware confirme deux vrais NTAG215.
        if (
            demo_state == D_HOME &&
            !live_session_screen
        ) {
            nfc_auto_create_pair_latch = pair;

            W3_LOG.println(
                "[W3 AUTO-CREATE] paire NTAG215 inconnue -> Nouvelle bobine"
            );

            start_demo();
        }

        return;
    }

    if (action == "core_weight_missing") {
        W3_LOG.printf(
            "[W3 WEIGH] spool=%d core weight missing\n",
            spool_id
        );
        return;
    }

    W3_LOG.printf(
        "[W3 WEIGH] spool=%d action=%s\n",
        spool_id,
        action.c_str()
    );
}

template <typename ReaderT>
static bool nfc_process_weigh_single_external(
    const char* side,
    ReaderT& reader,
    const w3::NfcTag& tag,
    int weight_g
) {
    if (!tag.present || !wifi_ok || !bridge_ok) return false;

    String uid = nfc_uid_string(tag.uid, tag.uidLength);
    String payload = "{";
    if (strcmp(side, "left") == 0) {
        payload += "\"left_uid\":\"" + uid + "\",\"right_uid\":null,";
    } else {
        payload += "\"left_uid\":null,\"right_uid\":\"" + uid + "\",";
    }
    payload += "\"weight_g\":" + String(weight_g) + "}";

    const String url = w3_bridge_base_url() + "/api/spool/process-weigh";
    W3SerialHTTPClient http;
    http.setTimeout(5000);
    if (!w3_bridge_http_begin(http, url)) {
        W3_LOG.println("[W3 NFC-SINGLE] HTTP begin failed");
        return false;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = code > 0 ? http.getString() : String();
    http.end();

    W3_LOG.printf(
        "[W3 NFC-SINGLE] %s weight=%d UID=%s HTTP %d body=%s\n",
        side, weight_g, uid.c_str(), code, body.c_str()
    );
    if (code < 200 || code >= 300) return false;

    const String action = extract_json_string(body, "suggested_action");
    const int spool_id = extract_json_int(body, "spool_id");

    if (action == "create_new") {
        // L'UID n'est pas encore connu du Bridge. Le probe dira si c'est un
        // vrai format externe. Un tag Wylyn3D seul est diagnostique mais ne
        // peut jamais ouvrir le flux de creation externe.
        nfc_universal_probe_side(side, reader, tag);
        return true;
    }

    if (action == "pair_required") {
        W3_LOG.println("[W3 NFC-SINGLE] tag Wylyn3D connu -> attente de la paire");
        return true;
    }

    W3_LOG.printf(
        "[W3 NFC-SINGLE] spool=%d action=%s READ-ONLY\n",
        spool_id, action.c_str()
    );
    return true;
}

static void nfc_service() {
    const uint32_t now = millis();
    const w3::ScaleState& scale_state = scale.state();

    const bool weight_trigger = (
        scale_state.online &&
        scale_state.valid &&
        scale_state.tare_ok &&
        scale_state.cal_ok &&
        scale_state.stable &&
        !scale_state.fault &&
        scale_state.weight_g >= W3_NFC_WEIGHT_TRIGGER_G
    );

    // Les PN532 peuvent scanner pendant la stabilisation de la charge.
    // IMPORTANT : ce signal previsionnel ne sert QU'A DEMARRER LE SCAN.
    // Le poids stable reste obligatoire pour normal_flow, process-weigh,
    // la synchronisation Bambuddy et toute ecriture des deux NTAG.
    const bool weight_early_hint = (
        scale_state.online && scale_state.valid &&
        scale_state.tare_ok && scale_state.cal_ok && !scale_state.fault &&
        ((isfinite(scale_state.instant_g) &&
          scale_state.instant_g >= W3_NFC_WEIGHT_TRIGGER_G &&
          scale_state.instant_g <= 5000.0f) ||
         (isfinite(scale_state.weight_g) &&
          scale_state.weight_g >= W3_NFC_WEIGHT_TRIGGER_G &&
          scale_state.weight_g <= 5000.0f))
    );
    if (weight_trigger)
        nfc_weight_hold_until_ms = now + W3_NFC_WEIGHT_HOLD_MS;
    else if (weight_early_hint)
        nfc_weight_hold_until_ms = now + 2500UL;

    // NFC reader-only latch: a transient invalid scale sample must not erase
    // UID presence and restart discovery when the spool is physically loaded.
    // This NEVER qualifies a weigh/write; those still require weight_trigger.
    const bool confirmed_empty = scale_state.online && scale_state.valid &&
        !scale_state.fault && scale_state.stable &&
        fabsf(scale_state.weight_g) <= AUTO_SCALE_EMPTY_G;
    if (confirmed_empty) nfc_last_valid_load_ms = 0;
    else if (weight_trigger || weight_early_hint) nfc_last_valid_load_ms = now;
    const bool load_scan_latched = nfc_last_valid_load_ms != 0 &&
        (uint32_t)(now - nfc_last_valid_load_ms) < 15000UL;
    const bool weight_hold = !confirmed_empty &&
        deadline_active(now, nfc_weight_hold_until_ms);
    const bool manual_override = deadline_active(now, nfc_manual_until_ms);

    const bool should_scan = (
        weight_trigger ||
        weight_early_hint ||
        weight_hold ||
        load_scan_latched ||
        dual_pending ||
        nfc_session_owned ||
        nfc_dirty_selected_index >= 0 ||
        nfc_dirty_wait_pair_removal ||
        nfc_maintenance_scan_active ||
        manual_override
    );

    if (!should_scan) {
        if (nfc_scanning_active) {
            nfc.left().clearTagState();
            nfc.right().clearTagState();

            nfc_left_logged_present = false;
            memset(nfc_left_logged_uid, 0, sizeof(nfc_left_logged_uid));
            nfc_left_logged_uid_length = 0;

            nfc_right_logged_present = false;
            memset(nfc_right_logged_uid, 0, sizeof(nfc_right_logged_uid));
            nfc_right_logged_uid_length = 0;

            nfc_pair_ready_logged = false;
            nfc_single_uid = "";
            nfc_single_since_ms = 0;
            nfc_single_handled = false;
            nfc_scanning_active = false;
            nfc_scan_wake_ms = 0;
            nfc_scan_first_uid_logged = false;
            W3_LOG.println("[W3 NFC] scan PAUSE");
        }

        w3_u177_auto_check_unload();
        ui_nfc_mode(false, false);
        return;
    }

    if (!nfc_scanning_active) {
        nfc_scanning_active = true;
        nfc_scan_wake_ms = now;
        nfc_scan_first_uid_logged = false;
        W3_LOG.print("[W3 NFC] scan ACTIVE reason=");
        if (dual_pending || nfc_session_owned) W3_LOG.println("session");
        else if (nfc_dirty_selected_index >= 0) W3_LOG.println("nfc-dirty");
        else if (nfc_dirty_wait_pair_removal) W3_LOG.println("post-sync");
        else if (nfc_maintenance_scan_active) W3_LOG.println("maintenance");
        else if (manual_override) W3_LOG.println("manual");
        else if (weight_early_hint && !weight_trigger)
            W3_LOG.println("poids-anticipe");
        else W3_LOG.println("poids");
    }

    ui_nfc_mode(
        true,
        manual_override || nfc_maintenance_scan_active
    );
    nfc.update();
    if (!nfc_scan_first_uid_logged && nfc_scan_wake_ms != 0 &&
        (nfc.left().tag().present || nfc.right().tag().present)) {
        nfc_scan_first_uid_logged = true;
        W3_LOG.printf("[W3 PERF] NFC premier UID %lums apres scan (poids_stable=%s)\n",
                      (unsigned long)(millis() - nfc_scan_wake_ms),
                      weight_trigger ? "oui" : "non");
    }
    // Pas d'informations trompeuses si une autre paire apparait sans
    // retrait complet de la bobine precedente. NFC peut perdre un UID
    // momentanement : une paire ABSENTE ne suffit pas a effacer l'ecran.
    if (w3_u177_display_pair.length()) {
        const String actual_pair = station_pair_key();
        if (actual_pair.length() && actual_pair != w3_u177_display_pair) {
            w3_u177_display_pair = "";
            lvgl_port_lock(-1);
            w3v03_ui_clear_known_spool();
            lvgl_port_unlock();
            W3_LOG.println("[W3 NFC-INFO] paire remplacee : infos balance effacees");
        }
    }
    w3_u177_auto_check_unload();

    nfc_handle_tag_event(
        "LEFT",
        nfc.left().tag(),
        nfc_left_logged_present,
        nfc_left_logged_uid,
        nfc_left_logged_uid_length
    );

    nfc_handle_tag_event(
        "RIGHT",
        nfc.right().tag(),
        nfc_right_logged_present,
        nfc_right_logged_uid,
        nfc_right_logged_uid_length
    );

    if (nfc_auto_create_pair_latch.length()) {
        const String current_pair = station_pair_key();

        if (current_pair != nfc_auto_create_pair_latch) {
            W3_LOG.println(
                "[W3 AUTO-CREATE] paire retiree/changee -> rearmement"
            );
            nfc_auto_create_pair_latch = "";
        }
    }

    const bool left_only =
        nfc.left().tag().present && !nfc.right().tag().present;
    const bool right_only =
        nfc.right().tag().present && !nfc.left().tag().present;

    if (left_only || right_only) {
        const w3::NfcTag& singleTag = left_only ? nfc.left().tag() : nfc.right().tag();
        String singleUid = nfc_uid_string(singleTag.uid, singleTag.uidLength);
        singleUid.replace(" ", "");

        if (singleUid != nfc_single_uid) {
            nfc_single_uid = singleUid;
            nfc_single_since_ms = now;
            nfc_single_handled = false;
        }

        const bool singleNormalFlow = (
            weight_trigger &&
            !w3_p21f_manual_assignment_ui_active() &&
            !nfc_maintenance_scan_active &&
            !dual_pending &&
            !nfc_session_owned &&
            !external_create.active &&
            !recycle_create.offer_active &&
            !recycle_create.product_mode &&
            nfc_dirty_selected_index < 0
        );

        if (
            singleNormalFlow &&
            !nfc_single_handled &&
            nfc_single_since_ms != 0 &&
            now - nfc_single_since_ms >= NFC_SINGLE_EXTERNAL_STABLE_MS
        ) {
            W3_LOG.printf(
                "[W3 NFC] SINGLE READY side=%s UID=%s\n",
                left_only ? "left" : "right", nfc_single_uid.c_str()
            );
            bool handled = false;
#if W3_U177_ENABLE_AUTO_WRITES == 0
            W3_LOG.printf("[W3 REAL-SCALE] PREVIEW single side=%s poids_confirme=%ld g : aucun HTTP automatique\n",
                left_only ? "left" : "right", (long)lroundf(scale_state.weight_g));
            handled = true;
#else
            // Une paire complete est obligatoire pour l'essai U177.
            W3_LOG.println("[W3 AUTO] tag seul : lecture seule, paire obligatoire");
            handled = true;
#endif
            nfc_single_handled = handled;
            if (!handled) nfc_single_since_ms = now;
        }
    } else {
        nfc_single_uid = "";
        nfc_single_since_ms = 0;
        nfc_single_handled = false;
    }

    const bool pair_ready =
    nfc.left().tag().present &&
    nfc.right().tag().present;

    if (pair_ready && !nfc_pair_ready_logged) {

    W3_LOG.print("[W3 NFC] PAIR READY left=");
    nfc_print_uid(
        nfc.left().tag().uid,
        nfc.left().tag().uidLength
    );

    W3_LOG.print(" right=");
    nfc_print_uid(
        nfc.right().tag().uid,
        nfc.right().tag().uidLength
    );

    W3_LOG.println();
    if (w3_p21f_manual_assignment_ui_active()) {
        W3_LOG.printf("[W3 P21F] paire detectee pendant Attribuer NFC #%d : ",
                      existing_spool_selected_id);
        W3_LOG.println("IDENTIFY/AUTO-CREATE suspendus; attendre Peser puis encoder");
    }

    // On verrouille immÃ©diatement cette paire :
    // un seul identify tant que les tags restent prÃ©sents.
    nfc_pair_ready_logged = true;
    // P8 : timestamp au moment ou les DEUX lecteurs confirment une paire.
    // Avant cet evenement, le delai est celui du geste de l'utilisateur.
    w3_p8_pair_ready_at_ms = millis();
    if (nfc_scan_wake_ms) {
        W3_LOG.printf("[W3 PERF] NFC paire presente %lums apres scan\n",
                      (unsigned long)(millis() - nfc_scan_wake_ms));
    }

    // Reconnaissance automatique uniquement dans le flux normal de pesÃ©e.
    // Pas pendant une session d'encodage existante.
    if (
        weight_trigger &&
        !w3_p21f_manual_assignment_ui_active() &&
        !nfc_maintenance_scan_active &&
        !dual_pending &&
        !nfc_session_owned &&
        !recycle_create.offer_active &&
        !recycle_create.product_mode &&
        nfc_dirty_selected_index < 0
    ) {
#if W3_U177_ENABLE_AUTO_WRITES == 0
        W3_LOG.printf("[W3 REAL-SCALE] PREVIEW paire NFC poids_confirme=%ld g : aucun HTTP/poids NFC automatique\n",
                      (long)lroundf(scale_state.weight_g));
#else
        // Preflight reel plus bas, apres 1,2 s d'UID gauche/droit continus.
        // Ce bloc ne declenche plus de POST a la premiere detection.
#endif
    }

    } else if (!pair_ready) {
        nfc_pair_ready_logged = false;
    }

#if W3_U177_ENABLE_AUTO_WRITES != 0
    // Un UID peut papillonner a la main. La PAIRE COMPLETE doit rester
    // identique pendant 1,2 s avant meme l'identification (lecture seule).
    const String present_pair = pair_ready ? station_pair_key() : String("");
    // P34: RF1 multiplexes the two fields. One missed poll may mark an UID
    // absent without any real removal. Do not reset the READ-ONLY identify
    // dwell on a short blank poll. Still require BOTH current physical tags
    // with unchanged seven-byte UIDs before every authoritative POST/probe.
    const auto& p34_left = nfc.left().tag();
    const auto& p34_right = nfc.right().tag();
    bool p34_incompatible_visible_uid = false;
    if (w3_p34_candidate_uids_cached &&
        w3_u177_auto_candidate_pair.length()) {
        if (p34_left.present && (p34_left.uidLength != 7 ||
            memcmp(p34_left.uid,w3_p34_candidate_left_uid,7)!=0))
            p34_incompatible_visible_uid=true;
        if (p34_right.present && (p34_right.uidLength != 7 ||
            memcmp(p34_right.uid,w3_p34_candidate_right_uid,7)!=0))
            p34_incompatible_visible_uid=true;
    }
    const bool p34_pair_mature = w3_p34_pair_dwell_update(
        present_pair, p34_incompatible_visible_uid,
        w3_u177_auto_candidate_pair, w3_u177_auto_candidate_since_ms,
        w3_p34_candidate_last_seen_ms, now,
        W3_U177_AUTO_PAIR_STABLE_MS, 1500UL);
    if (!w3_u177_auto_candidate_pair.length()) {
        w3_p34_candidate_uids_cached=false;
    } else if (present_pair.length() &&
        (!w3_p34_candidate_uids_cached || p34_incompatible_visible_uid ||
         w3_u177_auto_candidate_since_ms==now)) {
        memcpy(w3_p34_candidate_left_uid,p34_left.uid,7);
        memcpy(w3_p34_candidate_right_uid,p34_right.uid,7);
        w3_p34_candidate_uids_cached=true;
    }
    // V1.8.86 : conserver une seule mesure physique hors ligne par pose.
    // Lecture NTAG215 (deux tags), poids stable, aucun POST ni ecriture NFC.
    // Il faudra refaire une vraie pesee apres retour du Bridge.
    static String offline_capture_latch;
    static uint32_t offline_capture_unload_since=0;
    static uint32_t offline_capture_retry_ms=0;
    if (offline_capture_latch.length()) {
        const bool empty=scale_state.online && scale_state.valid &&
            scale_state.tare_ok && scale_state.cal_ok && !scale_state.fault &&
            scale_state.stable && scale_state.weight_g < W3_U177_AUTO_EMPTY_G &&
            !nfc.left().tag().present && !nfc.right().tag().present;
        if (empty) {
            if (!offline_capture_unload_since) offline_capture_unload_since=now;
            else if ((uint32_t)(now-offline_capture_unload_since)>=W3_U177_AUTO_UNLOAD_MS) {
                offline_capture_latch="";
                offline_capture_unload_since=0;
            }
        } else offline_capture_unload_since=0;
    }
    if (weight_trigger && !w3_p21e_post_encode_hold &&
        !w3_p21f_manual_assignment_ui_active() &&
        (!wifi_ok || !bridge_ok) && demo_state==D_HOME && !nfc_session_owned && !dual_pending &&
        !nfc_maintenance_scan_active && nfc_dirty_selected_index<0 &&
        !recycle_create.offer_active && !recycle_create.product_mode &&
        !w3_u177_auto_started && present_pair.length() &&
        present_pair!=offline_capture_latch &&
        w3_u177_auto_candidate_since_ms &&
        (uint32_t)(now-w3_u177_auto_candidate_since_ms)>=W3_U177_AUTO_PAIR_STABLE_MS &&
        (int32_t)(now-offline_capture_retry_ms)>=0) {
        offline_capture_retry_ms=now+5000;
        const int gross=(int)lroundf(scale_state.weight_g);
        if (gross>=30 && gross<=5000 && offline_weight_enqueue_current(gross)) {
            offline_capture_latch=present_pair;
            W3_LOG.printf("[W3 OFFLINE] paire stable stockee sans Bridge, %u/8 entree(s)\n",
                          (unsigned)offline_weight_queue.usedCount());
        } else {
            W3_LOG.println("[W3 OFFLINE] echec capture (tags incompatibles/absents, lecture ou file pleine)");
        }
    }
    const bool normal_flow = weight_trigger && wifi_ok && bridge_ok &&
        !w3_p21f_manual_assignment_ui_active() &&
        !w3_p21e_post_encode_hold && !dest_waiting_for_unload() &&
        demo_state == D_HOME && !live_session_screen &&
        !nfc_maintenance_scan_active && !dual_pending && !nfc_session_owned &&
        !external_create.active && !recycle_create.sync_blocked &&
        !recycle_create.offer_active && !recycle_create.product_mode &&
        nfc_dirty_selected_index < 0 && !nfc_dirty_wait_pair_removal;
    // P3: identification remains untouched until worker TLS has exited.
    // Crucial: do NOT latch w3_u177_auto_started while the worker exists,
    // otherwise the once-per-pair transaction could be lost.
    if (normal_flow && w3_bg_active()) w3_bg_stop_async();
    // P11 : instrumentation uniquement. Aucun seuil, verrou ou appel HTTP ne
    // change. Une ligne au plus par seconde tant que la PAIRE COMPLETE est
    // visible et que l'identification autoritaire n'a pas encore demarre.
    // Contrairement au chrono charge->scan, le chrono P11 ne mesure jamais
    // le temps pendant lequel l'utilisateur presente les tags a la main.
    const bool w3_p11_tls_idle = !w3_bg_active();
    const bool w3_p11_tls_rest_ok =
        !w3_p3_last_stop_ms || (uint32_t)(now-w3_p3_last_stop_ms)>=700UL;
    // P34: mature only with the SAME pair physically PRESENT NOW.
    // Short gaps count toward the read-only dwell; any visible UID change
    // or a gap >1.5s resets the timer. This never bypasses NFC write guards.
    const bool w3_p11_pair_stable = p34_pair_mature && present_pair.length();
    const bool w3_p11_weight_ok = w3_u177_auto_weight_ok();
    if (present_pair.length() && w3_p8_pair_ready_at_ms &&
        !w3_u177_auto_started && !w3_p21e_post_encode_hold &&
        !w3_p21f_manual_assignment_ui_active()) {
        static uint32_t last_p11_diag_ms = 0;
        static uint32_t last_p11_pair_stamp = 0;
        if (last_p11_pair_stamp != w3_p8_pair_ready_at_ms) {
            last_p11_pair_stamp = w3_p8_pair_ready_at_ms;
            last_p11_diag_ms = 0;
        }
        if (!last_p11_diag_ms || (uint32_t)(now-last_p11_diag_ms)>=1000UL) {
            last_p11_diag_ms = now;
            // Masque 1=poids trigger, 2=contexte, 4=TLS actif,
            // 8=repos TLS 700ms, 16=stabilite UID, 32=poids U177.
            const uint32_t blockers =
                (weight_trigger ? 0U : 1U) |
                (normal_flow ? 0U : 2U) |
                (w3_p11_tls_idle ? 0U : 4U) |
                (w3_p11_tls_rest_ok ? 0U : 8U) |
                (w3_p11_pair_stable ? 0U : 16U) |
                (w3_p11_weight_ok ? 0U : 32U);
            const auto& w3_p11_s = scale.state();
            W3_LOG.printf(
                "[W3 BENCH-P11] preflight pair_age=%lums blockers=%lu "
                "weight=%.1f stable=%d valid=%d net=%d "
                "uid_age=%lums tls_rest_age=%lums\n",
                (unsigned long)((int32_t)(now-w3_p8_pair_ready_at_ms) >= 0 ?
                    now-w3_p8_pair_ready_at_ms : 0UL),
                (unsigned long)blockers,
                (double)w3_p11_s.weight_g,
                (int)w3_p11_s.stable, (int)w3_p11_s.valid,
                (int)(wifi_ok && bridge_ok),
                (unsigned long)(w3_u177_auto_candidate_since_ms ?
                    now-w3_u177_auto_candidate_since_ms : 0UL),
                (unsigned long)(w3_p3_last_stop_ms ?
                    now-w3_p3_last_stop_ms : 0UL)
            );
        }
    }
    if (normal_flow && w3_p11_tls_idle &&
        w3_p11_tls_rest_ok &&
        present_pair.length() && !w3_u177_auto_started &&
        w3_p11_pair_stable && w3_p11_weight_ok) {
        if (w3_p8_pair_ready_at_ms) {
            W3_LOG.printf(
                "[W3 BENCH-P11] pair->identify=%lums uid_age=%lums "
                "weight=%.1f stable=%d\n",
                (unsigned long)((int32_t)(now-w3_p8_pair_ready_at_ms) >= 0 ?
                    now-w3_p8_pair_ready_at_ms : 0UL),
                (unsigned long)(now-w3_u177_auto_candidate_since_ms),
                (double)scale.state().weight_g,
                (int)scale.state().stable);
        }
        w3_u177_auto_pair = present_pair;
        w3_audio_weigh_signaled_this_pass = false; // nouvelle session reelle
        w3_u177_auto_started = true;
        w3_u177_auto_approved_g = (int)lroundf(scale_state.weight_g);
        W3_LOG.printf("[W3 AUTO] PAIRE STABLE brut=%d g : identify unique pour ce passage\n",
                      w3_u177_auto_approved_g);
        if (nfc_scan_wake_ms) {
            W3_LOG.printf("[W3 PERF] Preflight charge->identify=%lums paire=%lums poids_stable=oui\n",
                          (unsigned long)(now - nfc_scan_wake_ms),
                          (unsigned long)(now - w3_u177_auto_candidate_since_ms));
        }
        nfc_process_weigh_pair(nfc.left().tag(), nfc.right().tag(),
                               w3_u177_auto_approved_g);
    }
    // Un changement de paire ne rearme jamais la transaction en cours.
    // Il faut retirer la bobine et les deux tags (balance <25g >1,5s).
#endif
}

static bool wifi_credentials_save(
    const String& ssid,
    const String& password
) {
    if (!ssid.length())
        return false;

    Preferences prefs;

    // Mode RW volontaire : le namespace est cree proprement s'il n'existe pas.
    if (!prefs.begin("w3wifi", false))
        return false;

    bool verified = false;
    if (w3_usb_wifi_connect_attempt) {
        // USB first install: "ssid" is the legacy boot-time presence marker.
        // Write and verify password FIRST: an interrupted/failed password write
        // must never leave a standalone SSID that is mistaken for valid Wi-Fi.
        const size_t pass_written = prefs.putString("pass", password);
        const bool pass_ok = (pass_written > 0 || password.length() == 0) &&
            prefs.getString("pass", "__W3_MISSING__") == password;
        if (pass_ok) {
            const size_t ssid_written = prefs.putString("ssid", ssid);
            verified = ssid_written > 0 &&
                prefs.getString("ssid", "") == ssid &&
                prefs.getString("pass", "__W3_MISSING__") == password;
        }
        if (!verified) {
            // Best-effort cleanup. If NVS is unavailable, report failure;
            // Windows must not assume the result of an interrupted commit.
            prefs.remove("ssid");
            prefs.remove("pass");
        }
    } else {
        // Preserve the historical touchscreen Wi-Fi path byte-for-byte in
        // its persistence semantics; no migration of existing installations.
        prefs.putString("ssid", ssid);
        prefs.putString("pass", password);
        verified = prefs.getString("ssid", "") == ssid &&
                   prefs.getString("pass", "") == password;
    }

    prefs.end();

    if (!verified)
        return false;

    wifi_ssid = ssid;
    wifi_password = password;
    wifi_credentials_loaded = true;
    wifi_credentials_from_nvs = true;

    return true;
}

static bool wifi_credentials_clear_only() {
    Preferences prefs;

    if (!prefs.begin("w3wifi", false)) {
        W3_LOG.println(
            "[W3 NET] Impossible d'ouvrir NVS w3wifi pour effacement"
        );
        return false;
    }

    // Efface UNIQUEMENT le namespace Wi-Fi de la Station.
    // Les favoris bobines, files offline, etc. ne sont pas touches.
    prefs.clear();

    const bool cleared =
        prefs.getString("ssid", "").length() == 0 &&
        prefs.getString("pass", "").length() == 0;

    prefs.end();

    if (!cleared) {
        W3_LOG.println(
            "[W3 NET] Echec verification effacement NVS w3wifi"
        );
        return false;
    }

    wifi_ssid = "";
    wifi_password = "";
    wifi_credentials_loaded = true;
    wifi_credentials_from_nvs = false;
    wifi_config_warning_logged = false;

    W3_LOG.println(
        "[W3 NET] Wi-Fi oublie : namespace w3wifi efface"
    );

    return true;
}

static void wifi_credentials_load() {
    if (wifi_credentials_loaded)
        return;

    wifi_credentials_loaded = true;
    wifi_credentials_from_nvs = false;
    wifi_ssid = "";
    wifi_password = "";

    Preferences prefs;

    // RW evite le warning "namespace not found" au tout premier demarrage.
    if (prefs.begin("w3wifi", false)) {
        wifi_ssid = prefs.getString("ssid", "");
        wifi_password = prefs.getString("pass", "");
        prefs.end();
    }

    if (
        wifi_ssid.length() &&
        wifi_ssid != "A_MODIFIER" &&
        wifi_password != "A_MODIFIER"
    ) {
        wifi_credentials_from_nvs = true;

        W3_LOG.print("[W3 NET] Wi-Fi NVS charge SSID=");
        W3_LOG.println(wifi_ssid);
        return;
    }

    wifi_ssid = "";
    wifi_password = "";
W3_LOG.println("[W3 NET] Wi-Fi : aucun identifiant enregistre");
}

static bool wifi_credentials_configured() {
    if (!wifi_credentials_loaded)
        wifi_credentials_load();

    // PUR : appele dans chaque cycle par wifi_service().
    // Ne jamais initialiser/loguer le worker ici.
    return
        wifi_ssid.length() &&
        wifi_ssid != "A_MODIFIER" &&
        wifi_password != "A_MODIFIER";
}

} // namespace

// USB entry point called from w3_m5_u177_probe.cpp: external C++ linkage.
// Keep all Wi-Fi state and helpers in the same translation unit.
// W3SETUP/2: optional first-run Wi-Fi over physical USB.
// On success only the existing wifi_service()/wifi_credentials_save() writes NVS.
// No command path may expose or log the password, SSID or raw UART frame.
void w3_setup_wifi_serial_handle(const char* raw) {
    char line[192] = {};
    char* args[6] = {};
    size_t count = 0;
    const size_t raw_len = raw ? strlen(raw) : 0;
    if (!raw || raw_len == 0 || raw_len > w3setup::MAX_LINE) {
        W3_LOG.println("W3SETUP/2 ERROR");
        return;
    }
    memcpy(line, raw, raw_len);
    const bool parsed = w3setup::tokens(line, args, count);
    if (!parsed || count < 3 || strcmp(args[0],"w3setup") || strcmp(args[1],"wifi")) {
        W3_LOG.println("W3SETUP/2 ERROR");
        w3setup::wipe(line,sizeof line);
        return;
    }
    wifi_credentials_load();
    const bool free_to_setup = !wifi_credentials_configured() &&
        !wifi_credentials_from_nvs && !wifi_setup_connecting &&
        !w3_bridge_configured() &&
        !nfc_session_owned && !dual_pending && WiFi.status() != WL_CONNECTED;
    if (count == 3 && !strcmp(args[2],"status")) {
        const bool connected = (WiFi.status()==WL_CONNECTED);
        const bool saved = wifi_credentials_from_nvs;
        const IPAddress ip = connected ? WiFi.localIP() : IPAddress(0,0,0,0);
        W3_LOG.printf("W3SETUP/2 WIFI=%s SAVED=%s IP=%s\n",
                      connected?"CONNECTED":"OFFLINE", saved?"YES":"NO",
                      connected?ip.toString().c_str():"NONE");
    } else if (count == 3 && !strcmp(args[2],"begin")) {
        char nonce[17] = {};
        const uint64_t entropy = (static_cast<uint64_t>(esp_random()) << 32) | esp_random();
        const auto result = w3_usb_wifi_session.begin(millis(),entropy,free_to_setup,nonce);
        if (result.status==w3setup::Status::Ready)
            W3_LOG.printf("W3SETUP/2 READY NONCE=%s\n",nonce);
        else W3_LOG.println("W3SETUP/2 REFUSED");
        w3setup::wipe(nonce,sizeof nonce);
    } else if (count == 4 && !strcmp(args[2],"cancel")) {
        if (w3_usb_wifi_connect_attempt && w3_usb_wifi_nonce_matches(args[3])) {
            // Cancel the already accepted Wi-Fi attempt BEFORE it can be persisted.
            w3_usb_wifi_abort_for_touchscreen();
        } else {
            const auto result = w3_usb_wifi_session.cancel(millis(),args[3]);
            W3_LOG.println(result.status==w3setup::Status::Cancelled ?
                           "W3SETUP/2 CANCELLED" : "W3SETUP/2 REFUSED");
        }
    } else if (count == 4 && !strcmp(args[2],"commit")) {
        if (w3_usb_wifi_connect_attempt && !w3_usb_wifi_host_committed &&
            w3_usb_wifi_nonce_matches(args[3]) && WiFi.status() == WL_CONNECTED &&
            !wifi_credentials_from_nvs) {
            w3_usb_wifi_host_committed = true;
            W3_LOG.println("W3SETUP/2 COMMITTING");
        } else W3_LOG.println("W3SETUP/2 REFUSED");
    } else if (count == 6 && !strcmp(args[2],"set")) {
        auto result = w3_usb_wifi_session.set(millis(),args[3],args[4],args[5],free_to_setup);
        if (result.status==w3setup::Status::Connecting && result.connect) {
            // The original session is consumed: keep a cancel-only token.
            memcpy(w3_usb_wifi_cancel_nonce,args[3],16);
            w3_usb_wifi_cancel_nonce[16]='\0';
            wifi_ssid=String(result.ssid);
            wifi_password=String(result.password);
            wifi_credentials_loaded=true;
            wifi_credentials_from_nvs=false;
            wifi_setup_connecting=true;
            w3_usb_wifi_connect_attempt=true;
            w3_usb_wifi_host_committed=false;
            w3_usb_wifi_started_ms=millis();
            wifi_config_warning_logged=false;
            wifi_ok=false;
            bridge_ok=false;
            bridge_fail_count=0;
            last_bridge_check=0;
            WiFi.disconnect(false,false);
            wifi_state=W3_WIFI_IDLE;
            W3_LOG.println("W3SETUP/2 CONNECTING");
        } else W3_LOG.println("W3SETUP/2 REFUSED");
        w3setup::wipe(result.ssid,sizeof result.ssid);
        w3setup::wipe(result.password,sizeof result.password);
    } else W3_LOG.println("W3SETUP/2 ERROR");
    w3setup::wipe(line,sizeof line);
}

namespace {

static void w3_usb_wifi_abort_for_touchscreen() {
    w3_usb_wifi_session.clear();
    w3_usb_wifi_forget_cancel_nonce();
    w3_usb_wifi_host_committed=false;
    w3_usb_wifi_started_ms=0;
    if (!w3_usb_wifi_connect_attempt) return;
    WiFi.disconnect(false, false);
    wifi_ssid = "";
    wifi_password = "";
    wifi_setup_connecting = false;
    wifi_credentials_loaded = false;
    wifi_credentials_load(); // restore only the previously valid NVS credentials
    wifi_ok = false;
    bridge_ok = false;
    bridge_fail_count = 0;
    last_bridge_check = 0;
    wifi_state = W3_WIFI_DISABLED;
    w3_usb_wifi_connect_attempt = false;
    W3_LOG.println("W3SETUP/2 CANCELLED");
}

static void wifi_schedule_retry(uint32_t now) {
    wifi_state = W3_WIFI_WAIT_RETRY;
    wifi_next_retry_ms = now + WIFI_RETRY_DELAY_MS;
}

static void wifi_request_scan() {
    wifi_scan_requested = true;

    lvgl_port_lock(-1);
    w3v03_ui_wifi_scan_started();
    lvgl_port_unlock();
}

static void wifi_scan_service() {

    if (wifi_scan_requested && !wifi_scan_running) {
        wifi_scan_requested = false;

        WiFi.scanDelete();

        const int16_t rc =
            WiFi.scanNetworks(
                true,
                true
            );

        if (rc == WIFI_SCAN_FAILED) {
            W3_LOG.println(
                "[W3 NET] Scan Wi-Fi : lancement impossible"
            );
            return;
        }

        wifi_scan_running = true;

        W3_LOG.println(
            "[W3 NET] Scan Wi-Fi : demarre"
        );

        return;
    }

    if (!wifi_scan_running)
        return;

    const int16_t result =
        WiFi.scanComplete();

    if (result == WIFI_SCAN_RUNNING)
        return;

    wifi_scan_running = false;
    wifi_scan_count = 0;

    if (result < 0) {
        W3_LOG.printf(
            "[W3 NET] Scan Wi-Fi : erreur=%d\n",
            (int)result
        );
        WiFi.scanDelete();
        return;
    }

    for (
        int i=0;
        i<result &&
        wifi_scan_count<WIFI_SCAN_MAX_NETWORKS;
        ++i
    ) {
        const String ssid = WiFi.SSID(i);

        if (!ssid.length())
            continue;

        bool duplicate = false;

        for (
            int j=0;
            j<wifi_scan_count;
            ++j
        ) {
            if (wifi_scan_ssid[j] == ssid) {
                duplicate = true;

                if (
                    WiFi.RSSI(i) >
                    wifi_scan_rssi[j]
                ) {
                    wifi_scan_rssi[j] =
                        WiFi.RSSI(i);

                    wifi_scan_open[j] =
                        WiFi.encryptionType(i) ==
                        WIFI_AUTH_OPEN;
                }

                break;
            }
        }

        if (duplicate)
            continue;

        const int n = wifi_scan_count++;

        wifi_scan_ssid[n] = ssid;
        wifi_scan_rssi[n] = WiFi.RSSI(i);

        wifi_scan_open[n] =
            WiFi.encryptionType(i) ==
            WIFI_AUTH_OPEN;
    }

    // Tri signal fort -> faible
    for (
        int i=0;
        i<wifi_scan_count-1;
        ++i
    ) {
        for (
            int j=i+1;
            j<wifi_scan_count;
            ++j
        ) {
            if (
                wifi_scan_rssi[j] >
                wifi_scan_rssi[i]
            ) {
                String tmpS = wifi_scan_ssid[i];
                wifi_scan_ssid[i] =
                    wifi_scan_ssid[j];
                wifi_scan_ssid[j] =
                    tmpS;

                const int32_t tmpR =
                    wifi_scan_rssi[i];

                wifi_scan_rssi[i] =
                    wifi_scan_rssi[j];
                wifi_scan_rssi[j] =
                    tmpR;

                const bool tmpO =
                    wifi_scan_open[i];

                wifi_scan_open[i] =
                    wifi_scan_open[j];
                wifi_scan_open[j] =
                    tmpO;
            }
        }
    }

    const char* labels[
        WIFI_SCAN_MAX_NETWORKS
    ] = {};

    for (
        int i=0;
        i<wifi_scan_count;
        ++i
    ) {
        const char* quality =
            wifi_scan_rssi[i] >= -55
                ? "fort"
                : (
                    wifi_scan_rssi[i] >= -70
                        ? "moyen"
                        : "faible"
                );

        wifi_scan_label[i] =
            wifi_scan_ssid[i] +
            "  |  " +
            String(quality);

        if (wifi_scan_open[i])
            wifi_scan_label[i] += "  | ouvert";

        labels[i] =
            wifi_scan_label[i].c_str();

        W3_LOG.printf(
            "[W3 NET] Wi-Fi #%d SSID=%s RSSI=%ld %s\n",
            i,
            wifi_scan_ssid[i].c_str(),
            (long)wifi_scan_rssi[i],
            wifi_scan_open[i]
                ? "OPEN"
                : "SECURE"
        );
    }

    lvgl_port_lock(-1);

    w3v03_ui_wifi_set_networks(
        labels,
        wifi_scan_count
    );

    lvgl_port_unlock();

    W3_LOG.printf(
        "[W3 NET] Scan Wi-Fi termine : %d reseaux\n",
        wifi_scan_count
    );

    WiFi.scanDelete();
}

static void wifi_service() {
    const uint32_t now = millis();
    // No implicit NVS commit if the USB client disappears or fails to confirm.
    // The host has 60 seconds after SET to explicitly COMMIT this attempt.
    if (w3_usb_wifi_connect_attempt && !w3_usb_wifi_host_committed &&
        (uint32_t)(now - w3_usb_wifi_started_ms) >= 60000U) {
        w3_usb_wifi_abort_for_touchscreen();
        return;
    }

    // Tant que les identifiants n'ont pas ete renseignes, ne jamais appeler
    // WiFi.begin(). Cela supprime les boucles "sta is connecting, cannot set
    // config" et laisse le reste de la station (UI + NFC) fonctionner seul.
    if (!wifi_credentials_configured()) {
        if (!wifi_config_warning_logged) {
            W3_LOG.println(
                "[W3 NET] Wi-Fi non configure : aucun reseau enregistre"
                ""
            );
            wifi_config_warning_logged = true;
        }

        wifi_ok = false;
        bridge_ok = false;
        bridge_fail_count = 0;
        wifi_state = W3_WIFI_DISABLED;
        return;
    }

    wifi_config_warning_logged = false;
    const wl_status_t status = WiFi.status();

    // Lorsque l'assistant est ouvert, la connexion automatique est suspendue
    // tant que l'utilisateur n'a pas appuye sur "Connexion".
    if (
        wifi_setup_screen_active &&
        !wifi_setup_connecting
    ) {
        if (status == WL_CONNECTED) {
            wifi_ok = true;
            wifi_state = W3_WIFI_CONNECTED;
        }

        return;
    }

    if (status == WL_CONNECTED) {
        // Physical USB install is two-phase: connection alone MUST NOT save NVS.
        if (w3_usb_wifi_connect_attempt && !w3_usb_wifi_host_committed)
            return;
        if (!wifi_ok) {
            wifi_ok = true;
            wifi_state = W3_WIFI_CONNECTED;
            last_bridge_check = 0;
            bridge_fail_count = 0;

            if (w3_usb_wifi_connect_attempt) {
                W3_LOG.print("[W3 NET] Wi-Fi OK IP=");
            } else {
                W3_LOG.print("[W3 NET] Wi-Fi OK SSID=");
                W3_LOG.print(wifi_ssid);
                W3_LOG.print(" IP=");
            }
            W3_LOG.println(WiFi.localIP());

            // Wi-Fi deja configure mais Station sans Bridge.
            // Sur une installation neuve, ouvrir l'assistant une seule fois.
            if (
                !wifi_setup_connecting &&
                !w3_bridge_configured() &&
                !bridge_setup_auto_prompted
            ) {
                bridge_setup_auto_prompted = true;

                W3_LOG.println(
                    "[W3 NET] Bridge non configure : ouverture assistant"
                );

                lvgl_port_lock(-1);

                w3v03_ui_bridge_set_base_url("");
                w3v03_ui_bridge_status(
                    "CONFIGUREZ LE BRIDGE"
                );
                w3v03_ui_set_stage(
                    W3V03_STAGE_BRIDGE_SETUP
                );

                lvgl_port_unlock();
            }
        } else {
            wifi_state = W3_WIFI_CONNECTED;
        }

        if (wifi_setup_connecting) {
            wifi_setup_connecting = false;

            if (
                wifi_credentials_save(
                    wifi_ssid,
                    wifi_password
                )
            ) {
                if (w3_usb_wifi_connect_attempt) {
                    W3_LOG.println("[W3 NET] Assistant USB : identifiants Wi-Fi sauvegardes");
                } else {
                    W3_LOG.print("[W3 NET] Assistant Wi-Fi : NVS sauvegarde SSID=");
                    W3_LOG.println(wifi_ssid);
                }

                wifi_setup_screen_active = false;

                lvgl_port_lock(-1);

                if (!w3_bridge_configured()) {
                    bridge_setup_auto_prompted = true;

                    W3_LOG.println(
                        "[W3 NET] Wi-Fi configure : configuration Bridge requise"
                    );

                    w3v03_ui_bridge_set_base_url("");
                    w3v03_ui_bridge_status(
                        "CONFIGUREZ LE BRIDGE"
                    );
                    w3v03_ui_set_stage(
                        W3V03_STAGE_BRIDGE_SETUP
                    );
                }
                else {
                    w3v03_ui_set_stage(
                        W3V03_STAGE_HOME
                    );
                }

                lvgl_port_unlock();
            }
            else {
                lvgl_port_lock(-1);
                w3v03_ui_wifi_status(
                    "Connecte mais sauvegarde NVS impossible."
                );
                lvgl_port_unlock();
            }
            if (w3_usb_wifi_connect_attempt) {
                if (wifi_credentials_from_nvs) {
                    W3_LOG.println("W3SETUP/2 WIFI=SAVED");
                } else {
                    W3_LOG.println("W3SETUP/2 WIFI=SAVE_ERROR");
                    // Fail closed: do not keep using a network with an unsaved password.
                    WiFi.disconnect(false, false);
                    wifi_ssid = "";
                    wifi_password = "";
                    wifi_credentials_loaded = false;
                    wifi_credentials_load();
                    wifi_ok = false;
                    bridge_ok = false;
                    bridge_fail_count = 0;
                    last_bridge_check = 0;
                    wifi_state = W3_WIFI_DISABLED;
                }
                w3_usb_wifi_connect_attempt=false;
                w3_usb_wifi_host_committed=false;
                w3_usb_wifi_started_ms=0;
                w3_usb_wifi_forget_cancel_nonce();
            }
        }

        return;
    }

    // Une connexion etablie vient de tomber : on remet aussi le Bridge a
    // l'etat hors ligne et on attend avant de relancer une seule tentative.
    if (wifi_ok) {
        W3_LOG.printf("[W3 NET] Wi-Fi perdu (status=%d)\n", (int)status);
        wifi_ok = false;
        bridge_ok = false;
        bridge_fail_count = 0;
        last_bridge_check = 0;
        wifi_schedule_retry(now);
        return;
    }

    if (wifi_state == W3_WIFI_DISABLED)
        wifi_state = W3_WIFI_IDLE;

    if (wifi_state == W3_WIFI_CONNECTING) {
        if ((uint32_t)(now - wifi_connect_started_ms) < WIFI_CONNECT_TIMEOUT_MS)
            return;

        W3_LOG.printf(
            "[W3 NET] Wi-Fi timeout apres %lu ms (status=%d), nouvelle tentative dans %lu ms\n",
            (unsigned long)WIFI_CONNECT_TIMEOUT_MS,
            (int)status,
            (unsigned long)WIFI_RETRY_DELAY_MS
        );

        // Arrete proprement la tentative precedente avant d'en programmer une
        // autre. Ne jamais rappeler WiFi.begin() pendant WL_IDLE_STATUS.
        WiFi.disconnect(false, false);

        if (wifi_setup_connecting) {
            wifi_setup_connecting = false;
            wifi_ok = false;
            bridge_ok = false;
            bridge_fail_count = 0;
            wifi_state = W3_WIFI_DISABLED;
            if (w3_usb_wifi_connect_attempt) {
                wifi_ssid = "";
                wifi_password = "";
                wifi_credentials_loaded = true;
                wifi_config_warning_logged = false;
                w3_usb_wifi_connect_attempt = false;
                w3_usb_wifi_host_committed = false;
                w3_usb_wifi_started_ms = 0;
                w3_usb_wifi_forget_cancel_nonce();
                W3_LOG.println("W3SETUP/2 WIFI=FAILED");
            }

            lvgl_port_lock(-1);
            w3v03_ui_wifi_status(
                "Connexion impossible. Verifiez le mot de passe."
            );
            lvgl_port_unlock();

            return;
        }

        wifi_schedule_retry(now);
        return;
    }

    if (wifi_state == W3_WIFI_CONNECTED) {
        wifi_schedule_retry(now);
        return;
    }

    if (wifi_state == W3_WIFI_WAIT_RETRY) {
        if ((int32_t)(now - wifi_next_retry_ms) < 0)
            return;
        wifi_state = W3_WIFI_IDLE;
    }

    if (wifi_state == W3_WIFI_IDLE) {
        if (w3_usb_wifi_connect_attempt) {
            W3_LOG.println("[W3 NET] Connexion Wi-Fi depuis USB");
        } else {
            W3_LOG.print("[W3 NET] Wi-Fi connexion a ");
            W3_LOG.println(wifi_ssid);
        }

        // WiFi.mode() est initialise une seule fois au demarrage de la tache.
        // Ici, chaque tentative possede son propre timeout et WiFi.begin() ne
        // peut donc plus etre rappele pendant qu'une connexion est en cours.
        WiFi.begin(wifi_ssid.c_str(), wifi_password.c_str());
        wifi_connect_started_ms = now;
        wifi_state = W3_WIFI_CONNECTING;
    }
}

// P20: read-only health over the already CA-verified catalogue TLS channel.
// This prevents a second handshake when filtered UI String allocations have
// fragmented the internal heap. Implemented alongside the channel owner.
static bool w3_p20_health_reuse_ready();
static int w3_p20_health_reuse_get();
static bool w3_p34_home_unload_tls_hold();

static void check_bridge_if_due() {
    uint32_t now = millis();

    if (!wifi_ok) {
        bridge_ok = false;
        bridge_fail_count = 0;
        return;
    }

    if (!w3_bridge_configured()) {
        bridge_ok = false;
        bridge_fail_count = 0;
        return;
    }

    if (
        last_bridge_check != 0 &&
        now - last_bridge_check < 10000
    ) {
        return;
    }

    last_bridge_check = now;

    int code=-1;
    if (w3_p20_health_reuse_ready()) {
        // No additional socket, no TLS renegotiation and no write operation.
        code=w3_p20_health_reuse_get();
    } else {
        // Do not repeatedly trigger an impossible mbedTLS allocation once
        // fragmentation makes the contiguous heap smaller than the guard.
        // Fail closed: never report Bridge ON based on a cached success.
        const bool https=w3_bridge_base_url().startsWith("https://");
        const size_t largest=heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        if (https && largest<26000U) {
            static uint32_t last_mem_warning=0;
            if (!last_mem_warning || (uint32_t)(now-last_mem_warning)>=30000UL) {
                W3_LOG.printf("[W3 P20] health differe: TLS sans session int_free=%u largest=%u minimum=%u\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                    (unsigned)largest,26000U);
                last_mem_warning=now;
            }
        } else {
            W3SerialHTTPClient http;
            http.setConnectTimeout(350);
            http.setTimeout(1200);
            if (w3_bridge_http_begin(http, W3_BRIDGE_HEALTH_URL))
                code=W3_AUTH_GET(http);
            http.end();
        }
    }

    if (code == 200) {
        bridge_fail_count = 0;
        bridge_ok = true;
    } else {
        if (bridge_fail_count < 255)
            bridge_fail_count++;

        // Un seul GET rate ne fait plus passer le badge au rouge.
        if (bridge_fail_count >= 3)
            bridge_ok = false;
    }

    W3_LOG.print("[W3 HMI] Bridge HTTP ");
    W3_LOG.print(code);
    W3_LOG.print(" / fails=");
    W3_LOG.println(bridge_fail_count);
}

static void reset_demo();

static int extract_json_int(
    const String &body,
    const char *key
) {
    String needle = String("\"") + key + "\"";
    int p = body.indexOf(needle);
    if (p < 0)
        return 0;

    p = body.indexOf(':', p);
    if (p < 0)
        return 0;

    p++;
    while (
        p < (int)body.length() &&
        (
            body[p] == ' ' ||
            body[p] == '\t'
        )
    ) {
        p++;
    }

    int sign = 1;
    if (
        p < (int)body.length() &&
        body[p] == '-'
    ) {
        sign = -1;
        p++;
    }

    int value = 0;
    bool found = false;

    while (
        p < (int)body.length() &&
        body[p] >= '0' &&
        body[p] <= '9'
    ) {
        found = true;
        value = value * 10 + (body[p] - '0');
        p++;
    }

    return found ? value * sign : 0;
}

static String extract_json_string(
    const String &body,
    const char *key
) {
    String needle = String("\"") + key + "\"";
    int p = body.indexOf(needle);
    if (p < 0) return String();

    p = body.indexOf(':', p);
    if (p < 0) return String();
    p++;

    while (
        p < (int)body.length() &&
        (body[p] == ' ' || body[p] == '\t')
    ) p++;

    if (p >= (int)body.length() || body[p] != '"')
        return String();
    p++;

    int e = p;
    bool escaped = false;
    while (e < (int)body.length()) {
        const char c = body[e];
        if (!escaped && c == '"') break;
        if (!escaped && c == '\\') escaped = true;
        else escaped = false;
        ++e;
    }
    if (e >= (int)body.length()) return String();
    return json_unescape(body.substring(p, e));
}

static String json_escape(const String &value) {
    String escaped;
    escaped.reserve(value.length() + 8);

    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (c == '\\' || c == '"') {
            escaped += '\\';
            escaped += c;
        } else if (c == '\n') {
            escaped += "\\n";
        } else if (c == '\r') {
            escaped += "\\r";
        } else if (c == '\t') {
            escaped += "\\t";
        } else if (static_cast<uint8_t>(c) >= 32) {
            escaped += c;
        }
    }

    return escaped;
}

static bool extract_json_bool(
    const String &body,
    const char *key,
    bool *found
) {
    String needle = String("\"") + key + "\"";
    int p = body.indexOf(needle);

    if (p < 0) {
        if (found) *found = false;
        return false;
    }

    p = body.indexOf(':', p);
    if (p < 0) {
        if (found) *found = false;
        return false;
    }

    p++;

    while (
        p < (int)body.length() &&
        (
            body[p] == ' ' ||
            body[p] == '\t'
        )
    ) {
        p++;
    }

    if (body.startsWith("true", p)) {
        if (found) *found = true;
        return true;
    }

    if (body.startsWith("false", p)) {
        if (found) *found = true;
        return false;
    }

    if (found) *found = false;
    return false;
}



// W3 V1.8.94J -- destination choices + NVS-backed retry of assignment intents.
// Do not send physical printer load/unload commands from this module.
struct W3DestJob {
    int32_t spool_id;
    int32_t printer_id;
    int32_t ams_id;
    int32_t tray_id;
    uint8_t mode; // 1=stock 2=external 3=ams
    uint8_t reserved[3];
};
static constexpr int W3_DEST_QUEUE_MAX = 8;
static W3DestJob w3_dest_queue[W3_DEST_QUEUE_MAX] = {};
static bool w3_dest_queue_loaded = false;
static int w3_dest_spool = 0;
static bool w3_dest_user_requested = false;
static uint32_t w3_dest_empty_since = 0;
static uint32_t w3_dest_last_send = 0;
static String w3_dest_message = "Retrait sans choix : Stock automatique.";
// P23C: dernier choix *enregistre* (independant du slot affiche en consultation).
static int w3_dest_confirm_mode=0, w3_dest_confirm_state=0;
static int w3_dest_confirm_printer=0, w3_dest_confirm_ams=0, w3_dest_confirm_tray=0;
static String w3_dest_confirm_label="";
struct W3DestPrinter { int id=0; String name; };
struct W3DestSlot { int ams=0; int tray=0; String name; };
static W3DestPrinter w3_dest_printers[8];
static W3DestSlot w3_dest_slots[32];
static int w3_dest_printer_count=0, w3_dest_printer_idx=-1;
static int w3_dest_slot_count=0, w3_dest_slot_idx=-1;
static bool w3_sleep_enabled=false;
static int w3_sleep_minutes=5;
static bool w3_sleep_loaded=false;
static uint32_t w3_sleep_last_user_activity=0;
static bool w3_sleep_last_weight_present=false;
static bool w3_tools_from_scale=false;

static void dest_queue_load() {
    if (w3_dest_queue_loaded) return;
    w3_dest_queue_loaded=true;
    Preferences prefs;
    if (prefs.begin("w3destq",true)) {
        if (prefs.getUInt("format",0)==1 &&
            prefs.getBytesLength("jobs")==sizeof(w3_dest_queue)) {
            prefs.getBytes("jobs",w3_dest_queue,sizeof(w3_dest_queue));
            for (auto &j : w3_dest_queue)
                if (j.spool_id<=0 || j.mode<1 || j.mode>3) j=W3DestJob{};
        }
        prefs.end();
    }
}
static bool dest_queue_save() {
    Preferences prefs;
    if (!prefs.begin("w3destq",false)) return false;
    const size_t n=prefs.putBytes("jobs",w3_dest_queue,sizeof(w3_dest_queue));
    const bool version_ok=prefs.putUInt("format",1)>0;
    prefs.end();
    return n==sizeof(w3_dest_queue) && version_ok;
}
static bool dest_queue_add(int spool, uint8_t mode, int printer=0, int ams=0, int tray=0) {
    dest_queue_load();
    int at=-1;
    for (int i=0;i<W3_DEST_QUEUE_MAX;++i) {
        if (w3_dest_queue[i].spool_id==spool) {at=i;break;}
        if (at<0 && w3_dest_queue[i].spool_id==0) at=i;
    }
    if (spool<=0 || at<0) {
        W3_LOG.printf("[W3 DEST] FILE PLEINE ou spool invalide : %d\n",spool);
        return false;
    }
    W3DestJob before=w3_dest_queue[at];
    w3_dest_queue[at]=W3DestJob{spool,printer,ams,tray,mode,{0,0,0}};
    if (dest_queue_save()) return true;
    w3_dest_queue[at]=before;
    W3_LOG.println("[W3 DEST] ERREUR NVS : affectation non enregistree");
    return false;
}
static void dest_queue_clear(int spool) {
    dest_queue_load();
    for (auto &j : w3_dest_queue) if (j.spool_id==spool) {
        j=W3DestJob{};
        if(!dest_queue_save()) W3_LOG.println("[W3 DEST] ERREUR NVS apres confirmation, reessai idempotent possible");
        return;
    }
}
static bool dest_http_get(const String& path, String& response) {
    if (!wifi_ok || !bridge_ok) return false;
    W3SerialHTTPClient http;
    http.setConnectTimeout(1500);
    http.setTimeout(4500);
    if (!w3_bridge_http_begin(http,w3_bridge_url(path.c_str()))) return false;
    int code=W3_AUTH_GET(http);
    if (code==200) response=http.getString();
    http.end();
    if (code!=200) W3_LOG.printf("[W3 DEST] GET %s HTTP=%d\n",path.c_str(),code);
    return code==200;
}
static bool dest_send_job(const W3DestJob& job) {
    if (!wifi_ok || !bridge_ok || job.spool_id<=0) return false;
    String payload="{\"spool_id\":"+String(job.spool_id)+",\"destination\":\""+
                  String(job.mode==1?"stock":job.mode==2?"external":"ams")+"\"";
    if(job.mode==3) payload+=",\"printer_id\":"+String(job.printer_id)+
                                ",\"ams_id\":"+String(job.ams_id)+
                                ",\"tray_id\":"+String(job.tray_id);
    payload+="}";
    W3SerialHTTPClient http;
    http.setConnectTimeout(1500);
    http.setTimeout(5500);
    if (!w3_bridge_http_begin(http,w3_bridge_url("/api/spool/destinations/apply"))) return false;
    http.addHeader("Content-Type","application/json");
    const int code=W3_AUTH_POST(http,payload);
    const String body=code>0?http.getString():"";
    http.end();
    const bool okay=code==200 && extract_json_string(body,"status")=="verified" &&
                    extract_json_int(body,"spool_id")==job.spool_id;
    W3_LOG.printf("[W3 DEST] apply spool=%ld mode=%d HTTP=%d verified=%s\n",
                  static_cast<long>(job.spool_id),job.mode,code,okay?"oui":"non");
    if (okay) dest_queue_clear(job.spool_id);
    return okay;
}
// Read JSON objects from one *top-level* named array; no third-party JSON
// dependency or unbounded recursive allocation. Empty/invalid -> no choices.
static int dest_objects(const String& json,const char* key,String* out,int limit) {
    const String needle=String("\"")+key+"\"";
    int p=json.indexOf(needle);
    if(p<0 || (p=json.indexOf('[',p))<0) return 0;
    int count=0, level=0, start=-1;
    bool quoted=false, escaped=false;
    for(int i=p+1;i<(int)json.length();++i) {
        char c=json[i];
        if (quoted) {
            if (!escaped && c=='"') quoted=false;
            if (!escaped && c=='\\') escaped=true;
            else escaped=false;
            continue;
        }
        if(c=='"'){quoted=true;continue;}
        if(c=='[' && level==0) return 0; // unexpected nested item
        if(c=='{' && level++==0) start=i;
        if(c=='}' && level>0 && --level==0 && start>=0) {
            if(count<limit) out[count++]=json.substring(start,i+1);
            start=-1;
        }
        if(c==']' && level==0) break;
    }
    return count;
}
static void dest_show_ui() {
    const String pname=(w3_dest_printer_idx>=0 && w3_dest_printer_idx<w3_dest_printer_count)
        ? w3_dest_printers[w3_dest_printer_idx].name : String("Imprimante : choisir");
    const String sname=(w3_dest_slot_idx>=0 && w3_dest_slot_idx<w3_dest_slot_count)
        ? w3_dest_slots[w3_dest_slot_idx].name : String("Aucun slot libre");
    const bool same_ams_slot=w3_dest_confirm_mode==3 && w3_dest_printer_idx>=0 &&
        w3_dest_slot_idx>=0 && w3_dest_printers[w3_dest_printer_idx].id==w3_dest_confirm_printer &&
        w3_dest_slots[w3_dest_slot_idx].ams==w3_dest_confirm_ams &&
        w3_dest_slots[w3_dest_slot_idx].tray==w3_dest_confirm_tray;
    lvgl_port_lock(-1);
    w3v03_ui_destination_show(w3_dest_spool,pname.c_str(),sname.c_str(),w3_dest_message.c_str(),
                               w3_dest_confirm_mode,w3_dest_confirm_state,
                               w3_dest_confirm_label.c_str(),w3_dest_printer_count>1,same_ams_slot,
                               w3_dest_slot_count);
    lvgl_port_unlock();
}
static bool dest_load_options(bool slots_only) {
    const int printer_id=(w3_dest_printer_idx>=0 && w3_dest_printer_idx<w3_dest_printer_count)
        ? w3_dest_printers[w3_dest_printer_idx].id : 0;
    String path="/api/spool/destinations/options?spool_id="+String(w3_dest_spool);
    if(printer_id>0) path+="&printer_id="+String(printer_id);
    String body;
    if(!dest_http_get(path,body)) {
        w3_dest_message="Bridge inaccessible : choix AMS indisponibles. Stock reste possible.";
        return false;
    }
    if(body.length()>20000) {w3_dest_message="Liste AMS trop volumineuse";return false;}
    String items[32];
    if(!slots_only) {
        w3_dest_printer_count=0;w3_dest_printer_idx=-1;
        int n=dest_objects(body,"printers",items,8);
        for(int i=0;i<n;++i) {
            int id=extract_json_int(items[i],"id");
            if(id<=0) continue;
            W3DestPrinter &p=w3_dest_printers[w3_dest_printer_count++];
            p.id=id;
            p.name=extract_json_string(items[i],"name");
            if(p.name.isEmpty()) p.name="Imprimante #"+String(id);
        }
        if(w3_dest_printer_count>0) w3_dest_printer_idx=0;
    }
    w3_dest_slot_count=0;w3_dest_slot_idx=-1;
    // The first printer selection requires a second GET because options for
    // individual AMS slots are printer-scoped.
    if(printer_id>0) {
        int n=dest_objects(body,"slots",items,32);
        for(int i=0;i<n;++i) {
            const int a=extract_json_int(items[i],"ams_id");
            const int t=extract_json_int(items[i],"tray_id");
            const int owner=extract_json_int(items[i],"assigned_spool_id");
            bool seen=false;
            const bool filament=extract_json_bool(items[i],"filament_detected",&seen);
            if(a<0 || t<0 || (owner>0 && owner!=w3_dest_spool) || (seen && filament && owner!=w3_dest_spool))
                continue;
            W3DestSlot &sl=w3_dest_slots[w3_dest_slot_count++];
            sl.ams=a;sl.tray=t;
            // Texte ASCII : certains pictogrammes API s'affichent comme un carre
            // vide avec la police LVGL embarquee.
            sl.name="AMS "+String(a+1)+" - Slot "+String(t+1);
        }
        if(w3_dest_slot_count>0) w3_dest_slot_idx=0;
    }
    w3_dest_message=w3_dest_printer_count==0?"Aucune imprimante disponible":
       (w3_dest_slot_count==0 && printer_id>0?"Aucun slot libre confirme":"Choisis Stock, Externe ou valide AMS.");
    return true;
}
static void dest_new_spool(int spool_id) {
    if(spool_id<=0 || spool_id==w3_dest_spool) return;
    // Aucune nouvelle session ne peut remplacer une intention non persistee.
    // Le controle de preflight NFC bloque egalement le prochain identify.
    if(w3_dest_spool>0) {
        W3_LOG.printf("[W3 DEST] REFUS nouvelle bobine #%d : attente retrait confirme #%d\n",
                      spool_id,w3_dest_spool);
        return;
    }
    w3_dest_spool=spool_id;
    w3_dest_user_requested=false;
    w3_dest_empty_since=0;
    w3_dest_printer_count=0;w3_dest_slot_count=0;
    w3_dest_printer_idx=-1;w3_dest_slot_idx=-1;
    w3_dest_message="Retrait sans choix : Stock automatique.";
    w3_dest_confirm_mode=0;w3_dest_confirm_state=0;
    w3_dest_confirm_printer=0;w3_dest_confirm_ams=0;w3_dest_confirm_tray=0;
    w3_dest_confirm_label="";
    W3_LOG.printf("[W3 DEST] bobine #%d, choix disponible sans minuterie\n",spool_id);
}
static bool dest_waiting_for_unload() { return w3_dest_spool > 0; }

// Ecrit en NVS dans la MEME iteration que le retrait physique confirme.
// Cela libere la session precedente sans attendre d'ACK HTTPS.
// Les jobs portent chacun leur spool_id dans la file NVS (8 entrees).
static bool dest_commit_confirmed_unload(int expected_spool) {
    if(w3_dest_spool<=0) return true; // Session NFC sans affectation active.
    if(expected_spool>0 && expected_spool!=w3_dest_spool) {
        W3_LOG.printf("[W3 DEST] ERREUR session retiree #%d, destination active #%d : aucune mutation\n",
                      expected_spool,w3_dest_spool);
        return false;
    }
    const int spool=w3_dest_spool;
    if(!w3_dest_user_requested) {
        if(!dest_queue_add(spool,1)) {
            W3_LOG.printf("[W3 DEST] ALERTE STOCK NON SAUVE spool=%d (NVS/file pleine)\n",spool);
            w3_dest_message="ATTENTION : Stock NON sauvegarde. Liberer la file NVS.";
            lvgl_port_lock(-1);
            w3v03_ui_set_stage(W3V03_STAGE_DESTINATION);
            lvgl_port_unlock();
            dest_show_ui();
            return false;
        }
        W3_LOG.printf("[W3 DEST] retrait confirme spool=%d -> STOCK NVS OK (sans attente HTTP)\n",spool);
        if(expected_spool>0 && w3_u177_auto_unload_since_ms)
            W3_LOG.printf("[W3 PERF] STOCK memorise %lums apres premier plateau vide qualifie\n",
                          (unsigned long)(millis()-w3_u177_auto_unload_since_ms));
    } else {
        W3_LOG.printf("[W3 DEST] retrait confirme spool=%d -> choix utilisateur conserve\n",spool);
    }
    w3_dest_spool=0;
    w3_dest_empty_since=0;
    // Le retour visuel n'attend ni le reseau ni une seconde stabilisation.
    if(demo_state==D_FINISHED) reset_demo();
    else {
        lvgl_port_lock(-1);
        w3v03_ui_set_stage(W3V03_STAGE_HOME);
        lvgl_port_unlock();
        manual_scale_screen=false;
        auto_scale_opened=false;
    }
    return true;
}

// Fallback pour les parcours manuels (creation/refill) qui ne disposent pas
// encore d'un evenement de retrait automatique NFC.
static void dest_removed_service() {
    // La session NFC automatique possede son propre detecteur de retrait 1,5 s.
    // Ne PAS anticiper cet evenement via ce fallback a 200 ms.
    if(w3_u177_auto_started || w3_dest_spool<=0) return;
    const auto &v=scale.state();
    const bool empty=v.online && v.valid && v.tare_ok && v.cal_ok && !v.fault &&
                     v.stable && fabsf(v.weight_g)<25.0f &&
                     !nfc.left().tag().present && !nfc.right().tag().present;
    if(!empty){w3_dest_empty_since=0;return;}
    const uint32_t now=millis();
    if(w3_dest_empty_since==0) w3_dest_empty_since=now;
    if((uint32_t)(now-w3_dest_empty_since)<200UL) return;
    dest_commit_confirmed_unload(w3_dest_spool);
}
static void dest_retry_service() {
    dest_queue_load();
    // Les demandes d'affectation sont durables en NVS et non urgentes.
    // Ne JAMAIS lancer le POST synchrone (jusqu'a 5.5 s) pendant une pose
    // de bobine ou un preflight : la prochaine detection reste prioritaire.
    const auto& live=scale.state();
    const bool loaded=live.online && live.valid && !live.fault &&
                      (live.weight_g>=25.0f ||
                       (isfinite(live.instant_g) && live.instant_g>=25.0f));
    // Si la NVS etait pleine au retrait, autoriser la vidange d'un ancien
    // job une fois la station PHYSIQUEMENT vide, meme si l'ancienne session
    // NFC reste volontairement verrouillee jusqu'a pouvoir sauver Stock.
    const bool empty_after_unload = w3_u177_auto_unload_since_ms &&
        (uint32_t)(millis()-w3_u177_auto_unload_since_ms)>=W3_U177_AUTO_UNLOAD_MS &&
        !nfc.left().tag().present && !nfc.right().tag().present &&
        live.online && live.valid && !live.fault && fabsf(live.weight_g)<25.0f;
    if(loaded || (w3_u177_auto_started && !empty_after_unload) ||
       nfc_session_owned || dual_pending || !wifi_ok || !bridge_ok ||
       (uint32_t)(millis()-w3_dest_last_send)<10000UL)
        return;
    for(const auto &job:w3_dest_queue) if(job.spool_id>0) {
        w3_dest_last_send=millis();
        W3DestJob copy=job; // dest_send_job may modify the queue.
        const bool verified=dest_send_job(copy);
        if (verified && copy.spool_id==w3_dest_spool &&
            copy.mode==w3_dest_confirm_mode && w3_dest_confirm_state==1 &&
            (copy.mode!=3 || (copy.printer_id==w3_dest_confirm_printer &&
                              copy.ams_id==w3_dest_confirm_ams &&
                              copy.tray_id==w3_dest_confirm_tray))) {
            w3_dest_confirm_state=2;
            w3_dest_message="Bambuddy confirme : destination enregistree.";
            dest_show_ui();
        }
        break;
    }
}
static void dest_sleep_service() {
    if(!w3_sleep_loaded) {
        w3_sleep_loaded=true;
        Preferences prefs;
        if(prefs.begin("w3screen",true)) {
            w3_sleep_enabled=prefs.getBool("on",false);
            w3_sleep_minutes=prefs.getInt("mins",5);
            prefs.end();
        }
        if(w3_sleep_minutes!=1 && w3_sleep_minutes!=5 && w3_sleep_minutes!=10 && w3_sleep_minutes!=30)
            w3_sleep_minutes=5;
        w3_sleep_last_user_activity=millis();
    }
    const uint32_t now=millis();
    const uint32_t last_touch=lvgl_port_last_touch_ms();
    if((int32_t)(last_touch-w3_sleep_last_user_activity)>0) w3_sleep_last_user_activity=last_touch;
    const auto &s=scale.state();
    // Never require a stabilized mass merely to wake the backlight.
    bool load=s.valid && s.online && !s.fault &&
        ((isfinite(s.instant_g) && s.instant_g>=30.0f && s.instant_g<5000.0f) ||
         (isfinite(s.weight_g) && s.weight_g>=30.0f && s.weight_g<5000.0f));
    if(load && !w3_sleep_last_weight_present) {
        w3_sleep_last_user_activity=now;
        const bool dark=!lvgl_port_backlight_is_on();
        if(dark) {
            lvgl_port_backlight(true);
            W3_LOG.printf("[W3 PERF] ecran reveille sur charge U177, stable=%s\n",
                          s.stable?"oui":"non");
        }
    }
    w3_sleep_last_weight_present=load;
    // N2: an active weighing/NFC session is activity, not screen idleness.
    // Keep the display awake while loaded; after the real unload, the normal
    // configured idle duration starts. A pending batch ACK alone does not
    // keep the screen awake (it is a background network task).
    const bool foreground_busy = load || w3_u177_auto_started ||
        nfc_session_owned || dual_pending || nfc_maintenance_scan_active ||
        nfc_dirty_selected_index >= 0;
    if (foreground_busy) {
        w3_sleep_last_user_activity=now;
        if (!lvgl_port_backlight_is_on()) lvgl_port_backlight(true);
    }
    if(!w3_sleep_enabled){
        if(!lvgl_port_backlight_is_on()) lvgl_port_backlight(true);
        return;
    }
    if(lvgl_port_backlight_is_on() &&
       (uint32_t)(now-w3_sleep_last_user_activity) >= (uint32_t)w3_sleep_minutes*60000UL) {
        lvgl_port_backlight(false);
        W3_LOG.println("[W3 SLEEP] retroeclairage OFF, reseau et pesage actifs");
    }
}
static void dest_handle_action(W3V03Action action) {
    if(action==W3V03_ACTION_SLEEP_TOGGLE || action==W3V03_ACTION_SLEEP_DURATION) {
        dest_sleep_service();
        if(action==W3V03_ACTION_SLEEP_TOGGLE) w3_sleep_enabled=!w3_sleep_enabled;
        else w3_sleep_minutes=w3_sleep_minutes==1?5:w3_sleep_minutes==5?10:w3_sleep_minutes==10?30:1;
        Preferences prefs;
        if(prefs.begin("w3screen",false)) {
            prefs.putBool("on",w3_sleep_enabled);
            prefs.putInt("mins",w3_sleep_minutes);
            prefs.end();
        }
        if(!w3_sleep_enabled) lvgl_port_backlight(true);
        w3_sleep_last_user_activity=millis();
        lvgl_port_lock(-1);
        w3v03_ui_set_sleep(w3_sleep_enabled,w3_sleep_minutes);
        lvgl_port_unlock();
        return;
    }
    if(action==W3V03_ACTION_DEST_OPEN) {
        const int spool=w3_dest_spool>0?w3_dest_spool:
                        (nfc_session_completed?nfc_session_spool_id:0);
        if(spool<=0) {
            W3_LOG.println("[W3 DEST] attendre identification avant choix destination");
            return;
        }
        dest_new_spool(spool);
        w3_dest_message="Chargement des imprimantes AMS...";
        dest_show_ui();
        lvgl_port_lock(-1);
        w3v03_ui_set_stage(W3V03_STAGE_DESTINATION);
        lvgl_port_unlock();
        if(dest_load_options(false) && w3_dest_printer_idx>=0)
            dest_load_options(true);
        dest_show_ui();
        return;
    }
    if(action==W3V03_ACTION_DEST_BACK) {
        lvgl_port_lock(-1);
        w3v03_ui_set_stage(demo_state==D_FINISHED?W3V03_STAGE_DONE:W3V03_STAGE_SCALE);
        lvgl_port_unlock();
        return;
    }
    if(w3_dest_spool<=0) return;
    if(action==W3V03_ACTION_DEST_PRINTER_NEXT) {
        if(w3_dest_printer_count<=0) return;
        w3_dest_printer_idx=(w3_dest_printer_idx+1)%w3_dest_printer_count;
        dest_load_options(true);
        dest_show_ui();return;
    }
    if(action==W3V03_ACTION_DEST_SLOT_NEXT) {
        if(w3_dest_slot_count<=0) return;
        w3_dest_slot_idx=(w3_dest_slot_idx+1)%w3_dest_slot_count;
        dest_show_ui();return;
    }
    int mode=0,pr=0,ams=0,tray=0;
    if(action==W3V03_ACTION_DEST_STOCK) mode=1;
    else if(action==W3V03_ACTION_DEST_EXTERNAL) mode=2;
    else if(action==W3V03_ACTION_DEST_AMS_APPLY) {
        if(w3_dest_printer_idx<0 || w3_dest_slot_idx<0) {
            w3_dest_message="Choisis d'abord une imprimante et un slot libre.";
            dest_show_ui();return;
        }
        mode=3;
        pr=w3_dest_printers[w3_dest_printer_idx].id;
        ams=w3_dest_slots[w3_dest_slot_idx].ams;
        tray=w3_dest_slots[w3_dest_slot_idx].tray;
    }
    if(mode==0) return;
    if(!dest_queue_add(w3_dest_spool,(uint8_t)mode,pr,ams,tray)) {
        w3_dest_confirm_state=3;
        w3_dest_message="NVS indisponible : NE PAS retirer la bobine.";
        dest_show_ui();return;
    }
    w3_dest_user_requested=true;
    w3_dest_confirm_mode=mode;
    w3_dest_confirm_state=1; // NVS oui, confirmation distante non
    w3_dest_confirm_printer=pr;w3_dest_confirm_ams=ams;w3_dest_confirm_tray=tray;
    w3_dest_confirm_label=mode==1 ? "STOCK" : (mode==2 ? "SUPPORT EXTERNE" :
        ("AMS "+String(ams+1)+" - Slot "+String(tray+1)+" / "+
         w3_dest_printers[w3_dest_printer_idx].name));
    W3_LOG.printf("[W3 P23C] choix spool=%d destination=%s (NVS OK)\n",
                  w3_dest_spool,w3_dest_confirm_label.c_str());
    w3_dest_message="Choix memorise. Confirmation Bambuddy en cours...";
    dest_show_ui();
    W3DestJob job{w3_dest_spool,pr,ams,tray,(uint8_t)mode,{0,0,0}};
    if(dest_send_job(job)) {
        w3_dest_confirm_state=2;
        w3_dest_message="Bambuddy confirme : destination enregistree.";
    } else {
        w3_dest_message="En attente de Bambuddy. Reprise automatique via NVS.";
    }
    dest_show_ui();
}


static String json_unescape(const String &src) {
    String out;
    out.reserve(src.length());

    bool escape = false;
    for (int i = 0; i < (int)src.length(); ++i) {
        char c = src[i];

        if (!escape) {
            if (c == '\\') escape = true;
            else out += c;
            continue;
        }

        escape = false;
        if (c == 'n') out += '\n';
        else if (c == 'r') out += '\r';
        else if (c == 't') out += '\t';
        else if (c == '"') out += '"';
        else if (c == '\\') out += '\\';
        else if (c == '/') out += '/';
        else if (c == 'u') {
            // Les catalogues testes utilisent des noms ASCII pour les choix HMI.
            // On consomme quand meme les 4 chiffres pour ne pas casser le parseur.
            if (i + 4 < (int)src.length()) {
                i += 4;
                out += '?';
            }
        } else {
            out += c;
        }
    }

    return out;
}

static bool json_array_bounds(
    const String &body,
    const char *key,
    int &begin,
    int &end
) {
    // Le JSON du Bridge contient aussi des compteurs nommes
    // "brands", "materials", "subtypes", "colors" et "cores"
    // dans l'objet "counts". On ne doit accepter qu'une occurrence
    // dont la valeur est directement un tableau JSON.
    String needle = String("\"") + key + "\"";
    int search_from = 0;

    while (search_from < (int)body.length()) {
        int key_pos = body.indexOf(needle, search_from);
        if (key_pos < 0) return false;

        int p = key_pos + needle.length();
        while (
            p < (int)body.length() &&
            (body[p] == ' ' || body[p] == '\t' ||
             body[p] == '\r' || body[p] == '\n')
        ) {
            p++;
        }

        if (p >= (int)body.length() || body[p] != ':') {
            search_from = key_pos + needle.length();
            continue;
        }
        p++;

        while (
            p < (int)body.length() &&
            (body[p] == ' ' || body[p] == '\t' ||
             body[p] == '\r' || body[p] == '\n')
        ) {
            p++;
        }

        if (p >= (int)body.length() || body[p] != '[') {
            // Exemple: "materials":23 dans "counts".
            // Ce n'est pas le tableau demande.
            search_from = key_pos + needle.length();
            continue;
        }

        int depth = 0;
        bool in_string = false;
        bool escape = false;

        for (int i = p; i < (int)body.length(); ++i) {
            // P12 : laisser IDLE0 tourner lors du parcours des gros catalogues.
            if (((i - p) & 2047) == 0) vTaskDelay(pdMS_TO_TICKS(1));
            char c = body[i];

            if (in_string) {
                if (escape) {
                    escape = false;
                    continue;
                }
                if (c == '\\') {
                    escape = true;
                    continue;
                }
                if (c == '\"') in_string = false;
                continue;
            }

            if (c == '\"') {
                in_string = true;
                continue;
            }

            if (c == '[') depth++;
            else if (c == ']') {
                depth--;
                if (depth == 0) {
                    begin = p + 1;
                    end = i;
                    return true;
                }
            }
        }

        return false;
    }

    return false;
}

static bool json_object_string(
    const String &obj,
    const char *key,
    String &value
) {
    String needle = String("\"") + key + "\"";
    int p = obj.indexOf(needle);
    if (p < 0) return false;

    p = obj.indexOf(':', p + needle.length());
    if (p < 0) return false;
    p++;

    while (p < (int)obj.length() && (obj[p] == ' ' || obj[p] == '\t')) p++;
    if (p >= (int)obj.length() || obj[p] != '"') return false;
    p++;

    String raw;
    bool escape = false;
    for (; p < (int)obj.length(); ++p) {
        char c = obj[p];
        if (escape) {
            raw += '\\';
            raw += c;
            escape = false;
            continue;
        }
        if (c == '\\') {
            escape = true;
            continue;
        }
        if (c == '"') {
            value = json_unescape(raw);
            return true;
        }
        raw += c;
    }

    return false;
}

static int json_object_int(
    const String &obj,
    const char *key,
    int fallback = 0
) {
    String needle = String("\"") + key + "\"";
    int p = obj.indexOf(needle);
    if (p < 0) return fallback;

    p = obj.indexOf(':', p + needle.length());
    if (p < 0) return fallback;
    p++;

    while (p < (int)obj.length() && (obj[p] == ' ' || obj[p] == '\t')) p++;

    bool negative = false;
    if (p < (int)obj.length() && obj[p] == '-') {
        negative = true;
        p++;
    }

    int value = 0;
    bool found = false;
    while (p < (int)obj.length() && obj[p] >= '0' && obj[p] <= '9') {
        found = true;
        value = value * 10 + (obj[p] - '0');
        p++;
    }

    if (!found) return fallback;
    return negative ? -value : value;
}

static int parse_string_array(
    const String &body,
    const char *key,
    String *out,
    int max_count
) {
    int begin = 0;
    int end = 0;
    if (!json_array_bounds(body, key, begin, end)) return 0;

    int count = 0;
    int p = begin;

    while (p < end && count < max_count) {
        if ((count & 7) == 0) vTaskDelay(pdMS_TO_TICKS(1));
        while (p < end && body[p] != '"') p++;
        if (p >= end) break;
        p++;

        String raw;
        bool escape = false;
        bool closed = false;

        for (; p < end; ++p) {
            char c = body[p];
            if (escape) {
                raw += '\\';
                raw += c;
                escape = false;
                continue;
            }
            if (c == '\\') {
                escape = true;
                continue;
            }
            if (c == '"') {
                closed = true;
                p++;
                break;
            }
            raw += c;
        }

        if (!closed) break;
        out[count++] = json_unescape(raw);
    }

    return count;
}

static bool json_object_bool(
    const String &obj,
    const char *key,
    bool fallback = false
) {
    String needle = String("\"") + key + "\"";
    int p = obj.indexOf(needle);
    if (p < 0) return fallback;
    p = obj.indexOf(':', p + needle.length());
    if (p < 0) return fallback;
    p++;
    while (p < (int)obj.length() && (obj[p] == ' ' || obj[p] == '\t')) p++;
    if (obj.substring(p, p + 4) == "true") return true;
    if (obj.substring(p, p + 5) == "false") return false;
    return fallback;
}

static bool next_object_in_array(
    const String &body,
    int array_end,
    int &cursor,
    String &object
) {
    while (cursor < array_end && body[cursor] != '{') cursor++;
    if (cursor >= array_end) return false;

    int start = cursor;
    int depth = 0;
    bool in_string = false;
    bool escape = false;

    for (; cursor < array_end; ++cursor) {
        if (((cursor - start) & 2047) == 0) vTaskDelay(pdMS_TO_TICKS(1));
        char c = body[cursor];

        if (in_string) {
            if (escape) {
                escape = false;
                continue;
            }
            if (c == '\\') {
                escape = true;
                continue;
            }
            if (c == '"') in_string = false;
            continue;
        }

        if (c == '"') {
            in_string = true;
            continue;
        }

        if (c == '{') depth++;
        else if (c == '}') {
            depth--;
            if (depth == 0) {
                object = body.substring(start, cursor + 1);
                cursor++;
                return true;
            }
        }
    }

    return false;
}

static int parse_color_array_into(
    const String &body,
    const char *key,
    ProductColorOption *target,
    int capacity
) {
    int begin = 0;
    int end = 0;
    if (!json_array_bounds(body, key, begin, end)) return 0;

    int count = 0;
    int cursor = begin;
    String obj;

    while (
        count < capacity &&
        next_object_in_array(body, end, cursor, obj)
    ) {
        String name;
        if (!json_object_string(obj, "color_name", name) || !name.length()) continue;

        String hex;
        json_object_string(obj, "hex_color", hex);

        target[count].name = name;
        target[count].hex = hex;
        count++;
        if ((count & 7) == 0) vTaskDelay(pdMS_TO_TICKS(1));
    }

    return count;
}

static int parse_color_array(const String &body) {
    return parse_color_array_into(
        body,
        "colors",
        product_colors,
        PRODUCT_MAX_COLORS
    );
}

static bool product_core_is_favorite_id(int id) {
    if (id <= 0) return false;

    for (int i = 0; i < product_favorite_core_count; ++i) {
        if (product_favorite_core_ids[i] == id) return true;
    }

    return false;
}


static void product_core_favorites_load() {
    if (product_core_favorites_loaded) return;

    product_core_favorites_loaded = true;
    product_favorite_core_count = 0;

    Preferences prefs;

    if (!prefs.begin("w3corefav", false)) {
        W3_LOG.println(
            "[W3 HMI] NVS favoris bobines indisponible"
        );
        return;
    }

    const String csv =
        prefs.getString("ids", "");

    prefs.end();

    int cursor = 0;

    while (
        cursor < (int)csv.length() &&
        product_favorite_core_count < PRODUCT_MAX_CORES
    ) {
        int comma = csv.indexOf(',', cursor);

        if (comma < 0)
            comma = csv.length();

        String token =
            csv.substring(cursor, comma);

        token.trim();

        const int id = token.toInt();

        if (
            id > 0 &&
            !product_core_is_favorite_id(id)
        ) {
            product_favorite_core_ids[
                product_favorite_core_count++
            ] = id;
        }

        cursor = comma + 1;
    }

    W3_LOG.printf(
        "[W3 HMI] Favoris bobines NVS=%d\n",
        product_favorite_core_count
    );
}


static bool product_core_favorites_save() {
    Preferences prefs;

    if (!prefs.begin("w3corefav", false))
        return false;

    if (product_favorite_core_count <= 0) {
        prefs.remove("ids");
        prefs.end();
        return true;
    }

    String csv;
    csv.reserve(
        product_favorite_core_count * 5
    );

    for (
        int i = 0;
        i < product_favorite_core_count;
        ++i
    ) {
        if (i) csv += ',';
        csv += String(
            product_favorite_core_ids[i]
        );
    }

    prefs.putString("ids", csv);
    prefs.end();

    return true;
}


static bool product_core_toggle_favorite_id(int id) {
    if (id <= 0) return false;

    product_core_favorites_load();

    for (
        int i = 0;
        i < product_favorite_core_count;
        ++i
    ) {
        if (product_favorite_core_ids[i] != id)
            continue;

        for (
            int j = i;
            j < product_favorite_core_count - 1;
            ++j
        ) {
            product_favorite_core_ids[j] =
                product_favorite_core_ids[j + 1];
        }

        --product_favorite_core_count;

        W3_LOG.printf(
            "[W3 HMI] Bobine favorite OFF id=%d\n",
            id
        );

        return product_core_favorites_save();
    }

    if (
        product_favorite_core_count >=
        PRODUCT_MAX_CORES
    ) {
        return false;
    }

    product_favorite_core_ids[
        product_favorite_core_count++
    ] = id;

    W3_LOG.printf(
        "[W3 HMI] Bobine favorite ON id=%d\n",
        id
    );

    return product_core_favorites_save();
}


static void product_rebuild_core_order() {
    product_core_count = 0;

    product_core_favorites_load();

    // Favoris en premier.
    for (
        int i = 0;
        i < product_all_core_count &&
        product_core_count < PRODUCT_MAX_CORES;
        ++i
    ) {
        if (
            product_core_is_favorite_id(
                product_all_cores[i].id
            )
        ) {
            product_cores[
                product_core_count++
            ] = product_all_cores[i];
        }
    }

    // Puis tout le reste du catalogue.
    for (
        int i = 0;
        i < product_all_core_count &&
        product_core_count < PRODUCT_MAX_CORES;
        ++i
    ) {
        if (
            !product_core_is_favorite_id(
                product_all_cores[i].id
            )
        ) {
            product_cores[
                product_core_count++
            ] = product_all_cores[i];
        }
    }
}


static int parse_core_array(const String &body) {
    int begin = 0;
    int end = 0;

    if (
        !json_array_bounds(
            body,
            "cores",
            begin,
            end
        )
    ) {
        product_all_core_count = 0;
        product_core_count = 0;
        return 0;
    }

    product_all_core_count = 0;

    int cursor = begin;
    String obj;

    while (
        product_all_core_count <
            PRODUCT_MAX_CORES &&
        next_object_in_array(
            body,
            end,
            cursor,
            obj
        )
    ) {
        String name;

        if (
            !json_object_string(
                obj,
                "name",
                name
            ) ||
            !name.length()
        ) {
            continue;
        }

        ProductCoreOption &core =
            product_all_cores[
                product_all_core_count
            ];

        core.id =
            json_object_int(
                obj,
                "id",
                0
            );

        core.name = name;

        core.weight_g =
            json_object_int(
                obj,
                "weight",
                0
            );

        ++product_all_core_count;
        if ((product_all_core_count & 7) == 0) vTaskDelay(pdMS_TO_TICKS(1));
    }

    // Important :
    // aucune relation entre marque filament
    // et marque de bobine physique.
    product_rebuild_core_order();

    return product_core_count;
}


static String url_encode(const String &value) {
    static const char HEX_DIGITS[] = "0123456789ABCDEF";
    String out;
    out.reserve(value.length() * 3);

    for (int i = 0; i < (int)value.length(); ++i) {
        unsigned char c = (unsigned char)value[i];
        if (
            (c >= 'a' && c <= 'z') ||
            (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') ||
            c == '-' || c == '_' || c == '.' || c == '~'
        ) {
            out += (char)c;
        } else {
            out += '%';
            out += HEX_DIGITS[(c >> 4) & 0x0F];
            out += HEX_DIGITS[c & 0x0F];
        }
    }

    return out;
}

// P13: la tache reseau est proprietaire d'un snapshot jusqu'a completion.
// Aucun acces LVGL, NVS, PN532, balance ou etat de l'UI dans cette tache.
enum W3P13LoadContext : uint8_t {
    W3_P13_INITIAL, W3_P13_FILTER, W3_P13_FAVORITE,
    W3_P13_RECYCLE, W3_P13_EXTERNAL
};
struct W3P13Catalog {
    String brands[PRODUCT_MAX_BRANDS]; int brands_count=0;
    String materials[PRODUCT_MAX_MATERIALS]; int materials_count=0;
    String subtypes[PRODUCT_MAX_SUBTYPES]; int subtypes_count=0;
    ProductColorOption colors[PRODUCT_MAX_COLORS]; int colors_count=0;
    int color_total=0, color_offset=0;
    ProductCoreOption cores[PRODUCT_MAX_CORES]; int cores_count=0;
    String favorite_brands[PRODUCT_MAX_BRANDS]; int favorite_brands_count=0;
    String favorite_materials[PRODUCT_MAX_MATERIALS]; int favorite_materials_count=0;
    String favorite_subtypes[PRODUCT_MAX_SUBTYPES]; int favorite_subtypes_count=0;
    ProductColorOption favorite_colors[PRODUCT_MAX_COLORS]; int favorite_colors_count=0;
    int favorites_count=0;
    bool selected_is_favorite=false;
};
static W3P13Catalog* w3_p13_catalog=nullptr;  // PSRAM, reutilise entre requetes
// FIX-D: a validated INITIAL snapshot can be parked in PSRAM without copying
// Arduino String allocations. Reset swaps the already parsed full catalogue
// back into the UI: no 135 KiB HTTPS download, no JSON parse, no worker task.
// The parked object is fully destroyed on HOME to return internal String RAM.
static W3P13Catalog* w3_p21_initial_facets=nullptr;
static bool w3_p21_initial_facets_parked=false;
static bool w3_p21_initial_facets_in_ui=false;
// P17 : cache local de la reponse INITIALE validee, jamais de payload NFC.
// Volatil PSRAM seulement : aucune modification NVS, aucun stock fictif.
static char* w3_p17_full_catalog_json=nullptr;
static size_t w3_p17_full_catalog_len=0;
static bool w3_p17_used_catalog_cache=false;

static bool w3_p17_copy_initial_cache(String& body) {
    if (!w3_p17_full_catalog_json || !w3_p17_full_catalog_len) return false;
    body = String(w3_p17_full_catalog_json);
    return body.length()==w3_p17_full_catalog_len;
}

static void w3_p17_store_initial_cache(const String& body) {
    if (!body.length() || body.length()>307200U) return;
    void* fresh=heap_caps_malloc(body.length()+1, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!fresh) {
        W3_LOG.println("[W3 P17] cache initial : PSRAM insuffisante");
        return;
    }
    memcpy(fresh,body.c_str(),body.length()+1);
    if (w3_p17_full_catalog_json) heap_caps_free(w3_p17_full_catalog_json);
    w3_p17_full_catalog_json=(char*)fresh;
    w3_p17_full_catalog_len=body.length();
    W3_LOG.printf("[W3 P17] cache initial PSRAM=%u octets\n",
        (unsigned)w3_p17_full_catalog_len);
}

// Apres std::swap, le snapshot garde d'anciens String de l'UI.
// Les liberer IMMEDIATEMENT au lieu de les laisser fragmenter le tas
// lors des GET HTTPS suivants. A appeler seulement apres fin du worker.
static void w3_p17_clear_stale_snapshot() {
    if (!w3_p13_catalog) return;
    const size_t before=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    w3_p13_catalog->~W3P13Catalog();
    new (w3_p13_catalog) W3P13Catalog();
    const size_t after=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    W3_LOG.printf("[W3 P17] snapshot nettoye int_free=%u -> %u largest=%u\n",
        (unsigned)before,(unsigned)after,
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}
static std::atomic<bool> w3_p13_done{false};
static bool w3_p13_running=false;
static bool w3_p13_queued=false;
static bool w3_p13_fetch_ok=false;
static int w3_p13_http_code=0;
static uint32_t w3_p13_fetch_ms=0;
static uint32_t w3_p13_started_ms=0;
static uint32_t w3_p13_last_stop_log_ms=0;
static uint32_t w3_p14_last_done_ms=0;
// P15: un echec de filtre ne doit plus supprimer les valeurs deja recues.
// La validation de la derniere requete est obligatoire AVANT creation.
static bool w3_p15_latest_filter_valid=false;
static bool w3_p15_retry_pending=false;
static uint32_t w3_p15_retry_at_ms=0;
static uint8_t w3_p15_retry_attempts=0;
static constexpr uint8_t W3_P15_MAX_AUTO_RETRIES=2;
static uint32_t w3_p13_generation=0, w3_p13_running_generation=0;
static W3P13LoadContext w3_p13_queued_context=W3_P13_INITIAL;
static W3P13LoadContext w3_p13_running_context=W3_P13_INITIAL;
static bool w3_p13_queued_reset_core=false, w3_p13_running_reset_core=false;
static String w3_p13_queued_url, w3_p13_worker_url, w3_p13_worker_token;
static ProductSelectorKind w3_p13_favorite_kind=PRODUCT_SELECTOR_NONE;
static void w3_p13_queue(W3P13LoadContext context,bool reset_core,bool automatic_retry=false);
static void w3_p13_service();

// P13: recepteur HTTP decoupant le corps en blocs, laissant tourner IDLE1.
// HTTPClient::writeToStream gere aussi Transfer-Encoding: chunked.
class W3P13BodySink : public Stream {
public:
    explicit W3P13BodySink(String& out):body_(out) {}
    size_t write(uint8_t byte) override { return write(&byte,1); }
    size_t write(const uint8_t* data,size_t size) override {
        if (failed_ || !data || body_.length()+size>307200U ||
            (uint32_t)(millis()-started_ms_)>15000UL) {
            failed_=true; return 0;
        }
        if (!body_.concat((const char*)data,(unsigned int)size)) {
            failed_=true; return 0;
        }
        vTaskDelay(pdMS_TO_TICKS(1));
        return size;
    }
    int available() override { return 0; }
    int read() override { return -1; }
    int peek() override { return -1; }
    void flush() override {}
    bool failed() const { return failed_; }
private:
    String& body_;
    bool failed_=false;
    const uint32_t started_ms_=millis();
};

// P19: garder la meme connexion TLS sur les filtres d'un formulaire.
// W3SerialHTTPClient prend le mutex dans son CONSTRUCTEUR : ne jamais
// conserver un W3SerialHTTPClient statique, cela verrouillerait le reseau.
// Ici HTTPClient est brut; chaque acces est protege EXPLICITEMENT par le
// mutex HTTP commun, relache APRES la reponse. Certificat toujours verifie.
static NetworkClientSecure w3_p19_catalog_tls;
static HTTPClient w3_p19_catalog_http;
static bool w3_p19_catalog_configured=false;
static bool w3_p19_catalog_live=false;
static std::atomic<bool> w3_p19_catalog_busy{false};
static uint32_t w3_p19_last_use_ms=0;
// P22: the TLS session can outlive the product form only for the SAME
// authenticated HTTPS Bridge origin, never across a configuration change.
static String w3_p22_tls_origin;


// L'appelant possede deja le mutex du client HTTP, ou est hors du worker.
// On n'utilise aucun HTTP de secours non securise et on ne touche pas a NVS.
static void w3_p19_catalog_close_locked(const char* cause) {
    if (!w3_p19_catalog_configured && !w3_p19_catalog_live) return;
    w3_p19_catalog_http.setReuse(false);
    w3_p19_catalog_http.end();
    w3_p19_catalog_tls.stop();
    w3_p19_catalog_configured=false;
    w3_p19_catalog_live=false;
    w3_p22_tls_origin=String();
    W3_LOG.printf("[W3 P19] TLS catalogue ferme cause=%s int_free=%u largest=%u\n",
        cause,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

static void w3_p19_catalog_close_if_idle(const char* why) {
    if (w3_p19_catalog_busy.load(std::memory_order_acquire) ||
        !w3_p19_catalog_configured) return;
    if (!w3_http_serial_acquire()) return;
    // Le worker peut entrer pendant l'attente du mutex.
    if (!w3_p19_catalog_busy.load(std::memory_order_acquire))
        w3_p19_catalog_close_locked(why);
    w3_http_serial_release();
}

// The NFC maintenance object is declared later in this translation unit.
// Query it through an accessor rather than using it before its definition.
static bool w3_p22_nfc_maintenance_active();
static bool w3_p24_nfc_maintenance_readonly();

// P22: at HOME, preserve the already CA-verified, authenticated socket
// ONLY while no real NFC/stock/calibration work is underway. This is a
// read-only continuity channel, not a replacement for the background worker.
// In particular, do not initiate a new TLS handshake in low memory.
static bool w3_p22_home_keepalive_allowed(bool ignore_busy=false) {
    if (demo_state!=D_HOME) return false;
    // demo_state may stay D_HOME while the operator opens another screen.
    // Retain the heavy socket ONLY while the actual LVGL HOME is visible.
    if (!lvgl_port_lock(-1)) return false;
    const bool home_visible=w3v03_ui_is_home_unobstructed();
    lvgl_port_unlock();
    if (!home_visible) return false;
    // Do not postpone durable stock assignments while keeping a read-only
    // socket alive. Lazy NVS load executes only on first use, on app_task.
    dest_queue_load();
    for (const auto& job:w3_dest_queue)
        if (job.spool_id>0) return false;
    return wifi_ok &&
        WiFi.status()==WL_CONNECTED &&
        w3_p19_catalog_configured && w3_p19_catalog_live &&
        (ignore_busy || !w3_p19_catalog_busy.load(std::memory_order_acquire)) &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        w3_bridge_configured() &&
        w3_bridge_base_url().startsWith("https://") &&
        w3_p22_tls_origin==w3_bridge_base_url() &&
        !nfc_session_owned && !nfc_bridge_session_active && !dual_pending &&
        !w3_p22_nfc_maintenance_active() && !nfc_maintenance_scan_active &&
        !w3_u177_auto_started && !w3_m5_u177_cal_busy() &&
        !recycle_create.product_mode && !external_create.active &&
        weight_ack_queue.pending()==0;
}

// FIX-G: a read-only navigation through Health / Tools / NFC maintenance
// must NOT destroy the sole CA-authenticated HTTPS socket when the internal
// heap is too fragmented to negotiate another connection. NFC Sync has its
// own allowlisted foreground requests below. No new TLS session is created.
static bool w3_p24_foreground_keepalive_allowed() {
    if (demo_state!=D_HOME || !wifi_ok || WiFi.status()!=WL_CONNECTED ||
        !w3_bridge_configured() || !w3_bridge_base_url().startsWith("https://") ||
        !w3_p19_catalog_configured || !w3_p19_catalog_live ||
        w3_p22_tls_origin!=w3_bridge_base_url() ||
        w3_p13_running || w3_p13_queued ||
        w3_p13_done.load(std::memory_order_acquire) ||
        nfc_session_owned || nfc_bridge_session_active || dual_pending ||
        w3_u177_auto_started || w3_m5_u177_cal_busy() ||
        wifi_setup_screen_active ||
        recycle_create.product_mode || external_create.active ||
        weight_ack_queue.pending()!=0)
        return false;
    // No TLS retention while a destructive maintenance operation is in flight.
    if (w3_p22_nfc_maintenance_active() &&
        !w3_p24_nfc_maintenance_readonly()) return false;
    dest_queue_load();
    for (const auto& job:w3_dest_queue)
        if (job.spool_id>0) return false;
    // FIX-I: opening the passive Balance page must not close the ONLY
    // already-authenticated HTTPS socket. The shared BG worker still stops
    // outside unobstructed HOME; no TLS work is started from Balance.
    // The exception is deliberately limited to the passive SCALE stage,
    // never tare/calibration/zero modal work or a live NFC transaction.
    bool passive_scale=false;
    if (manual_scale_screen && !manual_health_screen &&
        !live_session_screen && !tare_overlay_active &&
        !zero_touch_active && !zero_touch_processing &&
        !cal_wait_active && !w3_m5_u177_cal_busy()) {
        if (lvgl_port_lock(-1)) {
            passive_scale=w3v03_ui_is_scale_unobstructed();
            lvgl_port_unlock();
        }
    }
    // Retention allows only the existing HEALTH read on this UI; it does
    // not authorize NFC writes, a new TLS handshake or any BG worker lane.
    return manual_health_screen || nfc_dirty_screen ||
        w3_p24_nfc_maintenance_readonly() || nfc_dirty_wait_pair_removal ||
        passive_scale;
}

// P20: reuse a live CA-verified TLS connection for GET /api/health ONLY.
// No redirect and no HTTP downgrade. All access to this HTTPClient/SSL object
// is serialized by the same recursive HTTP mutex as the catalogue worker.
static bool w3_p20_health_reuse_ready() {
    return w3_p19_catalog_live && w3_p19_catalog_configured &&
        (demo_state==D_WAIT_CONFIRM || w3_p22_home_keepalive_allowed() ||
         w3_p24_foreground_keepalive_allowed() ||
         w3_p34_home_unload_tls_hold()) &&
        WiFi.status()==WL_CONNECTED &&
        w3_p22_tls_origin==w3_bridge_base_url() &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        !w3_p19_catalog_busy.load(std::memory_order_acquire) &&
        w3_bridge_configured() &&
        w3_bridge_base_url().startsWith("https://");
}
static int w3_p20_health_reuse_get() {
    if (!w3_p20_health_reuse_ready()) return -1;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    if (!w3_http_serial_acquire()) {
        w3_p19_catalog_busy.store(false,std::memory_order_release);
        return -1;
    }
    int code=-1;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    HTTPClient& http=w3_p19_catalog_http;
    const String url=w3_bridge_url("/api/health");
    // Never call begin() on a dead socket: that could cause another TLS
    // handshake with only ~7 KiB of contiguous internal RAM available.
    if (tls.connected() && url.startsWith(w3_bridge_base_url()+"/")) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(1200);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,url)) {
            const String token=w3_bridge_auth_token_snapshot();
            if (token.length()) http.addHeader("Authorization",String("Bearer ")+token);
            code=http.GET();
            // Consume the small read-only JSON response so HTTP keep-alive
            // does not leave unread bytes before the next catalogue GET.
            if (code==200) {
                const int length=http.getSize();
                if (length>=0 && length<=4096) {
                    const String body=http.getString();
                    if (body.length()!=(size_t)length) code=-1;
                } else code=-1;
            }
            http.end();
        }
    }
    if (code!=200 || !tls.connected()) {
        w3_p19_catalog_close_locked("health-echec");
    } else {
        w3_p19_catalog_live=true;
        w3_p19_last_use_ms=millis();
    }
    W3_LOG.printf("[W3 P20] health reuse=1 code=%d int_free=%u largest=%u\n",
        code,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w3_http_serial_release();
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    return code;
}

// P27: use the *already verified* TLS socket for facet favorite updates.
// Never open a new socket from this path if the shared socket is in trouble.
// Returns true when handled, including fail-closed rejections; false if there
// was no reusable socket (caller may use ordinary HTTP only with ample RAM).
static bool w3_p27_favorite_tls_post(const String& payload,int& code,String& response) {
    code=-1;
    response=String();
    if (!w3_p19_catalog_live || !w3_p19_catalog_configured) return false;
    if (!wifi_ok || !bridge_ok || demo_state!=D_WAIT_CONFIRM ||
        WiFi.status()!=WL_CONNECTED || !w3_bridge_configured() ||
        !w3_bridge_base_url().startsWith("https://") ||
        w3_p22_tls_origin!=w3_bridge_base_url() ||
        w3_p13_running || w3_p13_queued ||
        w3_p13_done.load(std::memory_order_acquire)) return true;
    if (!w3_http_serial_acquire()) return true;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    if (tls.connected()) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(2600);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,W3_BRIDGE_PRODUCT_FACET_FAVORITE_TOGGLE_URL)) {
            const String bearer=w3_bridge_auth_token_snapshot();
            if (bearer.length()) http.addHeader("Authorization",String("Bearer ")+bearer);
            http.addHeader("Content-Type","application/json");
            http.addHeader("Accept","application/json");
            code=http.POST((uint8_t*)payload.c_str(),payload.length());
            if (code==200) {
                const int n=http.getSize();
                if (n<0 || n>4096) code=-1;
                else {
                    response=http.getString();
                    if (response.length()!=(size_t)n) code=-1;
                }
            }
            http.end();
        }
    }
    if (code!=200 || !tls.connected())
        w3_p19_catalog_close_locked("p27-favori-echec");
    else w3_p19_last_use_ms=millis();
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    w3_http_serial_release();
    return true;
}

// P28: Single-purpose read-only spool identification via the live verified
// session that served the catalog. No new handshake, origin, redirect, token
// or mutation permissions are introduced here. One POST per stable pair;
// caller's existing response guards remain authoritative.
// Return false ONLY if there was no live catalogue TLS session at entry.
// Return true on every attempted/guard-rejected shared path so that the caller
// cannot silently open a second TLS socket in a fragmented heap.
static bool w3_p28_weigh_tls_post(const String& payload,int& code,String& body) {
    code=-1;
    body=String();
    const String base=w3_bridge_base_url();
    if (!base.startsWith("https://") ||
        !w3_p19_catalog_live || !w3_p19_catalog_configured) return false;
    if (!wifi_ok || !bridge_ok || WiFi.status()!=WL_CONNECTED ||
        w3_p22_tls_origin!=base ||
        w3_p13_running || w3_p13_queued ||
        w3_p13_done.load(std::memory_order_acquire) ||
        w3_p19_catalog_busy.load(std::memory_order_acquire) ||
        w3_bg_active() || !w3_bridge_auth_configured()) {
        W3_LOG.println("[W3 P28] identify refusee: contexte TLS non libre");
        return true;
    }
    if (!w3_http_serial_acquire()) return true;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    const String url=base+"/api/spool/process-weigh";
    bool body_valid=false;
    if (w3_p19_catalog_live && w3_p19_catalog_configured &&
        w3_p22_tls_origin==base && tls.connected()) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(5000);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,url)) {
            const String token=w3_bridge_auth_token_snapshot();
            if (token.length()) {
                http.addHeader("Authorization",String("Bearer ")+token);
                http.addHeader("Content-Type","application/json");
                http.addHeader("Accept","application/json");
                code=http.POST((uint8_t*)payload.c_str(),payload.length());
                if (code>=200 && code<300) {
                    const int len=http.getSize();
                    // Fail closed on unbounded/chunked or oversized responses.
                    if (len>=0 && len<=4096) {
                        body=http.getString();
                        body_valid=body.length()==(size_t)len;
                    }
                    if (!body_valid) code=-1;
                }
            }
            http.end();
        }
    }
    if (!body_valid || !tls.connected()) {
        w3_p19_catalog_close_locked("p28-identify-echec");
    } else {
        w3_p19_last_use_ms=millis();
    }
    W3_LOG.printf("[W3 P28] identify HTTPS reuse=1 http=%d free=%u largest=%u\n",
        code,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    w3_http_serial_release();
    return true;
}

// P31: read-only NFC preflight for an unknown spool, using exactly the
// same authenticated TLS session as process-weigh. No new handshake, no
// redirection and no automatic fallback if this shared path was attempted.
// true = handled (including fail-closed refusal); false = no shared session.
static bool w3_p31_probe_tls_post(const String& payload,int& code,String& body) {
    code=-1;
    body=String();
    const String base=w3_bridge_base_url();
    // This transport extension is only for the physically confirmed
    // automatic weigh route. Preserve the legacy path for manual/external
    // probe flows, rather than trapping them in an auto-only guard.
    if (demo_state!=D_HOME || !w3_u177_auto_started) return false;
    if (!base.startsWith("https://") ||
        !w3_p19_catalog_live || !w3_p19_catalog_configured) return false;
    if (!wifi_ok || !bridge_ok || WiFi.status()!=WL_CONNECTED ||
        w3_p22_tls_origin!=base ||
        w3_p13_running || w3_p13_queued ||
        w3_p13_done.load(std::memory_order_acquire) ||
        w3_p19_catalog_busy.load(std::memory_order_acquire) ||
        w3_bg_active() ||
        nfc_session_owned || dual_pending ||
        !w3_bridge_auth_configured()) {
        W3_LOG.println("[W3 P31] NFC probe refusee: contexte TLS non libre");
        return true;
    }
    if (!w3_http_serial_acquire()) return true;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    const String url=base+"/api/station/nfc/probe";
    bool valid=false;
    if (w3_p19_catalog_live && w3_p19_catalog_configured &&
        w3_p22_tls_origin==base && tls.connected()) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(5000);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,url)) {
            const String token=w3_bridge_auth_token_snapshot();
            if (token.length()) {
                http.addHeader("Authorization",String("Bearer ")+token);
                http.addHeader("Content-Type","application/json");
                http.addHeader("Accept","application/json");
                code=http.POST((uint8_t*)payload.c_str(),payload.length());
                if (code==200) {
                    const int length=http.getSize();
                    if (length>=0 && length<=8192) {
                        body=http.getString();
                        valid=body.length()==(size_t)length;
                    }
                    if (!valid) code=-1;
                }
            }
            http.end();
        }
    }
    if (!valid || !tls.connected())
        w3_p19_catalog_close_locked("p31-nfc-probe-echec");
    else w3_p19_last_use_ms=millis();
    W3_LOG.printf("[W3 P31] NFC probe reuse=1 http=%d largest=%u\n",
        code,(unsigned)heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    w3_http_serial_release();
    return true;
}

// P23: callback executes on the existing BG worker (core 1), using only
// the immutable queued request and the catalogue TLS objects. The app_task
// performs all NFC/stock/UI state checks BEFORE submitting the job.
// The callback must never call w3_p22_home_keepalive_allowed(): it can read
// NVS via dest_queue_load() and is intentionally app_task-only.
static bool w3_p23_shared_bg_request(W3BgKind kind,const char* url,
    const char* token,const char* payload,const char* push_token,
    W3BgResult* result) {
    if (!result) return false;
    result->code=-1;
    if (kind>W3_BG_DUAL || !url || !token || !payload || !push_token)
        return true;
    // The serial mutex serializes P20, P13 and the P23 BG worker.
    if (!w3_http_serial_acquire()) return true;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    int code=-1;
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    // No LVGL, NVS or scale access on core 1. A screen transition or origin
    // change after submission invalidates the job; never create a new socket.
    const String base=w3_bridge_base_url();
    const String request_url(url);
    const bool valid_origin=base.startsWith("https://") &&
        request_url.startsWith(base+"/") &&
        w3_p22_tls_origin==base;
    // Bind each message type to its exact, known Bridge endpoint; the
    // shared transport cannot turn a read-only background GET into a POST.
    const char* route=nullptr;
    switch (kind) {
        case W3_BG_HEALTH: route="/api/health"; break;
        case W3_BG_LIVE: route="/api/station/scale/live"; break;
        case W3_BG_SYNC: route="/api/offline-weight/sync-status"; break;
        case W3_BG_DIRTY: route="/api/station/nfc/weight-dirty"; break;
        case W3_BG_DUAL: route="/api/nfc/dual/status"; break;
        default: break;
    }
    const bool valid_route=route && request_url==base+route;
    const bool idle_home=(demo_state==D_HOME) && wifi_ok &&
        !manual_health_screen && !manual_scale_screen &&
        !nfc_dirty_screen && !w3_p22_nfc_maintenance_active() &&
        WiFi.status()==WL_CONNECTED && !nfc_session_owned &&
        !nfc_bridge_session_active && !dual_pending &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        !w3_u177_auto_started && !w3_m5_u177_cal_busy() &&
        !w3_p22_nfc_maintenance_active() && !nfc_maintenance_scan_active &&
        nfc_dirty_selected_index<0 && !existing_spool_waiting_pending &&
        !recycle_create.product_mode && !external_create.active;
    // The client must ALREADY be live: http.begin() is never attempted on
    // an unconnected socket, which would silently renegotiate mbedTLS.
    if (idle_home && valid_origin && valid_route && w3_p19_catalog_live &&
        w3_p19_catalog_configured && tls.connected() &&
        String(token)==w3_bridge_auth_token_snapshot()) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(1800);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,request_url)) {
            if (token[0]) http.addHeader("Authorization",String("Bearer ")+token);
            if (kind==W3_BG_LIVE) {
                http.addHeader("Content-Type","application/json");
                if (push_token[0])
                    http.addHeader("X-W3-Scale-Token",push_token);
                code=http.POST((uint8_t*)payload,strlen(payload));
            } else {
                code=http.GET();
            }
            if (code==200) {
                // Bounded, fully consumed body is mandatory for Keep-Alive.
                const int length=http.getSize();
                if (length<0 || length >= (int)sizeof(result->body)) code=-413;
                else {
                    const String body=http.getString();
                    if (body.length()!=(size_t)length) code=-1;
                    else if (length>0)
                        memcpy(result->body,body.c_str(),body.length()+1);
                }
            }
            http.end();
        }
        if (code!=200 || !tls.connected())
            w3_p19_catalog_close_locked("p23-erreur");
        else w3_p19_last_use_ms=millis();
    }
    result->code=code;
    w3_http_serial_release();
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    return true;
}

// FIX-G: foreground NFC Sync uses the already-verified Bridge socket ONLY.
// Two existing authoritative POST routes are allowed solely for an item
// selected on NFC Sync; no automatic write, replay, fallback or handshake is
// introduced. Existing UID/revision/read-back checks remain in the caller.
static bool w3_p24_nfc_station_request(const char* route,const String& payload,
    String& response,bool get,uint32_t timeout_ms,int& code) {
    if (!route) return false;
    const bool list=(get && strcmp(route,"/api/station/nfc/weight-dirty")==0);
    // FIX-H: the read-only NFC assignment selector needs two authenticated
    // GETs. On a live catalogue TLS session, do not negotiate a second TLS.
    const bool assignment_list=(get && strcmp(route,"/api/station/spools")==0);
    const bool assignment_prepared=(get && strcmp(route,"/api/station/spools/prepared")==0);
    const bool assignment_get=assignment_list || assignment_prepared;
    const bool assignment_context=assignment_get && demo_state==D_HOME &&
        manual_health_screen && !nfc_dirty_screen && !live_session_screen;
    const bool pair_job=(!get && strcmp(route,"/api/station/nfc/weight-job")==0);
    const bool pair_ack=(!get && strcmp(route,"/api/station/nfc/weight-result")==0);
    // A maintenance ownership preflight is read-only even though its Bridge
    // endpoint uses HTTP POST. Erasure/release POSTs are never shared.
    const bool ownership_check=(!get && strcmp(route,"/api/tags/release-check")==0);
    if (!list && !pair_job && !pair_ack && !ownership_check && !assignment_get) return false;
    // Never intercept unrelated automatic weight/stock NFC transactions.
    if (!nfc_dirty_screen && !(ownership_check && w3_p24_nfc_maintenance_readonly()) &&
        !assignment_context) return false;
    if (!w3_p19_catalog_live || !w3_p19_catalog_configured) return false;
    code=-1;
    response=String();
    // When a socket exists but the context is no longer authorized, fail
    // closed instead of making a new TLS connection in a low-memory state.
    if (!w3_p24_foreground_keepalive_allowed() ||
        (ownership_check ? !w3_p24_nfc_maintenance_readonly() :
         assignment_get ? !assignment_context : !nfc_dirty_screen) ||
        ((pair_job || pair_ack) && nfc_dirty_selected_index<0))
        return true;
    if (!w3_http_serial_acquire()) return true;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    const String base=w3_bridge_base_url();
    const String url=base+route;
    const bool allowed=base.startsWith("https://") &&
        w3_p22_tls_origin==base && wifi_ok && WiFi.status()==WL_CONNECTED &&
        !nfc_session_owned && !nfc_bridge_session_active && !dual_pending &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        w3_p19_catalog_live && w3_p19_catalog_configured && tls.connected();
    if (allowed) {
        http.setReuse(true);
        http.setConnectTimeout(350);
        http.setTimeout(timeout_ms>2500U?2500U:timeout_ms);
        http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
        if (http.begin(tls,url)) {
            const String token=w3_bridge_auth_token_snapshot();
            if (token.length()) http.addHeader("Authorization",String("Bearer ")+token);
            http.addHeader("Accept","application/json");
            if (get) code=http.GET();
            else {
                http.addHeader("Content-Type","application/json");
                code=http.POST((uint8_t*)payload.c_str(),payload.length());
            }
            // Bounded response: an oversized body is not parsed and cannot
            // grant authorization. Reject chunked or unknown-size replies.
            if (code>0) {
                const int n=http.getSize();
                // The existing spool list is 6427 bytes on current Bridge.
                // No unbounded/chunked response: fail closed on >8 KiB.
                const int max_body=assignment_get?8192:4096;
                if (n<0 || n>max_body) code=-1;
                else {
                    response=http.getString();
                    if (response.length()!=(size_t)n) code=-1;
                }
            }
            http.end();
        }
    }
    if (code<0 || !tls.connected())
        w3_p19_catalog_close_locked("p24-nfc-sync-echec");
    else w3_p19_last_use_ms=millis();
    W3_LOG.printf("[W3 P24] NFC Sync TLS reuse route=%s method=%s http=%d free=%u largest=%u\n",
        route,get?"GET":"POST",code,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w3_http_serial_release();
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    return true;
}

// Fonction invoquee uniquement sur le coeur 1 (jamais depuis w3_hmi_app).
static bool w3_p13_http_get(const String& url,String& body,int& code) {
    const bool secure=url.startsWith("https://");
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    if (!w3_http_serial_acquire()) {
        w3_p19_catalog_busy.store(false,std::memory_order_release);
        code=-1;
        W3_LOG.println("[W3 P19] mutex HTTP indisponible");
        return false;
    }
    // HTTPClient brut car W3SerialHTTPClient garderait son verrou entre
    // requetes si l'on conservait son objet pour le Keep-Alive.
    HTTPClient plain_http;
    HTTPClient& http=secure ? w3_p19_catalog_http : plain_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    // Never reuse a verified connection for a different Bridge origin.
    if (secure && w3_p19_catalog_live &&
        w3_p22_tls_origin!=w3_bridge_base_url())
        w3_p19_catalog_close_locked("origine-changee");
    const bool had_connection=secure && w3_p19_catalog_live && tls.connected();
    http.setConnectTimeout(4000);
    http.setTimeout(4500);
    http.setReuse(secure); // Keep-Alive uniquement sur le GET catalogue HTTPS
    const uint32_t started=millis();
    W3_LOG.printf("[W3 P19] GET start reuse=%d int_free=%u largest=%u epoch=%lld\n",
        (int)had_connection,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (long long)time(nullptr));
    bool begun=false;
    if (secure) {
        if (!w3_tls_trust_ca_pem()[0] || time(nullptr)<1760000000) {
            code=-1;
            W3_LOG.println("[W3 P19] HTTPS differe : CA ou heure indisponible");
        } else {
            if (!w3_p19_catalog_configured) {
                tls.setCACert(w3_tls_trust_ca_pem());
                tls.setHandshakeTimeout(12);
                w3_p19_catalog_configured=true;
            }
            begun=http.begin(tls,url);
        }
    } else {
        begun=w3_bridge_http_begin(http,url);
    }
    bool sink_error=false;
    int written=-1;
    if (!begun) {
        code=-1;
        W3_LOG.println("[W3 P19] GET begin ECHEC");
    } else {
        if (w3_p13_worker_token.length())
            http.addHeader("Authorization",String("Bearer ")+w3_p13_worker_token);
        code=http.GET();
        W3_LOG.printf("[W3 P14] GET headers code=%d t=%lums taille=%d\n",
            code,(unsigned long)(millis()-started),http.getSize());
        if (code < 0) {
            if (secure) {
                char ssl_detail[160]={0};
                const int ssl_code=tls.lastError(ssl_detail,sizeof(ssl_detail));
                W3_LOG.printf("[W3 P19] CATALOGUE SSL code=%d info=%s\n",
                    ssl_code,ssl_detail[0]?ssl_detail:"(aucun detail)");
            }
            const String reason=http.errorToString(code);
            W3_LOG.printf("[W3 P14] ECHEC transport HTTP=%d motif=%s wifi=%d "
                          "int_free=%u largest=%u psram_free=%u\n",
                code,reason.c_str(),(int)WiFi.status(),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
        }
        if (code==200) {
            const int expected=http.getSize();
            if (expected>307200) {
                W3_LOG.println("[W3 P13] REFUS : catalogue superieur a 300 KiB");
            } else {
                if (expected>0) body.reserve((unsigned)expected);
                W3P13BodySink sink(body);
                written=http.writeToStream(&sink);
                sink_error=sink.failed();
            }
        }
    }
    const bool valid=code==200 && !sink_error && written>0 &&
           (size_t)written==body.length();
    if (secure) {
        // R9-HW-FIX-A : la session du premier GET DOIT pouvoir servir au
        // premier filtre. La fermer ici obligeait mbedTLS a renegocier APRES
        // la construction de l'UI (largest interne ~31 KiB), ce qui echoue
        // avec SSL -32512 sur le materiel reel. Keep-Alive reste conditionne
        // au support effectif du serveur, toujours avec CA verifiee.
        // La fermeture sur erreur, fermeture d'UI, Wi-Fi perdu, expiration
        // et avant mutation/favori reste assuree par les gardes existants.
        if (!valid)
            w3_p19_catalog_close_locked("echec");
        else {
            http.end();
            w3_p19_catalog_live=tls.connected();
            if (w3_p19_catalog_live)
                w3_p22_tls_origin=w3_bridge_base_url();
            w3_p19_last_use_ms=millis();
            W3_LOG.printf("[W3 P19] TLS keepalive=%d initial=%d int_free=%u largest=%u\n",
                (int)w3_p19_catalog_live,
                (int)(w3_p13_running_context==W3_P13_INITIAL),
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        }
    } else {
        http.end();
    }
    w3_http_serial_release();
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    // Sonde TCP sans tenir le mutex serie. Pas de fallback HTTP.
    if (code==-1 && WiFi.status()==WL_CONNECTED) {
        static uint32_t last_probe_ms=0;
        const uint32_t now=millis();
        if (!last_probe_ms || (uint32_t)(now-last_probe_ms)>=15000UL) {
            last_probe_ms=now;
            uint32_t tcp_ms=0;
            const int tcp=w3_bridge_tcp_probe(url,tcp_ms);
            W3_LOG.printf("[W3 P17] catalogue HTTPS=-1 TCP=%d t=%lums\n",
                tcp,(unsigned long)tcp_ms);
        }
    }
    W3_LOG.printf("[W3 P14] GET corps code=%d read=%d bytes=%u sink_error=%d t=%lums\n",
        code,written,(unsigned)body.length(),sink_error,
        (unsigned long)(millis()-started));
    vTaskDelay(pdMS_TO_TICKS(1));
    return valid;
}

static bool product_string_exists(
    String *items,
    int count,
    const String &value
) {
    for (int i = 0; i < count; ++i) {
        if (items[i].equalsIgnoreCase(value)) return true;
    }
    return false;
}

static bool is_split_family(const String &token) {
    static const char *FAMILIES[] = {
        "PLA", "PETG", "TPU", "ABS", "ASA", "PC",
        "PA", "PP", "PVA", "PCTG", "HIPS", "POM"
    };

    for (const char *family : FAMILIES) {
        if (token.equalsIgnoreCase(family)) return true;
    }
    return false;
}

static void split_material_line(
    const String &raw,
    String &material,
    String &subtype
) {
    material = raw;
    subtype = "";

    int space = raw.indexOf(' ');
    if (space <= 0) return;

    String first = raw.substring(0, space);
    if (!is_split_family(first)) return;

    String rest = raw.substring(space + 1);
    rest.trim();
    if (!rest.length()) return;

    material = first;
    subtype = rest;
}

static void product_build_materials() {
    product_material_count = 0;

    for (int i = 0; i < product_raw_material_count; ++i) {
        String material;
        String subtype;
        split_material_line(product_raw_materials[i], material, subtype);

        if (
            material.length() &&
            !product_string_exists(
                product_materials,
                product_material_count,
                material
            ) &&
            product_material_count < PRODUCT_MAX_MATERIALS
        ) {
            product_materials[product_material_count++] = material;
        }
    }
}

static void product_build_subtypes_from_raw() {
    product_subtype_count = 0;

    for (int i = 0; i < product_raw_material_count; ++i) {
        String material;
        String subtype;
        split_material_line(product_raw_materials[i], material, subtype);

        if (!material.equalsIgnoreCase(product_material)) continue;
        if (!subtype.length()) continue;

        if (
            !product_string_exists(
                product_subtypes,
                product_subtype_count,
                subtype
            ) &&
            product_subtype_count < PRODUCT_MAX_SUBTYPES
        ) {
            product_subtypes[product_subtype_count++] = subtype;
        }
    }
}

static int index_of_string(String *items, int count, const String &value) {
    for (int i = 0; i < count; ++i) {
        if (items[i].equalsIgnoreCase(value)) return i;
    }
    return -1;
}

static int index_of_color(const String &value) {
    for (int i = 0; i < product_color_count; ++i) {
        if (product_colors[i].name.equalsIgnoreCase(value)) return i;
    }
    return -1;
}

static bool product_color_exists(
    ProductColorOption *items,
    int count,
    const String &name,
    const String &hex = ""
) {
    for (int i = 0; i < count; ++i) {
        if (!items[i].name.equalsIgnoreCase(name)) continue;
        if (!hex.length() || !items[i].hex.length() || items[i].hex.equalsIgnoreCase(hex)) {
            return true;
        }
    }
    return false;
}

// Parsing integral sur coeur 1 vers des tableaux PRIVES (aucun global UI modifie).
static bool w3_p13_parse_snapshot(const String& body,W3P13Catalog& result) {
    result.brands_count=parse_string_array(body,"brands",result.brands,PRODUCT_MAX_BRANDS);
    result.materials_count=parse_string_array(body,"materials",result.materials,PRODUCT_MAX_MATERIALS);
    result.subtypes_count=parse_string_array(body,"subtypes",result.subtypes,PRODUCT_MAX_SUBTYPES);
    result.colors_count=parse_color_array_into(body,"colors",result.colors,PRODUCT_MAX_COLORS);
    result.color_total=json_object_int(body,"color_total",result.colors_count);
    result.color_offset=json_object_int(body,"color_offset",0);
    if (result.color_total<result.colors_count || result.color_offset<0 ||
        result.color_offset>result.color_total ||
        result.colors_count>W3_P27_COLOR_PAGE_SIZE ||
        result.color_offset+result.colors_count>result.color_total) return false;
    result.favorite_brands_count=parse_string_array(body,"favorite_brands",result.favorite_brands,PRODUCT_MAX_BRANDS);
    result.favorite_materials_count=parse_string_array(body,"favorite_materials",result.favorite_materials,PRODUCT_MAX_MATERIALS);
    result.favorite_subtypes_count=parse_string_array(body,"favorite_subtypes",result.favorite_subtypes,PRODUCT_MAX_SUBTYPES);
    result.favorite_colors_count=parse_color_array_into(body,"favorite_colors",result.favorite_colors,PRODUCT_MAX_COLORS);
    result.favorites_count=json_object_int(body,"favorites_count",0);
    result.selected_is_favorite=json_object_bool(body,"selected_is_favorite",false);
    int begin=0,end=0;
    result.cores_count=0;
    if (json_array_bounds(body,"cores",begin,end)) {
        int cursor=begin;
        String obj;
        while(result.cores_count<PRODUCT_MAX_CORES &&
              next_object_in_array(body,end,cursor,obj)) {
            String name;
            if (!json_object_string(obj,"name",name) || !name.length()) continue;
            ProductCoreOption& core=result.cores[result.cores_count++];
            core.name=name;
            core.id=json_object_int(obj,"id",0);
            core.weight_g=json_object_int(obj,"weight",0);
            if ((result.cores_count&7)==0) vTaskDelay(pdMS_TO_TICKS(1));
        }
    }
    return result.brands_count>0;
}

// Appele exclusivement par app_task, une fois le worker totalement termine.
// Les String sont deplaces (pas recopiees) et la NVS favoris reste sur app_task.
static void w3_p13_apply_snapshot(W3P13Catalog& result,bool reset_core) {
    product_brand_count=result.brands_count;
    product_material_count=result.materials_count;
    product_subtype_count=result.subtypes_count;
    product_color_count=result.colors_count;
    product_color_total=result.color_total;
    product_color_page_offset=result.color_offset;
    product_all_core_count=result.cores_count;
    product_favorite_brand_count=result.favorite_brands_count;
    product_favorite_material_count=result.favorite_materials_count;
    product_favorite_subtype_count=result.favorite_subtypes_count;
    product_favorite_color_count=result.favorite_colors_count;
    product_favorites_count=result.favorites_count;
    product_current_favorite=result.selected_is_favorite;
    for (int i=0;i<PRODUCT_MAX_BRANDS;i++) {
        std::swap(product_brands[i],result.brands[i]);
        std::swap(product_favorite_brands[i],result.favorite_brands[i]);
        if ((i&31)==0) vTaskDelay(pdMS_TO_TICKS(1));
    }
    for (int i=0;i<PRODUCT_MAX_MATERIALS;i++) {
        std::swap(product_materials[i],result.materials[i]);
        std::swap(product_favorite_materials[i],result.favorite_materials[i]);
    }
    for (int i=0;i<PRODUCT_MAX_SUBTYPES;i++) {
        std::swap(product_subtypes[i],result.subtypes[i]);
        std::swap(product_favorite_subtypes[i],result.favorite_subtypes[i]);
    }
    for (int i=0;i<PRODUCT_MAX_COLORS;i++) {
        std::swap(product_colors[i].name,result.colors[i].name);
        std::swap(product_colors[i].hex,result.colors[i].hex);
        std::swap(product_favorite_colors[i].name,result.favorite_colors[i].name);
        std::swap(product_favorite_colors[i].hex,result.favorite_colors[i].hex);
        if ((i&31)==0) vTaskDelay(pdMS_TO_TICKS(1));
    }
    for (int i=0;i<PRODUCT_MAX_CORES;i++) {
        std::swap(product_all_cores[i].name,result.cores[i].name);
        std::swap(product_all_cores[i].id,result.cores[i].id);
        std::swap(product_all_cores[i].weight_g,result.cores[i].weight_g);
    }
    product_rebuild_core_order();
    if (reset_core) {
        product_core=""; product_core_catalog_id=0;
        product_core_weight_g=0; product_core_catalog_weight_g=0;
    } else if (product_core.length()) {
        bool found=false;
        for (int i=0;i<product_core_count;i++) {
            if (product_cores[i].name==product_core) {
                found=true;
                product_core_catalog_id=product_cores[i].id;
                product_core_catalog_weight_g=product_cores[i].weight_g;
                break;
            }
        }
        if (!found) {
            product_core=""; product_core_catalog_id=0;
            product_core_weight_g=0; product_core_catalog_weight_g=0;
        }
    }
    product_ready=w3_p15_latest_filter_valid &&
        (product_preparation_mode || demo_weight>20) &&
        product_brand.length() && product_material.length() &&
        product_color.length() && product_core.length() &&
        product_core_catalog_id>0 && product_core_weight_g>=0;
}

// FIX-D: swap the complete UI catalogue with a PSRAM-resident snapshot.
// This is a MOVE (String::swap), never a deep copy or a second JSON parse.
// Caller: HMI task only, outside the LVGL lock and with no P13 worker active.
static bool w3_p21_initial_facets_allocate() {
    if (w3_p21_initial_facets) return true;
    void* mem=heap_caps_malloc(sizeof(W3P13Catalog),
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    if (!mem) {
        W3_LOG.println("[W3 P21] cache facettes PSRAM indisponible");
        return false;
    }
    w3_p21_initial_facets=new (mem) W3P13Catalog();
    return true;
}

static void w3_p21_swap_ui_facets(W3P13Catalog& cache) {
    std::swap(product_brand_count,cache.brands_count);
    std::swap(product_material_count,cache.materials_count);
    std::swap(product_subtype_count,cache.subtypes_count);
    std::swap(product_color_count,cache.colors_count);
    std::swap(product_color_total,cache.color_total);
    std::swap(product_color_page_offset,cache.color_offset);
    std::swap(product_all_core_count,cache.cores_count);
    std::swap(product_favorite_brand_count,cache.favorite_brands_count);
    std::swap(product_favorite_material_count,cache.favorite_materials_count);
    std::swap(product_favorite_subtype_count,cache.favorite_subtypes_count);
    std::swap(product_favorite_color_count,cache.favorite_colors_count);
    std::swap(product_favorites_count,cache.favorites_count);
    std::swap(product_current_favorite,cache.selected_is_favorite);
    for (int i=0;i<PRODUCT_MAX_BRANDS;++i) {
        std::swap(product_brands[i],cache.brands[i]);
        std::swap(product_favorite_brands[i],cache.favorite_brands[i]);
        if ((i&31)==31) vTaskDelay(pdMS_TO_TICKS(1));
    }
    for (int i=0;i<PRODUCT_MAX_MATERIALS;++i) {
        std::swap(product_materials[i],cache.materials[i]);
        std::swap(product_favorite_materials[i],cache.favorite_materials[i]);
    }
    for (int i=0;i<PRODUCT_MAX_SUBTYPES;++i) {
        std::swap(product_subtypes[i],cache.subtypes[i]);
        std::swap(product_favorite_subtypes[i],cache.favorite_subtypes[i]);
    }
    for (int i=0;i<PRODUCT_MAX_COLORS;++i) {
        std::swap(product_colors[i].name,cache.colors[i].name);
        std::swap(product_colors[i].hex,cache.colors[i].hex);
        std::swap(product_favorite_colors[i].name,cache.favorite_colors[i].name);
        std::swap(product_favorite_colors[i].hex,cache.favorite_colors[i].hex);
        if ((i&31)==31) vTaskDelay(pdMS_TO_TICKS(1));
    }
    for (int i=0;i<PRODUCT_MAX_CORES;++i) {
        std::swap(product_all_cores[i].name,cache.cores[i].name);
        std::swap(product_all_cores[i].id,cache.cores[i].id);
        std::swap(product_all_cores[i].weight_g,cache.cores[i].weight_g);
    }
    product_rebuild_core_order();
}

static void w3_p21_initial_facets_clear() {
    // The live UI may already have been destroyed. No LVGL pointer is used.
    w3_p21_initial_facets_in_ui=false;
    w3_p21_initial_facets_parked=false;
    if (!w3_p21_initial_facets) return;
    w3_p21_initial_facets->~W3P13Catalog();
    heap_caps_free(w3_p21_initial_facets);
    w3_p21_initial_facets=nullptr;
    W3_LOG.println("[W3 P21] cache facettes PSRAM libere a HOME");
}

// Called BEFORE applying the first verified filtered/favourite catalogue.
// Moving the INITIAL UI arrays into the cache avoids any additional Strings.
static void w3_p21_park_initial_before_filter() {
    if (!w3_p21_initial_facets_in_ui) return;
    w3_p21_initial_facets_in_ui=false;
    w3_p21_initial_facets_parked=false;
    if (!w3_p21_initial_facets_allocate()) return;
    w3_p21_swap_ui_facets(*w3_p21_initial_facets);
    w3_p21_initial_facets_parked=true;
    W3_LOG.println("[W3 P21] catalogue initial archive par swap PSRAM");
}

// Reset is intentionally local and fail-closed. A subsequent BRAND selection
// triggers the usual HTTPS filter; only its verified response permits creation.
static bool w3_p21_reset_to_initial_facets() {
    if (w3_p13_running || w3_p13_queued ||
        w3_p13_done.load(std::memory_order_acquire)) return false;
    if (!w3_p21_initial_facets_in_ui) {
        if (!w3_p21_initial_facets_parked || !w3_p21_initial_facets)
            return false;
        w3_p21_swap_ui_facets(*w3_p21_initial_facets);
        w3_p21_initial_facets_in_ui=true;
        w3_p21_initial_facets_parked=false; // cache now holds old filtered arrays
    }
    w3_p15_latest_filter_valid=false;
    w3_p15_retry_pending=false;
    w3_p15_retry_attempts=0;
    product_loading=false;
    product_ready=false;
    product_favorites_only=false;
    product_current_favorite=false;
    product_brand=""; product_material=""; product_subtype="";
    product_color=""; product_color_hex="";
    product_color_page_offset=0; product_color_total=0;
    product_core=""; product_core_catalog_id=0;
    product_core_weight_g=0; product_core_catalog_weight_g=0;
    product_message="Filtres effaces - choisir une marque pour valider en ligne";
    W3_LOG.printf("[W3 P21] Reset local PSRAM sans GET ni parse marques=%d matieres=%d couleurs=%d cores=%d\n",
        product_brand_count,product_material_count,product_color_count,product_core_count);
    ui_product();
    return true;
}

static void w3_p13_worker(void*) {
    const uint32_t started=millis();
    String body;
    int code=0;
    bool ok=false;
    w3_p17_used_catalog_cache=false;
    // Apres une coupure, reparcourir la liste complete deja validee
    // plutot que transformer un echec reseau en catalogue definitivement vide.
    if (w3_p13_running_context==W3_P13_INITIAL && WiFi.status()!=WL_CONNECTED &&
        w3_p17_copy_initial_cache(body)) {
        w3_p17_used_catalog_cache=true;
        W3_LOG.println("[W3 P17] INIT hors Wi-Fi : snapshot local");
        ok=true;
    } else {
        ok=w3_p13_http_get(w3_p13_worker_url,body,code);
        if (!ok && w3_p13_running_context==W3_P13_INITIAL &&
            w3_p17_copy_initial_cache(body)) {
            w3_p17_used_catalog_cache=true;
            ok=true;
            W3_LOG.printf("[W3 P17] INIT HTTPS=%d : secours cache local %u octets\n",
                code,(unsigned)body.length());
        }
    }
    if (ok) {
        W3_LOG.printf("[W3 P13] parse debut bytes=%u\n",(unsigned)body.length());
        ok=w3_p13_parse_snapshot(body,*w3_p13_catalog);
        if (ok && w3_p13_running_context==W3_P13_INITIAL &&
            !w3_p17_used_catalog_cache) w3_p17_store_initial_cache(body);
        W3_LOG.printf("[W3 P13] parse fini valid=%d marques=%d t=%lums\n",
            ok,w3_p13_catalog->brands_count,(unsigned long)(millis()-started));
    }
    body=String();
    w3_p13_fetch_ok=ok;
    w3_p13_http_code=code;
    w3_p13_fetch_ms=millis()-started;
    w3_p13_done.store(true,std::memory_order_release);
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    // The task is started with xTaskCreatePinnedToCoreWithCaps below.
    // Match the deletion API to avoid corrupting FreeRTOS heap metadata.
    vTaskDeleteWithCaps(nullptr);
#else
    vTaskDelete(nullptr);
#endif
}

static void product_update_message(bool ok) {
    if (!ok) {
        product_message = "Erreur catalogue Bambuddy";
    } else if (product_preparation_mode) {
        if (!product_brand.length() || !product_material.length() || !product_color.length()) {
            product_message = "Preparation : favoris/catalogue disponibles sans pesee";
        } else if (!product_core.length()) {
            product_message = "Produit prepare - choisir la bobine ou poser la bobine";
        } else {
            product_message = "Pret : creer sans peser ou poser la bobine";
        }
    } else if (!product_brand.length() || !product_material.length() || !product_color.length()) {
        product_message = "Choisir marque, matiere, gamme et couleur";
    } else if (!product_core.length()) {
        product_message = "Choisir la bobine puis confirmer";
    } else {
        product_message = "Produit pret a confirmer";
    }
}


// P15 : le dernier snapshot VALIDE reste dans les listes UI meme en cas
// de timeout/refus TCP. On n'arme pas la creation tant que le dernier
// filtre demande n'a pas ete confirme par le Bridge.
static void w3_p15_catalog_failed(const char* step,bool retryable) {
    product_loading=false;
    product_ready=false;
    w3_p15_latest_filter_valid=false;
    const bool cache_valid=product_brand_count>0;
    w3_p12_catalog_retry_needed=!cache_valid;
    const bool schedule=retryable &&
        w3_p15_retry_attempts<W3_P15_MAX_AUTO_RETRIES;
    w3_p15_retry_pending=schedule;
    if (schedule) {
        const uint32_t delay_ms=w3_p15_retry_attempts==0 ? 2000UL : 5000UL;
        w3_p15_retry_at_ms=millis()+delay_ms;
    }
    if (!cache_valid) w3_p12_last_catalog_retry_ms=millis();
    product_message=cache_valid
        ? (schedule ? "Reseau temporaire - choix conserves, nouvel essai"
                    : "Reseau indisponible - choix conserves, Reset")
        : (schedule ? "Catalogue indisponible - nouvel essai auto"
                    : "Catalogue indisponible - Reset pour recharger");
    W3_LOG.printf("[W3 P15] ECHEC %s HTTP=%d cache=%d retry=%d essais=%u/%u "
                  "marques=%d matieres=%d couleurs=%d\n",
        step,w3_p13_http_code,cache_valid,schedule,
        (unsigned)w3_p15_retry_attempts,(unsigned)W3_P15_MAX_AUTO_RETRIES,
        product_brand_count,product_material_count,product_color_count);
    ui_product();
}

// Enfile seulement un travail; le HTTP/JSON n'est JAMAIS effectue ici.
static void w3_p13_queue(W3P13LoadContext context,bool reset_core,bool automatic_retry) {
    if (!automatic_retry) {
        w3_p15_retry_pending=false;
        w3_p15_retry_attempts=0;
    }
    w3_p15_latest_filter_valid=false;
    ++w3_p13_generation;
    w3_p13_queued_context=context;
    w3_p13_queued_reset_core=reset_core;
    w3_p13_queued_url=W3_BRIDGE_PRODUCT_OPTIONS_URL;
    bool first=true;
    const auto add_param=[&](const char* key,const String& value) {
        if (!value.length()) return;
        w3_p13_queued_url += first ? '?' : '&';
        first=false;
        w3_p13_queued_url += key;
        w3_p13_queued_url += '=';
        w3_p13_queued_url += url_encode(value);
    };
    add_param("brand",product_brand);
    add_param("material",product_material);
    add_param("subtype",product_subtype);
    add_param("color",product_color);
    add_param("color_hex",product_color_hex);
    if (product_favorites_only) add_param("favorites_only","1");
    // Explicit paging is opt-in; old clients retain their original full catalogue.
    add_param("color_offset",String(product_color_page_offset));
    add_param("color_limit",String(W3_P27_COLOR_PAGE_SIZE));
    w3_p13_queued=true;
    product_loading=true;
    product_ready=false;
    W3_LOG.printf("[W3 P13] demande #%lu contexte=%u queued=1\n",
        (unsigned long)w3_p13_generation,(unsigned)context);
}

static void product_load_initial() {
    product_loading=true;
    product_ready=false;
    product_favorites_only=false;
    product_current_favorite=false;
    product_brand=""; product_material=""; product_subtype="";
    product_color=""; product_color_hex=""; product_core="";
    product_color_page_offset=0; product_color_total=0;
    product_core_catalog_id=0; product_core_weight_g=0;
    product_core_catalog_weight_g=0;
    product_brand_count=0; // interdit tout selecteur avec des donnees perimees
    product_message="Chargement du catalogue Bambuddy...";
    ui_product();
    w3_p13_queue(W3_P13_INITIAL,true);
}

static bool product_apply_external_core_hint() {
    const int hint = external_create.core_weight_hint_g;
    if (hint <= 0 || product_core_count <= 0) return false;

    int best_index = -1;
    int best_delta = 100000;
    for (int i = 0; i < product_core_count; ++i) {
        const int delta = abs(product_cores[i].weight_g - hint);
        if (delta < best_delta) {
            best_delta = delta;
            best_index = i;
        }
    }

    // Une tare inscrite sur le tag peut differer de quelques grammes de la
    // valeur catalogue. Au-dela de 5 g on laisse l'utilisateur choisir pour
    // ne pas associer automatiquement le mauvais type de bobine.
    if (best_index < 0 || best_delta > 5) return false;

    product_core = product_cores[best_index].name;
    product_core_catalog_id = product_cores[best_index].id;
    product_core_catalog_weight_g = product_cores[best_index].weight_g;
    product_core_weight_g = hint;
    product_ready = (
        w3_p15_latest_filter_valid &&
        !product_preparation_mode &&
        demo_weight > 20 &&
        product_brand.length() &&
        product_material.length() &&
        product_color.length() &&
        product_core.length() &&
        product_core_catalog_id > 0
    );

    W3_LOG.printf(
        "[W3 NFC-EXT] tare tag=%dg -> core %s catalogue=%dg (delta=%dg)\n",
        hint, product_core.c_str(), product_core_catalog_weight_g, best_delta
    );
    return true;
}

static bool product_apply_recycle_core_hint() {
    const int hint = recycle_create.prefill_core_weight_g;
    if (hint <= 0 || product_core_count <= 0) return false;

    int best_index = -1;
    int best_delta = 100000;

    for (int i = 0; i < product_core_count; ++i) {
        const int delta = abs(product_cores[i].weight_g - hint);
        if (delta < best_delta) {
            best_delta = delta;
            best_index = i;
        }
    }

    // Meme prudence que pour les tags externes :
    // au-dela de 5 g, ne pas choisir automatiquement une autre bobine.
    if (best_index < 0 || best_delta > 5) return false;

    product_core = product_cores[best_index].name;
    product_core_catalog_id = product_cores[best_index].id;
    product_core_catalog_weight_g = product_cores[best_index].weight_g;

    // On conserve la tare exacte de l'ancienne bobine.
    // Elle reste modifiable depuis la page Produit.
    product_core_weight_g = hint;

    product_ready = (
        w3_p15_latest_filter_valid &&
        !product_preparation_mode &&
        demo_weight > 20 &&
        product_brand.length() &&
        product_material.length() &&
        product_color.length() &&
        product_core.length() &&
        product_core_catalog_id > 0
    );

    W3_LOG.printf(
        "[W3 RECYCLE] tare precedente=%dg -> core %s catalogue=%dg (delta=%dg)\n",
        hint,
        product_core.c_str(),
        product_core_catalog_weight_g,
        best_delta
    );

    return true;
}

static void product_load_recycle_prefill() {
    product_loading = true;
    product_ready = false;
    product_favorites_only = false;
    product_current_favorite = false;

    product_brand = recycle_create.prefill_brand;
    product_material = recycle_create.prefill_material;
    product_subtype = recycle_create.prefill_subtype;
    product_color = recycle_create.prefill_color;
    product_color_hex = recycle_create.prefill_color_hex;

    product_core = "";
    product_core_catalog_id = 0;
    product_core_weight_g = 0;
    product_core_catalog_weight_g = 0;

    product_message =
        String("Informations reprises de la bobine #") +
        String(recycle_create.old_spool_id) +
        " - modifiables";

    ui_product();

    w3_p13_queue(W3_P13_RECYCLE,true);
    W3_LOG.printf("[W3 P13] prefill recyclage #%d mis en file\n",
        recycle_create.old_spool_id);
}

static void product_load_external_prefill() {
    product_loading = true;
    product_ready = false;
    product_favorites_only = false;
    product_current_favorite = false;
    product_core = "";
    product_core_catalog_id = 0;
    product_core_weight_g = 0;
    product_core_catalog_weight_g = 0;
    product_message = "Tag externe reconnu : chargement du produit Bambuddy...";
    ui_product();

    w3_p13_queue(W3_P13_EXTERNAL,true);
    W3_LOG.printf("[W3 P13] prefill externe %s mis en file\n",
        external_create.protocol.c_str());
}

static void nfc_external_prefill_open(
    const String &response,
    const char *side,
    const String &uid_compact
) {
    bool externalFound = false;
    const bool externalCandidate = extract_json_bool(
        response, "external_candidate", &externalFound
    );

    bool safeFound = false;
    const bool safeToOverwrite = extract_json_bool(
        response, "safe_to_overwrite", &safeFound
    );

    // Pour l'auto-creation, une reponse n'est exploitable que si le Bridge
    // fournit aussi explicitement son verdict d'autorisation d'ecriture.
    nfc_probe_last_response_valid =
        externalFound && safeFound;
    nfc_probe_last_external_candidate =
        externalFound && externalCandidate;
    nfc_probe_last_safe_to_overwrite =
        safeFound && safeToOverwrite;

    if (!externalFound || !externalCandidate) return;

    bool found = false;
    const bool ready = extract_json_bool(response, "prefill_ready", &found);
    if (!found || !ready || external_create.active) return;

    const String protocol = extract_json_string(response, "prefill_protocol");
    const String brand = extract_json_string(response, "prefill_brand");
    const String material = extract_json_string(response, "prefill_material");
    const String subtype = extract_json_string(response, "prefill_subtype");
    const String color_name = extract_json_string(response, "prefill_color_name");
    const String color_hex = extract_json_string(response, "prefill_color_hex");
    int nominal = extract_json_int(response, "prefill_nominal_weight_g");
    int core_hint = extract_json_int(response, "prefill_core_weight_g");

    if (!protocol.length() || !brand.length() || !material.length() ||
        !color_name.length() || !uid_compact.length()) {
        W3_LOG.println("[W3 NFC-EXT] prefill incomplet -> mode diagnostic seulement");
        return;
    }
    if (nominal <= 0) nominal = 1000;

    const w3::ScaleState& scale_state = scale.state();
    if (!scale_state.online || !scale_state.valid || !scale_state.stable ||
        scale_state.fault || scale_state.weight_g <= 20.0f) {
        W3_LOG.println("[W3 NFC-EXT] prefill ignore : pesee stable requise");
        return;
    }

    external_create.active = true;
    external_create.uid = uid_compact;
    external_create.protocol = protocol;
    external_create.side = side ? String(side) : String();
    external_create.nominal_weight_g = nominal;
    external_create.core_weight_hint_g = max(0, core_hint);

    recycle_create.offer_active = false;
    recycle_create.product_mode = false;
    product_preparation_mode = false;
    product_preparation_stable_since_ms = 0;
    demo_weight = max(0, (int)lroundf(scale_state.weight_g));
    demo_state = D_WAIT_CONFIRM;
    state_started = millis();
    product_selector = PRODUCT_SELECTOR_NONE;

    product_brand = brand;
    product_material = material;
    product_subtype = subtype;
    product_color = color_name;
    product_color_hex = color_hex;

    ui_stage(W3V03_STAGE_PRODUCT);
    product_load_external_prefill();

    W3_LOG.printf(
        "[W3 NFC-EXT] %s UID=%s -> Nouvelle bobine pre-remplie, READ-ONLY\n",
        protocol.c_str(), uid_compact.c_str()
    );
}

static void product_refresh_facets(const char *loading_message) {
    product_color_page_offset=0; // New facet selection restarts at page 1.
    product_loading = true;
    product_ready = false;
    product_message = loading_message ? loading_message : "Filtrage du catalogue...";
    ui_product();

    w3_p13_queue(W3_P13_FILTER,false);
}


static const char *product_selector_title(ProductSelectorKind kind) {
    switch (kind) {
        case PRODUCT_SELECTOR_BRAND: return "Choisir la marque";
        case PRODUCT_SELECTOR_MATERIAL: return "Choisir la matiere";
        case PRODUCT_SELECTOR_SUBTYPE: return "Choisir la gamme";
        case PRODUCT_SELECTOR_COLOR: return "Choisir la couleur";
        case PRODUCT_SELECTOR_CORE: return "Choisir la bobine";
        default: return "Choisir";
    }
}

static bool product_toggle_facet_favorite_http(
    ProductSelectorKind kind,
    int index
) {
    if (kind == PRODUCT_SELECTOR_CORE) {
        if (
            index < 0 ||
            index >= product_core_count
        ) {
            return false;
        }

        return product_core_toggle_favorite_id(
            product_cores[index].id
        );
    }

    if (!wifi_ok || !bridge_ok) return false;

    String facet;
    String value;
    String color_hex;

    if (kind == PRODUCT_SELECTOR_BRAND) {
        if (index < 0 || index >= product_brand_count) return false;
        facet = "brand"; value = product_brands[index];
    } else if (kind == PRODUCT_SELECTOR_MATERIAL) {
        if (index < 0 || index >= product_material_count) return false;
        facet = "material"; value = product_materials[index];
    } else if (kind == PRODUCT_SELECTOR_SUBTYPE) {
        if (index < 0 || index >= product_subtype_count) return false;
        facet = "subtype"; value = product_subtypes[index];
    } else if (kind == PRODUCT_SELECTOR_COLOR) {
        if (index < 0 || index >= product_color_count) return false;
        facet = "color"; value = product_colors[index].name;
        color_hex = product_colors[index].hex;
    } else {
        return false;
    }

    String payload = "{";
    payload += "\"facet\":\"" + json_escape(facet) + "\",";
    payload += "\"value\":\"" + json_escape(value) + "\",";
    payload += "\"color_hex\":\"" + json_escape(color_hex) + "\"";
    payload += "}";

    int code=-1;
    String body;
    if (!w3_p27_favorite_tls_post(payload,code,body)) {
        const size_t largest=heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        // No partial/invalid favorite state if mbedTLS cannot negotiate.
        if (w3_bridge_base_url().startsWith("https://") && largest<60000U) {
            W3_LOG.printf("[W3 P27] Favori reporte: TLS non reutilisable largest=%u\n",
                          (unsigned)largest);
            return false;
        }
        W3SerialHTTPClient http;
        http.setTimeout(3000);
        if (!w3_bridge_http_begin(http,W3_BRIDGE_PRODUCT_FACET_FAVORITE_TOGGLE_URL))
            return false;
        http.addHeader("Content-Type","application/json");
        code=W3_AUTH_POST(http,payload);
        if (code>0) body=http.getString();
        http.end();
    }
    W3_LOG.printf(
        "[W3 P27] Facet favorite toggle kind=%d index=%d HTTP %d\n",
        (int)kind,index,code);
    return code==200;
}


static bool product_value_is_favorite(
    String *items,
    int count,
    const String &value
) {
    return index_of_string(items, count, value) >= 0;
}

static bool product_color_is_favorite(
    const ProductColorOption &color
) {
    return product_color_exists(
        product_favorite_colors,
        product_favorite_color_count,
        color.name,
        color.hex
    );
}

static void product_show_selector(
    ProductSelectorKind kind,
    const char *title
) {
    product_selector = kind;

    int count = 0;
    int selected = -1;
    bool allow_favorites = false;

    if (kind == PRODUCT_SELECTOR_BRAND) {
        count = product_brand_count;
        selected = index_of_string(product_brands, count, product_brand);
        allow_favorites = true;
        for (int i = 0; i < count; ++i) {
            if ((i & 15) == 0) vTaskDelay(pdMS_TO_TICKS(1));
            product_selector_display[i] = product_brands[i];
            product_selector_favorite_flags[i] = product_value_is_favorite(
                product_favorite_brands, product_favorite_brand_count, product_brands[i]
            );
            product_selector_items[i] = product_selector_display[i].c_str();
        }
    } else if (kind == PRODUCT_SELECTOR_MATERIAL) {
        count = product_material_count;
        selected = index_of_string(product_materials, count, product_material);
        allow_favorites = true;
        for (int i = 0; i < count; ++i) {
            product_selector_display[i] = product_materials[i];
            product_selector_favorite_flags[i] = product_value_is_favorite(
                product_favorite_materials, product_favorite_material_count, product_materials[i]
            );
            product_selector_items[i] = product_selector_display[i].c_str();
        }
    } else if (kind == PRODUCT_SELECTOR_SUBTYPE) {
        count = product_subtype_count;
        selected = index_of_string(product_subtypes, count, product_subtype);
        allow_favorites = true;
        for (int i = 0; i < count; ++i) {
            product_selector_display[i] = product_subtypes[i];
            product_selector_favorite_flags[i] = product_value_is_favorite(
                product_favorite_subtypes, product_favorite_subtype_count, product_subtypes[i]
            );
            product_selector_items[i] = product_selector_display[i].c_str();
        }
    } else if (kind == PRODUCT_SELECTOR_COLOR) {
        count = product_color_count;
        selected = index_of_color(product_color);
        allow_favorites = true;
        for (int i = 0; i < count; ++i) {
            product_selector_display[i] = product_colors[i].name;
            if (product_colors[i].hex.length()) {
                product_selector_display[i] += "  ";
                product_selector_display[i] += product_colors[i].hex;
            }
            product_selector_favorite_flags[i] = product_color_is_favorite(product_colors[i]);
            product_selector_items[i] = product_selector_display[i].c_str();
        }
        product_color_prev_choice_idx=-1;
        product_color_next_choice_idx=-1;
        if (product_color_page_offset>0 && count<PRODUCT_MAX_SELECTOR_ITEMS) {
            product_color_prev_choice_idx=count;
            product_selector_display[count]="< Couleurs precedentes";
            product_selector_favorite_flags[count]=false;
            product_selector_items[count]=product_selector_display[count].c_str();
            ++count;
        }
        if (product_color_page_offset+product_color_count<product_color_total &&
            count<PRODUCT_MAX_SELECTOR_ITEMS) {
            product_color_next_choice_idx=count;
            product_selector_display[count]="Couleurs suivantes >";
            product_selector_favorite_flags[count]=false;
            product_selector_items[count]=product_selector_display[count].c_str();
            ++count;
        }
    } else if (kind == PRODUCT_SELECTOR_CORE) {
        if (product_core_order_dirty) {
            product_rebuild_core_order();
            product_core_order_dirty = false;
        }

        count = product_core_count;
        allow_favorites = true;

        for (int i = 0; i < count; ++i) {
            product_selector_display[i] =
                product_cores[i].name;

            product_selector_display[i] += "  (";
            product_selector_display[i] +=
                String(product_cores[i].weight_g);
            product_selector_display[i] += " g)";

            product_selector_favorite_flags[i] =
                product_core_is_favorite_id(
                    product_cores[i].id
                );

            product_selector_items[i] =
                product_selector_display[i].c_str();

            if (
                product_core.length() &&
                product_cores[i].name ==
                    product_core
            ) {
                selected = i;
            }
        }
    }

    if (count <= 0) {
        product_selector = PRODUCT_SELECTOR_NONE;
        product_message = "Aucun choix disponible pour ce champ";
        ui_product();
        return;
    }

    if (count > PRODUCT_MAX_SELECTOR_ITEMS) count = PRODUCT_MAX_SELECTOR_ITEMS;

    W3_LOG.printf(
        "[W3 HMI] Selector kind=%d count=%d heap=%u stack_free=%u\n",
        (int)kind,
        count,
        (unsigned)ESP.getFreeHeap(),
        (unsigned)(uxTaskGetStackHighWaterMark(nullptr) * sizeof(StackType_t))
    );

    lvgl_port_lock(-1);
    w3v03_ui_show_product_selector(
        title,
        product_selector_items,
        product_selector_favorite_flags,
        allow_favorites,
        count,
        selected
    );
    lvgl_port_unlock();
}

static void product_toggle_facet_favorite(int index) {
    const ProductSelectorKind kind = product_selector;
    if (kind == PRODUCT_SELECTOR_NONE) return;

    // P27: Do not tear down the only CA-verified TLS socket before a favorite.
    // The helper below reuses it under the shared HTTP mutex.
    if (kind == PRODUCT_SELECTOR_CORE) {
        if (
            !product_toggle_facet_favorite_http(
                kind,
                index
            )
        ) {
            product_message =
                "Erreur mise a jour favori bobine";
            ui_product();
            return;
        }

        // Ne pas retrier maintenant :
        // sinon la ligne favorite part en page 1
        // pendant que l'utilisateur parcourt la liste.
        product_core_order_dirty = true;

        const bool favorite_now =
            product_core_is_favorite_id(
                product_cores[index].id
            );

        lvgl_port_lock(-1);

        w3v03_ui_set_product_selector_favorite(
            index,
            favorite_now
        );

        lvgl_port_unlock();

        return;
    }

    if (!product_toggle_facet_favorite_http(kind, index)) {
        product_message = "Erreur mise a jour favori";
        ui_product();
        return;
    }

    product_loading=true;
    product_message="Actualisation des favoris...";
    // Fermer le selecteur pendant le rechargement : ses String seront remplacees.
    w3_p13_favorite_kind=kind;
    product_selector=PRODUCT_SELECTOR_NONE;
    lvgl_port_lock(-1);
    w3v03_ui_close_product_selector();
    lvgl_port_unlock();
    ui_product();
    w3_p13_queue(W3_P13_FAVORITE,false);
}


// P20: UI arrays live in static storage, but their String buffers live in
// fragmented internal RAM. Only release them after the product form is gone,
// its LVGL widgets are no longer visible and the catalogue worker has exited.
// NVS favourites, Bridge state, paired spool data and pending NFC are untouched.
static bool w3_p20_product_ui_seen=false;
static void w3_p20_release_product_ui_buffers() {
    const size_t before=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t before_largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    auto release=[](String& value) { String empty; std::swap(value,empty); };
    for (int i=0;i<PRODUCT_MAX_SELECTOR_ITEMS;++i) {
        release(product_selector_display[i]);
        product_selector_items[i]=nullptr;
        release(product_brands[i]);
        release(product_favorite_brands[i]);
        release(product_colors[i].name);
        release(product_colors[i].hex);
        release(product_favorite_colors[i].name);
        release(product_favorite_colors[i].hex);
        if ((i & 31)==31) vTaskDelay(pdMS_TO_TICKS(1));
    }
    for (int i=0;i<PRODUCT_MAX_RAW_MATERIALS;++i)
        release(product_raw_materials[i]);
    for (int i=0;i<PRODUCT_MAX_MATERIALS;++i) {
        release(product_materials[i]);
        release(product_favorite_materials[i]);
    }
    for (int i=0;i<PRODUCT_MAX_SUBTYPES;++i) {
        release(product_subtypes[i]);
        release(product_favorite_subtypes[i]);
        release(product_direct_subtypes[i]);
    }
    for (int i=0;i<PRODUCT_MAX_CORES;++i) {
        release(product_cores[i].name);
        release(product_all_cores[i].name);
    }
    product_brand_count=0; product_raw_material_count=0;
    product_material_count=0; product_subtype_count=0;
    product_color_count=0; product_core_count=0;
    product_color_total=0; product_color_page_offset=0;
    product_all_core_count=0; product_favorite_brand_count=0;
    product_favorite_material_count=0; product_favorite_subtype_count=0;
    product_favorite_color_count=0;
    product_loading=false; product_ready=false;
    W3_LOG.printf("[W3 P20] UI buffers liberes int_free=%u->%u largest=%u->%u\n",
        (unsigned)before,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)before_largest,
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
}

// P32: during a fresh boot, HOME does not have a catalogue socket until
// the operator has previously opened the product form. With a largest free
// block below 60 KiB, P28's safe fallback refuses process-weigh even though
// Wifi and Bridge are healthy. Establish ONE CA-validated keepalive socket
// while the home page is idle and the heap is still available. It serves
// only GET /api/health; later P28/P31 reuse it for bounded authorized POSTs.
// This never primes TLS under load, during calibration or NFC transactions.
static bool w3_p32_seed_home_tls_before_background() {
    static uint32_t wifi_seen_ms=0;
    static uint32_t last_try_ms=0;
    static uint32_t retry_window_ms=0; // P33: avoid permanent two-attempt lockout
    static uint8_t tries=0;
    const bool eligible=wifi_ok && WiFi.status()==WL_CONNECTED &&
        demo_state==D_HOME && !manual_scale_screen && !manual_health_screen &&
        !live_session_screen && !nfc_maintenance_scan_active &&
        !nfc_session_owned && !nfc_bridge_session_active && !dual_pending &&
        !w3_u177_auto_started && !w3_m5_u177_cal_busy() &&
        !recycle_create.product_mode && !external_create.active &&
        w3_bridge_configured() && w3_bridge_auth_configured() &&
        w3_bridge_base_url().startsWith("https://") &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        !w3_p19_catalog_busy.load(std::memory_order_acquire);
    if (!eligible) {
        if (WiFi.status()!=WL_CONNECTED) {
            wifi_seen_ms=0;
            last_try_ms=0;
            retry_window_ms=0;
            tries=0;
        }
        return false;
    }
    if (w3_p19_catalog_live && w3_p19_catalog_configured &&
        w3_p22_tls_origin==w3_bridge_base_url()) return false;
    const auto& v=scale.state();
    const bool loaded=(v.online && v.valid && !v.fault &&
        ((isfinite(v.instant_g) && v.instant_g>=25.0f) ||
         (isfinite(v.weight_g) && v.weight_g>=25.0f))) ||
        nfc.left().tag().present || nfc.right().tag().present;
    if (loaded || weight_ack_queue.pending()!=0) return false;
    dest_queue_load();
    for (const auto& job:w3_dest_queue) if (job.spool_id>0) return false;
    const uint32_t now=millis();
    if (!wifi_seen_ms) wifi_seen_ms=now;
    // NTP must be ready before certificate checks. Hold back idle telemetry
    // for at most 12 s; never hold up an actual NFC/weight transaction.
    if (time(nullptr)<1760000000LL) {
        return (uint32_t)(now-wifi_seen_ms)<12000UL;
    }
    // P33: the original P32 exhausted its two HOME prime attempts forever
    // until Wi-Fi disconnected or the MCU rebooted. Passive settings may
    // close the sole TLS socket without disconnecting Wi-Fi, stranding the
    // health indicator. Re-arm at most two attempts per 120s at idle HOME;
    // the existing heap, certificate, weight, NFC and origin guards remain
    // mandatory. No TLS downgrade or blind retry of state-changing POSTs.
    if (!retry_window_ms) retry_window_ms=now;
    if (tries>=2 && (uint32_t)(now-retry_window_ms)>=120000UL) {
        retry_window_ms=now;
        tries=0;
        W3_LOG.println("[W3 P33] idle TLS prime budget rearmed (120s)");
    }
    if (tries>=2 || !w3_tls_trust_ca_pem()[0]) return false;
    if (last_try_ms && (uint32_t)(now-last_try_ms)<30000UL) return false;
    if (w3_bg_active()) {
        if ((uint32_t)(now-wifi_seen_ms)<12000UL) {
            w3_bg_stop_async();
            return true;
        }
        return false;
    }
    const size_t free_i=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    const size_t largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
    if (free_i<48000U || largest<26000U) return false;
    last_try_ms=now;
    if (!retry_window_ms) retry_window_ms=now;
    ++tries;
    if (!w3_http_serial_acquire()) return false;
    w3_p19_catalog_busy.store(true,std::memory_order_release);
    if (w3_p19_catalog_configured || w3_p19_catalog_live)
        w3_p19_catalog_close_locked("p32-init-ancienne-session");
    HTTPClient& http=w3_p19_catalog_http;
    NetworkClientSecure& tls=w3_p19_catalog_tls;
    tls.setCACert(w3_tls_trust_ca_pem());
    tls.setHandshakeTimeout(8);
    w3_p19_catalog_configured=true;
    http.setReuse(true);
    http.setConnectTimeout(2200);
    http.setTimeout(2300);
    http.setFollowRedirects(HTTPC_DISABLE_FOLLOW_REDIRECTS);
    int code=-1;
    bool valid=false;
    if (http.begin(tls,w3_bridge_base_url()+"/api/health")) {
        code=http.GET();
        if (code==200) {
            const int len=http.getSize();
            if (len>=0 && len<=4096) {
                const String body=http.getString();
                valid=body.length()==(size_t)len;
            }
        }
        http.end();
    }
    if (valid && tls.connected()) {
        w3_p19_catalog_live=true;
        w3_p22_tls_origin=w3_bridge_base_url();
        w3_p19_last_use_ms=millis();
    } else {
        w3_p19_catalog_close_locked("p32-home-prime-echec");
    }
    W3_LOG.printf("[W3 P32] HOME TLS prime code=%d alive=%d attempt=%u free=%u largest=%u\n",
        code,(int)w3_p19_catalog_live,(unsigned)tries,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    w3_p19_catalog_busy.store(false,std::memory_order_release);
    w3_http_serial_release();
    return false;
}

// P31: the existing catalogue socket can be the ONLY viable TLS connection
// during the automatic load / stable-pair preflight. Do not discard it just
// because the UI leaves HOME for the passive scale display. A strict 35s
// bound prevents indefinite retention when the tags/scale malfunction.
static bool w3_p31_auto_preflight_tls_hold() {
    static uint32_t loaded_since_ms=0;
    const auto& v=scale.state();
    const bool loaded=
        (v.online && v.valid && !v.fault &&
         ((isfinite(v.instant_g) && v.instant_g>=25.0f) ||
          (isfinite(v.weight_g) && v.weight_g>=25.0f))) ||
        nfc.left().tag().present || nfc.right().tag().present;
    if (demo_state!=D_HOME || !loaded || w3_u177_auto_started) {
        loaded_since_ms=0;
        return false;
    }
    if (!loaded_since_ms) loaded_since_ms=millis();
    if ((uint32_t)(millis()-loaded_since_ms)>35000UL) return false;
    return wifi_ok && bridge_ok && WiFi.status()==WL_CONNECTED &&
        w3_bridge_auth_configured() && w3_bridge_configured() &&
        w3_bridge_base_url().startsWith("https://") &&
        w3_p19_catalog_live && w3_p19_catalog_configured &&
        w3_p22_tls_origin==w3_bridge_base_url() &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        !nfc_session_owned && !nfc_bridge_session_active &&
        !dual_pending && !nfc_maintenance_scan_active &&
        !recycle_create.product_mode && !external_create.active &&
        !w3_m5_u177_cal_busy();
}

// P34: after returning from the product page, a verified automatic weighing
// session may remain latched for ~1.5s until the empty platform + no tags is
// confirmed. P22 rejects w3_u177_auto_started, which previously destroyed
// the ONLY authenticated TLS socket *before* the session rearmed. Preserve
// it briefly while the hardware is already unloaded and no write is active.
// This is socket retention ONLY: it grants no NFC/stock authority.
static bool w3_p34_home_unload_tls_hold() {
    static uint32_t hold_started_ms=0;
    const auto& v=scale.state();
    const bool physically_empty=v.online && v.valid && v.tare_ok && v.cal_ok &&
        !v.fault && isfinite(v.weight_g) &&
        v.weight_g < W3_U177_AUTO_EMPTY_G &&
        !nfc.left().tag().present && !nfc.right().tag().present;
    const bool transport_ok=wifi_ok && WiFi.status()==WL_CONNECTED &&
        w3_bridge_configured() && w3_bridge_auth_configured() &&
        w3_bridge_base_url().startsWith("https://") &&
        w3_p19_catalog_configured && w3_p19_catalog_live &&
        w3_p22_tls_origin==w3_bridge_base_url();
    const bool no_work=!nfc_session_owned && !nfc_bridge_session_active &&
        !dual_pending && !nfc_maintenance_scan_active &&
        !w3_p22_nfc_maintenance_active() && !w3_m5_u177_cal_busy() &&
        !recycle_create.product_mode && !external_create.active &&
        !w3_p13_running && !w3_p13_queued &&
        !w3_p13_done.load(std::memory_order_acquire) &&
        !w3_p19_catalog_busy.load(std::memory_order_acquire) &&
        weight_ack_queue.pending()==0;
    const bool candidate=demo_state==D_HOME && w3_u177_auto_started &&
        physically_empty && transport_ok && no_work &&
        !dest_waiting_for_unload();
    if (!candidate) { hold_started_ms=0; return false; }
    const uint32_t now=millis();
    if (!hold_started_ms) hold_started_ms=now;
    const bool allowed=w3_p34_unload_continuity(true,true,physically_empty,
        no_work,transport_ok,(uint32_t)(now-hold_started_ms),8000UL);
    if (allowed) {
        static uint32_t last_log=0;
        if (!last_log || (uint32_t)(now-last_log)>2000UL) {
            W3_LOG.println("[W3 P34] preserve TLS pendant rearmement U177 (sans HTTP neuf)");
            last_log=now;
        }
    }
    return allowed;
}

// P13 : pompage asynchrone, uniquement sur le thread HMI.
// Aucun pointeur String du snapshot n'est utilise tant que le worker travaille.
static void w3_p13_service() {
    if (demo_state==D_WAIT_CONFIRM) w3_p20_product_ui_seen=true;
    // P19: ne pas garder un socket TLS en memoire lorsque l'UI produit est
    // fermee, que le Wi-Fi tombe, ou apres une longue inactivite du formulaire.
    // Attendre la sortie effective du worker one-shot avant toute fermeture.
    if (!w3_p13_running && !w3_p13_done.load(std::memory_order_acquire) &&
        (!w3_p14_last_done_ms || (uint32_t)(millis()-w3_p14_last_done_ms)>=150UL) &&
        (demo_state!=D_WAIT_CONFIRM || WiFi.status()!=WL_CONNECTED)) {
        // The 45 s idle close broke recovery: at that point largest internal
        // was ~7 KiB, so a new TLS session could not be negotiated. While the
        // form remains open, health uses the existing socket instead.
        // P22: free UI-owned strings/cache FIRST, preserving the already
        // verified connection when HOME is an idle, read-only context.
        // Closing TLS here stranded the Station at largest=23540 < 26000,
        // even though 69 KiB total internal heap were free after cleanup.
        const bool home_tls=w3_p22_home_keepalive_allowed(w3_bg_is_shared());
        const bool nfc_tools_tls=w3_p24_foreground_keepalive_allowed();
        const bool auto_preflight_tls=w3_p31_auto_preflight_tls_hold();
        const bool p34_unload_tls=w3_p34_home_unload_tls_hold();
        if (demo_state==D_HOME && w3_p20_product_ui_seen &&
            !nfc_session_owned && !dual_pending &&
            !recycle_create.product_mode && !external_create.active) {
            w3_p20_release_product_ui_buffers();
            w3_p21_initial_facets_clear();
            w3_p20_product_ui_seen=false;
            if (home_tls) {
                W3_LOG.printf("[W3 P22] HOME TLS lecture seule conservee int_free=%u largest=%u\n",
                    (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                    (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            }
        }
        if (!home_tls && !nfc_tools_tls && !auto_preflight_tls &&
            !p34_unload_tls)
            w3_p19_catalog_close_if_idle("fin-ui/wifi/priorite");
    }
    if (w3_p13_running && w3_p13_done.load(std::memory_order_acquire)) {
        w3_p13_running=false;
        w3_p14_last_done_ms=millis();
        w3_p13_done.store(false,std::memory_order_relaxed);
        const bool current=w3_p13_running_generation==w3_p13_generation;
        W3_LOG.printf("[W3 P14] resultat #%lu HTTP=%d valid=%d courant=%d duree=%lums\n",
            (unsigned long)w3_p13_running_generation,w3_p13_http_code,
            w3_p13_fetch_ok,current,(unsigned long)w3_p13_fetch_ms);
        // Une autre selection ou une fermeture de page invalide ce resultat.
        if (current && demo_state==D_WAIT_CONFIRM && !w3_p13_queued) {
            const bool ok=w3_p13_fetch_ok && w3_p13_catalog;
            if (ok) {
                // Une restauration du cache initial ne prouve pas que le
                // Bridge accepte encore les choix courants. Fail-closed :
                // la preparation/creation reste bloquee tant qu'un filtre
                // en ligne n'a pas ete confirme par le Bridge.
                w3_p15_latest_filter_valid=!w3_p17_used_catalog_cache;
                w3_p15_retry_pending=false;
                w3_p15_retry_attempts=0;
                w3_p12_catalog_retry_needed=false;
                if (w3_p13_running_context!=W3_P13_INITIAL)
                    w3_p21_park_initial_before_filter();
                w3_p13_apply_snapshot(*w3_p13_catalog,w3_p13_running_reset_core);
                if (w3_p13_running_context==W3_P13_INITIAL) {
                    // This initial response may be online or local fallback;
                    // either way it is NEVER enough to arm creation after Reset.
                    w3_p21_initial_facets_in_ui=true;
                    w3_p21_initial_facets_parked=false;
                }
                // IMPORTANT : anciennes chaines sorties de l'UI via std::swap.
                w3_p17_clear_stale_snapshot();
                product_loading=false;
                product_update_message(true);
                if (w3_p17_used_catalog_cache)
                    product_message="Catalogue local restaure - connexion necessaire pour valider";
                W3_LOG.printf("[W3 P15] catalogue VALIDE, choix conserves "
                              "brand=%d material=%d color=%d\n",
                    (int)product_brand.length(),(int)product_material.length(),
                    (int)product_color.length());
            } else {
                // Une analyse partielle ne doit pas conserver des String obsoletes.
                w3_p17_clear_stale_snapshot();
                w3_p15_catalog_failed("GET/parse",
                    w3_p13_http_code<0 || w3_p13_http_code>=500);
            }
            if (ok && w3_p13_running_context==W3_P13_RECYCLE) {
                bool auto_core=product_apply_recycle_core_hint();
                product_message=auto_core
                    ? String("Informations reprises de la bobine #")+String(recycle_create.old_spool_id)+" - modifiables"
                    : String("Produit repris de la bobine #")+String(recycle_create.old_spool_id)+" - choisir/verifier la bobine";
            } else if (ok && w3_p13_running_context==W3_P13_EXTERNAL) {
                bool auto_core=product_apply_external_core_hint();
                product_message=String("Tag ")+external_create.protocol+
                    (auto_core ? " lu en lecture seule - produit et tare pre-remplis, confirmer"
                               : " lu en lecture seule - choisir la bobine puis confirmer");
            }
            if (ok) ui_product();
            if (ok && w3_p13_running_context==W3_P13_FAVORITE) {
                // Reouvrir le meme champ sur son nouveau catalogue,
                // sans reutiliser les anciens pointeurs String du selecteur.
                if (w3_p13_favorite_kind!=PRODUCT_SELECTOR_NONE)
                    product_show_selector(w3_p13_favorite_kind,
                        product_selector_title(w3_p13_favorite_kind));
                w3_p13_favorite_kind=PRODUCT_SELECTOR_NONE;
            }
            W3_LOG.printf("[W3 BENCH-P15] catalogue %s t=%lums marques=%d matieres=%d couleurs=%d cores=%d\n",
                ok ? "VALIDE" : "CACHE",
                (unsigned long)(millis()-w3_p13_started_ms),product_brand_count,
                product_material_count,product_color_count,product_core_count);
        }
    }
    // P15 : reessais limites. Aucun Reset automatique destructif.
    // Les choix restent visibles et les boutons redeviennent actifs entre deux essais.
    if (w3_p15_retry_pending && !w3_p13_running && !w3_p13_queued &&
        demo_state==D_WAIT_CONFIRM && wifi_ok && bridge_ok &&
        (int32_t)(millis()-w3_p15_retry_at_ms)>=0) {
        w3_p15_retry_pending=false;
        ++w3_p15_retry_attempts;
        W3_LOG.printf("[W3 P15] retry #%u contexte=%u (sans Reset)\n",
            (unsigned)w3_p15_retry_attempts,(unsigned)w3_p13_queued_context);
        w3_p13_queue(w3_p13_queued_context,w3_p13_queued_reset_core,true);
        product_message="Nouvel essai catalogue, choix conserves...";
        ui_product();
    }
    if (!w3_p13_queued || w3_p13_running) return;
    // Let the IDLE task reclaim a worker which just called vTaskDelete.
    if (w3_p14_last_done_ms &&
        (uint32_t)(millis()-w3_p14_last_done_ms)<150UL) return;
    if (demo_state!=D_WAIT_CONFIRM) {
        w3_p13_queued=false;
        product_loading=false;
        return;
    }
    const bool can_restore_initial=(w3_p13_queued_context==W3_P13_INITIAL &&
        w3_p17_full_catalog_len>0);
    if ((!wifi_ok || !bridge_ok || !w3_bridge_configured()) && !can_restore_initial) {
        w3_p13_queued=false;
        w3_p15_catalog_failed("Bridge hors ligne",true);
        W3_LOG.println("[W3 P15] report : Wi-Fi/Bridge hors ligne");
        return;
    }
    // Ne jamais concurrencer le vieux worker idle : demande d'arret non bloquante.
    if (w3_bg_active()) {
        w3_bg_stop_async();
        w3_p3_stop_announced=true;
        if (!w3_p13_last_stop_log_ms ||
            (uint32_t)(millis()-w3_p13_last_stop_log_ms)>=1000UL) {
            w3_p13_last_stop_log_ms=millis();
            W3_LOG.println("[W3 P13] attente worker idle (sans bloquer UI)");
        }
        return;
    }
    if (!w3_p13_catalog) {
        void* storage=heap_caps_malloc(sizeof(W3P13Catalog),
                            MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if (storage) w3_p13_catalog=new (storage) W3P13Catalog();
        W3_LOG.printf("[W3 P13] snapshot PSRAM=%d taille=%u\n",
            w3_p13_catalog!=nullptr,(unsigned)sizeof(W3P13Catalog));
    }
    if (!w3_p13_catalog) {
        w3_p13_queued=false;
        w3_p15_catalog_failed("snapshot PSRAM",false);
        return;
    }
    w3_p13_running_generation=w3_p13_generation;
    w3_p13_running_context=w3_p13_queued_context;
    w3_p13_running_reset_core=w3_p13_queued_reset_core;
    w3_p13_worker_url=w3_p13_queued_url;
    // Capturer le Bearer sur app_task : NVS/Preferences jamais lues par le worker.
    w3_p13_worker_token=w3_bridge_auth_token_snapshot();
    w3_p13_queued=false;
    w3_p13_fetch_ok=false;
    w3_p13_done.store(false,std::memory_order_relaxed);
    w3_p13_started_ms=millis();
    TaskHandle_t worker=nullptr;
    // P14: P13 had only ~65 KiB internal free when the new 12 KiB stack
    // existed, then failed HTTP GET (-1) within 11 ms. Keep TLS heap internal,
    // but move this READ-ONLY HTTP + JSON task's stack into SPIRAM.
    // Never perform NVS/flash writes from this task: external task stacks
    // cannot safely run across flash cache-disabled operations.
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
    const bool psram_stack=true;
    const BaseType_t rc=xTaskCreatePinnedToCoreWithCaps(
        w3_p13_worker,"w3_catalog_p14",12288,nullptr,1,&worker,1,
        MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
#else
    // Core builds without external-stack support retain safe internal stacks.
    // This path is diagnosed in the logs rather than assuming PSRAM works.
    const bool psram_stack=false;
    const BaseType_t rc=xTaskCreatePinnedToCore(
        w3_p13_worker,"w3_catalog_p14",10240,nullptr,1,&worker,1);
#endif
    W3_LOG.printf("[W3 P14] worker stack=%s rc=%d int_free=%u largest=%u\n",
        psram_stack ? "PSRAM-12288" : "INTERNE-10240", (int)rc,
        (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
        (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    if (rc!=pdPASS) {
        w3_p15_catalog_failed("creation worker",false);
        W3_LOG.println("[W3 P15] ERREUR creation worker catalogue");
        return;
    }
    w3_p13_running=true;
    W3_LOG.printf("[W3 P14] worker lance #%lu (core 1)\n",
        (unsigned long)w3_p13_running_generation);
}

static void product_apply_choice(int index) {
    ProductSelectorKind kind = product_selector;
    product_selector = PRODUCT_SELECTOR_NONE;

    lvgl_port_lock(-1);
    w3v03_ui_close_product_selector();
    lvgl_port_unlock();

    if (kind == PRODUCT_SELECTOR_BRAND) {
        if (index < 0 || index >= product_brand_count) return;
        product_brand = product_brands[index];
        product_refresh_facets("Filtrage par marque...");
        return;
    }

    if (kind == PRODUCT_SELECTOR_MATERIAL) {
        if (index < 0 || index >= product_material_count) return;
        product_material = product_materials[index];
        product_refresh_facets("Filtrage par matiere...");
        return;
    }

    if (kind == PRODUCT_SELECTOR_SUBTYPE) {
        if (index < 0 || index >= product_subtype_count) return;
        product_subtype = product_subtypes[index];
        product_refresh_facets("Filtrage par gamme...");
        return;
    }

    if (kind == PRODUCT_SELECTOR_COLOR) {
        if (index==product_color_prev_choice_idx || index==product_color_next_choice_idx) {
            const bool forward=index==product_color_next_choice_idx;
            const int desired=forward ? product_color_page_offset+W3_P27_COLOR_PAGE_SIZE :
                                        max(0,product_color_page_offset-W3_P27_COLOR_PAGE_SIZE);
            if (desired<0 || desired>=product_color_total || desired==product_color_page_offset)
                return;
            product_color_page_offset=desired;
            w3_p13_favorite_kind=PRODUCT_SELECTOR_COLOR; // Reopen selector after verified response.
            product_message="Chargement page couleurs depuis Bambuddy...";
            ui_product();
            w3_p13_queue(W3_P13_FAVORITE,false);
            return;
        }
        if (index < 0 || index >= product_color_count) return;
        product_color = product_colors[index].name;
        product_color_hex = product_colors[index].hex;
        product_refresh_facets("Filtrage par couleur...");
        return;
    }

    if (kind == PRODUCT_SELECTOR_CORE) {
        if (index < 0 || index >= product_core_count) return;
        product_core = product_cores[index].name;
        product_core_catalog_id = product_cores[index].id;
        product_core_catalog_weight_g = product_cores[index].weight_g;
        product_core_weight_g = product_core_catalog_weight_g;
        product_message = product_preparation_mode
            ? "Pret : creer sans peser ou poser la bobine"
            : "Produit pret a confirmer";
        product_ready = (
            w3_p15_latest_filter_valid &&
            (product_preparation_mode || demo_weight > 20) &&
            product_brand.length() &&
            product_material.length() &&
            product_color.length() &&
            product_core.length() &&
            product_core_catalog_id > 0
        );
        ui_product();
        return;
    }
}

static void product_adjust_weight(int delta_g) {
    if (!product_core.length()) return;

    long next = (long)product_core_weight_g + delta_g;
    if (next < 0) next = 0;
    if (next > 5000) next = 5000;

    product_core_weight_g = (int)next;
    product_message = (
        product_core_weight_g == product_core_catalog_weight_g
    )
        ? "Poids bobine = valeur catalogue"
        : "Poids bobine modifie pour cette bobine uniquement";

    product_ready = (
        w3_p15_latest_filter_valid &&
        !product_preparation_mode &&
        demo_weight > 20 &&
        product_brand.length() &&
        product_material.length() &&
        product_color.length() &&
        product_core.length() &&
        product_core_catalog_id > 0
    );

    ui_product();
}

static void product_reset_weight_override() {
    if (!product_core.length()) return;
    product_core_weight_g = product_core_catalog_weight_g;
    product_message = "Poids bobine reinitialise a la valeur catalogue";
    ui_product();
}

// Parse a background result only on app_task, without HTTP or LVGL on worker.
static void w3_p_apply_sync_status(int code, const String& body) {
    if (code == 200) {

        health_protocol_version = extract_json_int(
            body,
            "protocol_version"
        );

        health_pending_weight_states = extract_json_int(
            body,
            "pending_weight_states"
        );

        health_registered_devices = extract_json_int(
            body,
            "registered_devices"
        );

        health_uid_cache_revision = extract_json_int(
            body,
            "uid_cache_revision"
        );

        health_uid_cache_entries = extract_json_int(
            body,
            "uid_cache_entries"
        );

        bool found = false;
        health_bambuddy_writes_enabled = extract_json_bool(
            body,
            "bambuddy_writes_enabled",
            &found
        );
health_known = found;
        ui_health();

        const String log_state = String(health_protocol_version) + ":" + health_pending_weight_states + ":" + health_registered_devices + ":" + health_uid_cache_entries + ":" + health_uid_cache_revision + ":" + health_bambuddy_writes_enabled;
        static String last_log_state;
        if (log_state != last_log_state) {
        last_log_state = log_state;
        W3_LOG.print("[W3 HMI] Sync v=");
        W3_LOG.print(health_protocol_version);
        W3_LOG.print(" pending=");
        W3_LOG.print(health_pending_weight_states);
        W3_LOG.print(" devices=");
        W3_LOG.print(health_registered_devices);
        W3_LOG.print(" uid=");
        W3_LOG.print(health_uid_cache_entries);
        W3_LOG.print(" rev=");
        W3_LOG.print(health_uid_cache_revision);
        W3_LOG.print(" bambuddy_writes=");
        W3_LOG.println(health_bambuddy_writes_enabled ? "true" : "false");
        }
    } else {
        health_known = false;
        ui_health();

        W3_LOG.print("[W3 HMI] Sync status HTTP ");
        W3_LOG.println(code);
    }

}

static void check_sync_status_if_due() {
    uint32_t now = millis();

    if (!wifi_ok || !bridge_ok) {
        if (health_known) {
            health_known = false;
            ui_health();
        }
        return;
    }

    if (
        last_sync_status_check != 0 &&
        now - last_sync_status_check < 5000
    ) {
        return;
    }

    last_sync_status_check = now;

    W3SerialHTTPClient http;
    http.setConnectTimeout(350);
    http.setTimeout(1200);

    if (!w3_bridge_http_begin(http, W3_BRIDGE_SYNC_STATUS_URL)) {
        health_known = false;
        ui_health();
        return;
    }
    int code = W3_AUTH_GET(http);

    const String body = code == 200 ? http.getString() : String();
    http.end();
    w3_p_apply_sync_status(code, body);
}

static void reset_demo();

static void w3_p_dual_apply_response(int code, const String& body) {
    const uint32_t now = millis();
    if (code == 200) {

        bool pending =
            body.indexOf("\"pending\":true") >= 0 ||
            body.indexOf("\"pending\": true") >= 0;

        int spool_id = extract_json_int(body, "spool_id");
        int required_tags = extract_json_int(
    body,
    "required_tags"
);

if (required_tags != 1 && required_tags != 2) {
    required_tags = 2;
}

        // WYLYN3D_EXISTING_SPOOL_PENDING_GRACE_V1
        // queue-nfc-write cree la session locale avant que le pending Bambuddy
        // soit necessairement visible. Un pending=false dans cette fenetre
        // n'annule donc pas l'ecran d'encodage. Des que le serveur confirme
        // pending=true, le polling redevient immediatement autoritaire.
        if (existing_spool_waiting_pending) {
            if (pending) {
                if (spool_id == existing_spool_waiting_spool_id) {
                    W3_LOG.printf(
                        "[W3 EXISTING-SPOOL] session #%d confirmee par dual/status\n",
                        spool_id
                    );
                } else {
                    W3_LOG.printf(
                        "[W3 EXISTING-SPOOL] session attendue #%d mais Bridge annonce #%d\n",
                        existing_spool_waiting_spool_id,
                        spool_id
                    );
                }

                existing_spool_waiting_pending = false;
                existing_spool_waiting_spool_id = 0;
                existing_spool_pending_grace_until_ms = 0;
                existing_spool_pending_wait_logged = false;
            } else if (
                existing_spool_pending_grace_until_ms != 0 &&
                (int32_t)(
                    existing_spool_pending_grace_until_ms - now
                ) > 0
            ) {
                if (!existing_spool_pending_wait_logged) {
                    W3_LOG.printf(
                        "[W3 EXISTING-SPOOL] pending=false transitoire ignore pour spool #%d\n",
                        existing_spool_waiting_spool_id
                    );
                    existing_spool_pending_wait_logged = true;
                }

                return;
            } else {
                W3_LOG.printf(
                    "[W3 EXISTING-SPOOL] confirmation pending expiree pour spool #%d\n",
                    existing_spool_waiting_spool_id
                );
                existing_spool_waiting_pending = false;
                existing_spool_waiting_spool_id = 0;
                existing_spool_pending_grace_until_ms = 0;
                existing_spool_pending_wait_logged = false;
            }
        }

        bool left_found = false;
        bool right_found = false;

        bool left_verified = extract_json_bool(
            body,
            "left_verified",
            &left_found
        );

        bool right_verified = extract_json_bool(
            body,
            "right_verified",
            &right_found
        );

        bool completed_found = false;
        bool completed = extract_json_bool(
            body,
            "completed",
            &completed_found
        );

        String phase = extract_json_string(body, "phase");
        String error = extract_json_string(body, "error");

        const bool old_dual_status_known = dual_status_known;
        const bool old_dual_pending = dual_pending;
        const int old_dual_spool_id = dual_spool_id;
        const int old_dual_required_tags =
            dual_required_tags;
        const bool old_dual_left_known = dual_left_known;
        const bool old_dual_left_verified = dual_left_verified;
        const bool old_dual_right_known = dual_right_known;
        const bool old_dual_right_verified = dual_right_verified;

        dual_status_known = true;
        dual_pending = pending;
        dual_spool_id = spool_id;
        dual_required_tags = required_tags;
        if (nfc_cancel_dialog_open && (!pending ||
            nfc_cancel_dialog_spool_id != spool_id)) {
            W3_LOG.println("[W3 NFC-CANCEL] session a change pendant dialogue");
            nfc_cancel_dialog_open = false;
            nfc_cancel_dialog_spool_id = 0;
            lvgl_port_lock(-1);
            w3v03_ui_close_nfc_notice();
            lvgl_port_unlock();
            // Une session peut aussi etre devenue COMPLETE entre deux pollings.
            // Ne pas interpreter une ecriture terminee comme une annulation.
            if (nfc_session_owned && !nfc_session_completed &&
                !(completed_found && completed)) {
                nfc_bridge_reset_session();
                reset_demo();
                return;
            }
        }
        dual_left_known = left_found;
        dual_left_verified = left_verified;
        dual_right_known = right_found;
        dual_right_verified = right_verified;

        const bool dual_visual_state_changed =
    old_dual_pending != dual_pending ||
    old_dual_spool_id != dual_spool_id ||
    old_dual_required_tags != dual_required_tags ||
    old_dual_left_known != dual_left_known ||
    old_dual_left_verified != dual_left_verified ||
    old_dual_right_known != dual_right_known ||
    old_dual_right_verified != dual_right_verified;
        if (nfc_session_owned) {
            if (pending) nfc_session_seen_pending = true;

            const bool physically_completed =
                completed_found && completed;

            // Les deux lecteurs sont actifs sans ordre impose. Le premier essai
            // reel a montre que le tag droit pouvait etre valide avant le tag
            // gauche : l'interface doit refleter chaque preuve physique au lieu
            // de simuler une sequence gauche -> droite.
            const int next_left_ui_state =
                (left_found && left_verified) ? 2 : 1;
            const int next_right_ui_state =
                (right_found && right_verified) ? 2 : 1;

            if (
                next_left_ui_state != nfc_session_left_ui_state ||
                next_right_ui_state != nfc_session_right_ui_state
            ) {
                nfc_session_left_ui_state = next_left_ui_state;
                nfc_session_right_ui_state = next_right_ui_state;
                ui_encoding(next_left_ui_state, next_right_ui_state);
            }

            if (physically_completed) {
                if (!nfc_session_completed) {
                    nfc_session_completed = true;
                    demo_state = D_DONE;
                    state_started = now;
                }
            } else if (left_found && left_verified) {
                demo_state = D_RIGHT_WRITE;
            } else {
                demo_state = D_LEFT_WRITE;
            }

            static String last_session_phase;
            static String last_session_error;
            if (!physically_completed && (phase != last_session_phase || error != last_session_error)) {
                last_session_phase = phase;
                last_session_error = error;
                if (error.length()) {
                    W3_LOG.print("[W3 HMI] Session NFC : ");
                    W3_LOG.println(error);
                } else if (phase.length()) {
                    W3_LOG.print("[W3 HMI] Session NFC phase=");
                    W3_LOG.println(phase);
                }
            }
        }

        // Une session armee depuis le Bridge est prioritaire sur un parcours
        // local qui n'a encore cree aucune bobine. Cela evite qu'un ancien
        // appui "Nouvelle bobine" laisse l'ecran bloque en pesee alors qu'un
        // write_tag externe est deja actif.
        if (dual_pending && !nfc_session_owned) {
            if (!live_session_screen) {
                manual_health_screen = false;
                manual_scale_screen = false;
                offline_alert_screen = false;

                // Abandonne uniquement le parcours UI local non engage.
                demo_state = D_HOME;
                demo_weight = 0;
                nfc_session_stable_since_ms = 0;
                product_selector = PRODUCT_SELECTOR_NONE;

                // Ne jamais rejouer un appui tactile qui attendait pendant
                // une transaction synchrone.
                lvgl_port_lock(-1);
                w3v03_ui_clear_action();
                lvgl_port_unlock();

                ui_live_session();
                live_session_screen = true;
            } else if (dual_visual_state_changed) {
                // Ne redessiner que lorsque l'etat LEFT/RIGHT change.
                ui_live_session();
            }
        } else if (
            !dual_pending &&
            live_session_screen &&
            !nfc_session_owned
        ) {
            live_session_screen = false;
            reset_demo();
        } else if (
            demo_state == D_HOME &&
            !live_session_screen
        ) {
            ui_bridge_session(
                dual_status_known,
                dual_pending,
                dual_spool_id
            );
        }

        if (!old_dual_status_known || dual_visual_state_changed) {
            W3_LOG.print("[W3 HMI] Dual status pending=");
            W3_LOG.print(dual_pending ? "true" : "false");
            W3_LOG.print(" spool_id=");
            W3_LOG.print(dual_spool_id);
            W3_LOG.print(" left=");
            if (!dual_left_known) W3_LOG.print("?");
            else W3_LOG.print(dual_left_verified ? "OK" : "WAIT");
            W3_LOG.print(" right=");
            if (!dual_right_known) W3_LOG.print("?");
            else W3_LOG.print(dual_right_verified ? "OK" : "WAIT");
            W3_LOG.println();
        }
    } else {
        // Un timeout / HTTP -1 n'est pas un pending=false. Garder la derniere
        // session connue et laisser le prochain poll la confirmer. Cela evite
        // aussi de couper le scan NFC sur une simple perte de paquet.
        dual_status_known = false;

        if (!dual_pending && !live_session_screen && !nfc_session_owned) {
            ui_bridge_session(false, false, 0);
        }

        W3_LOG.print("[W3 HMI] Dual status HTTP ");
        W3_LOG.println(code);
    }

}

static void check_dual_status_if_due() {
    uint32_t now = millis();

    if (!wifi_ok || !bridge_ok) {
        // Une perte reseau n'est PAS une preuve que la session NFC a disparu.
        // Conserver l'etat local evite les bascules Encodage <-> Station prete.
        // Toute ecriture reste protegee : sans Bridge, aucun write-job valide
        // ne peut etre obtenu.
        dual_status_known = false;

        if (!dual_pending && !live_session_screen && !nfc_session_owned) {
            ui_bridge_session(false, false, 0);
        }
        return;
    }

    // Au repos, 2 s suffisent pour detecter rapidement une session armee
    // depuis le Bridge. Pendant une session, suivre les validations a 250 ms.
    const uint32_t interval_ms = (nfc_session_owned || dual_pending) ? 250 : 2000;
    if (
        last_dual_status_check != 0 &&
        now - last_dual_status_check < interval_ms
    ) {
        return;
    }

    last_dual_status_check = now;

    W3SerialHTTPClient http;
    http.setConnectTimeout(350);
    http.setTimeout(1200);

    String status_url = W3_BRIDGE_DUAL_STATUS_URL;
    if (nfc_session_owned && nfc_session_spool_id > 0) {
        status_url = w3_bridge_base_url() + "/api/station/nfc/session-status/" + String(nfc_session_spool_id);
    }

    if (!w3_bridge_http_begin(http, status_url)) {
        dual_status_known = false;
        if (!dual_pending && !live_session_screen && !nfc_session_owned) {
            ui_bridge_session(false, false, 0);
        }
        return;
    }
    int code = W3_AUTH_GET(http);

    const String body = code == 200 ? http.getString() : String();
    http.end();
    w3_p_dual_apply_response(code, body);
}

static void reset_demo() {
    ++w3_p13_generation; // tout resultat catalogue en vol devient perime
    w3_p15_retry_pending=false;
    w3_p15_latest_filter_valid=false;
    w3_p13_queued=false;
    auto_scale_opened = false;
    // Une recharge refusee/annulee ne doit jamais redevenir une mise a jour
    // silencieuse de l'ancienne bobine tant que la meme paire reste posee.
    recycle_create.offer_active = false;
    recycle_create.product_mode = false;
    external_create = W3ExternalReadOnlyCreateState();
    lvgl_port_lock(-1);
    w3v03_ui_set_done_external(false, nullptr);
    lvgl_port_unlock();

    manual_health_screen = false;
    manual_scale_screen = false;
    offline_alert_screen = false;
    offline_saved_screen = false;
    nfc_dirty_screen = false;
    nfc_dirty_selected_index = -1;
    nfc_dirty_left_done = false;
    nfc_dirty_right_done = false;
    nfc_dirty_refused = false;
    demo_state = D_HOME;
    demo_weight = 0;
    product_preparation_mode = false;
    product_preparation_stable_since_ms = 0;
    w3_p21_nominal_weight_g = 1000;
    w3_p21_commit_ambiguous = false;
    nfc_session_spool_id = 0;
    nfc_session_owned = false;
    nfc_session_completed = false;
    nfc_session_seen_pending = false;
    nfc_session_stable_since_ms = 0;
    nfc_session_left_ui_state = -1;
    nfc_session_right_ui_state = -1;
    product_selector = PRODUCT_SELECTOR_NONE;
    state_started = millis();

    ui_stage(W3V03_STAGE_HOME);
    ui_bridge_session(
        dual_status_known,
        dual_pending,
        dual_spool_id
    );
    ui_health();
}

static void start_demo() {
    w3_p6_create_opened_ms = millis();
    w3_p6_create_confirm_ms = 0;
    w3_p6_create_done_logged = false;
    W3_LOG.println("[W3 BENCH-P6] creation UI ouverte (debut parcours)");
    auto_scale_opened = false;
    // Un parcours lance depuis Balance ne doit pas etre rattrape par
    // l'ouverture automatique, ni conserver l'etat calibration du menu.
    auto_scale_disarm();
    manual_scale_screen = false;
    external_create = W3ExternalReadOnlyCreateState();
    lvgl_port_lock(-1);
    w3v03_ui_set_done_external(false, nullptr);
    lvgl_port_unlock();
    demo_weight = 0;
    nfc_session_spool_id = 0;
    nfc_session_owned = false;
    nfc_session_completed = false;
    nfc_session_seen_pending = false;
    nfc_session_stable_since_ms = 0;
    nfc_session_left_ui_state = -1;
    nfc_session_right_ui_state = -1;
    product_preparation_stable_since_ms = 0;
    w3_p21_nominal_weight_g = 1000;
    w3_p21_commit_ambiguous = false;
    state_started = millis();

    const w3::ScaleState& scale_state = scale.state();
    const bool weight_present = (
        scale_state.online &&
        scale_state.valid &&
        !scale_state.fault &&
        scale_state.weight_g > 20.0f
    );

    if (weight_present) {
        product_preparation_mode = false;
        demo_state = D_WEIGHT_RAMP;
        ui_stage(W3V03_STAGE_WEIGHT);
        ui_weight((int)lroundf(scale_state.weight_g), scale_state.stable);
        return;
    }

    // Sans bobine, on ouvre directement le catalogue. Cela permet de prÃ©parer
    // les favoris avant l'arrivÃ©e d'une bobine. La crÃ©ation reste dÃ©sactivÃ©e
    // jusqu'Ã  acquisition d'un poids rÃ©el stable.
    product_preparation_mode = true;
    demo_state = D_WAIT_CONFIRM;
    ui_stage(W3V03_STAGE_PRODUCT);
    product_load_initial();
    W3_LOG.println("[W3 HMI] Produit: mode preparation sans pesee");
}


static bool recycle_handle_offer_action(W3V03Action action) {
    if (!recycle_create.offer_active)
        return false;

    if (action != W3V03_ACTION_RECYCLE_TAGS &&
        action != W3V03_ACTION_NFC_DISMISS) {
        return false;
    }

    if (action == W3V03_ACTION_NFC_DISMISS) {
        recycle_create.offer_active = false;
        recycle_create.product_mode = false;
        lvgl_port_lock(-1);
        w3v03_ui_close_nfc_notice();
        lvgl_port_unlock();
        W3_LOG.println(
            "[W3 RECYCLE] proposition annulee -> poids bloque jusqu'au retrait"
        );
        return true;
    }

    // V1.8.35 : les tags peuvent etre hors champ pendant l'utilisation de l'ecran.
    // Les UID ont ete figes lors de la detection de recharge. Une paire PRESENTE
    // doit toujours correspondre, mais l'absence des tags n'annule plus le flux.
    const String current_pair = station_pair_key();
    if (current_pair.length() && current_pair != recycle_create.pair) {
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_notice(
            "Une autre paire NFC est presente. Replacer les deux tags d'origine ou les retirer.",
            false
        );
        lvgl_port_unlock();
        return true;
    }
    if (!current_pair.length()) {
        W3_LOG.println(
            "[W3 RECYCLE] tags hors champ -> poursuite avec les UID memorises"
        );
    }

    recycle_create.offer_active = false;
    recycle_create.product_mode = true;
    product_preparation_mode = false;
    product_preparation_stable_since_ms = 0;
    demo_weight = recycle_create.gross_weight_g;
    demo_state = D_WAIT_CONFIRM;
    state_started = millis();
    product_selector = PRODUCT_SELECTOR_NONE;
    product_loading = true;
    product_ready = false;
    product_message = "Recharge detectee : choisir le nouveau produit";

    manual_health_screen = false;
    manual_scale_screen = false;
    offline_alert_screen = false;
    live_session_screen = false;

    lvgl_port_lock(-1);
    w3v03_ui_close_nfc_notice();
    w3v03_ui_set_stage(W3V03_STAGE_PRODUCT);
    lvgl_port_unlock();

    ui_product();
    product_load_recycle_prefill();

    W3_LOG.printf(
        "[W3 RECYCLE] selection produit pre-remplie pour ancienne bobine #%d\n",
        recycle_create.old_spool_id
    );
    return true;
}

static void begin_recycle_encoding() {
    w3_backup_last_nfc_hint = w3backup::NfcAssociationHint{};
    if (!wifi_ok || !bridge_ok) {
        product_message = "Bridge indisponible : recyclage impossible";
        ui_product();
        return;
    }

    const w3::ScaleState& scale_state = scale.state();
    if (!scale_state.online || !scale_state.valid || !scale_state.stable) {
        product_message = "La pesee n'est plus stable : replacer la bobine";
        ui_product();
        return;
    }

    // Meme regle qu'au popup : tags absents = autorise, autre paire = refus.
    // L'ecriture physique ne commencera qu'apres presentation des UID memorises
    // sur l'ecran d'encodage.
    const String current_pair = station_pair_key();
    if (current_pair.length() && current_pair != recycle_create.pair) {
        product_message = "Une autre paire NFC est presente : retirer ces tags";
        ui_product();
        return;
    }
    if (!current_pair.length()) {
        W3_LOG.println(
            "[W3 RECYCLE] confirmation sans tags -> encodage attendra leur retour"
        );
    }

    // La confirmation finale utilise le poids stable reel du moment.
    demo_weight = max(0, (int)lroundf(scale_state.weight_g));

    product_loading = true;
    product_message = "Creation de la nouvelle bobine et preparation du recyclage...";
    ui_product();

    String payload;
    payload.reserve(520);
    payload = "{\"left_uid\":\"" + json_escape(recycle_create.left_uid) +
        "\",\"right_uid\":\"" + json_escape(recycle_create.right_uid) +
        "\",\"spool\":{";
    payload += "\"material\":\"" + json_escape(product_material) + "\",";
    payload += "\"subtype\":\"" + json_escape(product_subtype) + "\",";
    payload += "\"color_name\":\"" + json_escape(product_color) + "\",";
    payload += "\"rgba\":\"" + json_escape(product_color_hex) + "\",";
    payload += "\"brand\":\"" + json_escape(product_brand) + "\",";
    payload += "\"label_weight\":" + String(recycle_create.nominal_weight_g) + ",";
    payload += "\"core_weight\":" + String(product_core_weight_g) + ",";
    payload += "\"use_station_weight\":false,";
    payload += "\"gross_weight_g\":" + String(demo_weight);
    payload += "}}";

    W3SerialHTTPClient http;
    http.setConnectTimeout(1000);
    http.setTimeout(20000);

    const String url =
        w3_bridge_base_url() +
        "/api/spool/recycle-create";

    if (!w3_bridge_http_begin(http, url)) {
        product_loading = false;
        product_message = "Connexion au Bridge impossible";
        ui_product();
        return;
    }

    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = http.getString();
    http.end();

    W3_LOG.printf(
        "[W3 RECYCLE] recycle-create HTTP %d body=%s\n",
        code,
        body.c_str()
    );

    if (code < 200 || code >= 300) {
        product_loading = false;
        const String detail = extract_json_string(body, "detail");
        product_message = detail.length()
            ? detail
            : String("Recyclage refuse (HTTP ") + String(code) + ")";
        ui_product();
        return;
    }

    const String status = extract_json_string(body, "status");
    const int spool_id = extract_json_int(body, "spool_id");
    if (status != "ready" || spool_id <= 0) {
        product_loading = false;
        product_message = "Reponse recycle-create invalide : verifier le Bridge";
        ui_product();
        return;
    }

    product_loading = false;
    nfc_session_spool_id = spool_id;
    nfc_session_owned = true;
    nfc_session_completed = false;
    nfc_session_seen_pending = false;
    nfc_session_left_ui_state = 1;
    nfc_session_right_ui_state = 1;
    last_dual_status_check = 0;
    demo_state = D_LEFT_WRITE;
    state_started = millis();

    recycle_create = W3RecycleCreateState();

    ui_stage(W3V03_STAGE_ENCODING);
    ui_encoding(1, 1);

    W3_LOG.printf(
        "[W3 RECYCLE] session NFC armee pour nouvelle bobine #%d\n",
        nfc_session_spool_id
    );
}

static void begin_external_readonly_create() {
    w3_backup_last_nfc_hint = w3backup::NfcAssociationHint{};
    if (!external_create.active) return;

    if (!wifi_ok || !bridge_ok) {
        product_message = "Bridge indisponible : creation impossible";
        ui_product();
        return;
    }

    const w3::ScaleState& scale_state = scale.state();
    if (!scale_state.online || !scale_state.valid || !scale_state.stable ||
        scale_state.fault || scale_state.weight_g <= 20.0f) {
        product_message = "La pesee reelle n'est plus stable : recommencer";
        ui_product();
        return;
    }

    demo_weight = max(0, (int)lroundf(scale_state.weight_g));
    product_loading = true;
    product_message = String("Creation Bambuddy - tag ") +
        external_create.protocol + " conserve en lecture seule...";
    ui_product();

    String payload;
    payload.reserve(620);
    payload = "{\"confirmed\":true,";
    payload += "\"uid\":\"" + json_escape(external_create.uid) + "\",";
    payload += "\"protocol\":\"" + json_escape(external_create.protocol) + "\",";
    payload += "\"side\":\"" + json_escape(external_create.side) + "\",";
    payload += "\"brand\":\"" + json_escape(product_brand) + "\",";
    payload += "\"material\":\"" + json_escape(product_material) + "\",";
    payload += "\"subtype\":\"" + json_escape(product_subtype) + "\",";
    payload += "\"color_name\":\"" + json_escape(product_color) + "\",";
    payload += "\"color_hex\":\"" + json_escape(product_color_hex) + "\",";
    payload += "\"core_name\":\"" + json_escape(product_core) + "\",";
    payload += "\"core_catalog_id\":" + String(product_core_catalog_id) + ",";
    payload += "\"core_weight_g\":" + String(product_core_weight_g) + ",";
    payload += "\"gross_weight_g\":" + String(demo_weight) + ",";
    payload += "\"nominal_weight_g\":" + String(external_create.nominal_weight_g);
    payload += "}";

    W3SerialHTTPClient http;
    http.setTimeout(10000);
    if (!w3_bridge_http_begin(http, W3_BRIDGE_EXTERNAL_CREATE_URL)) {
        product_loading = false;
        product_message = "Connexion au Bridge impossible";
        ui_product();
        return;
    }
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = code > 0 ? http.getString() : String();
    http.end();

    W3_LOG.printf(
        "[W3 NFC-EXT] create HTTP %d body=%s\n",
        code, body.c_str()
    );

    if (code < 200 || code >= 300) {
        product_loading = false;
        const String detail = extract_json_string(body, "detail");
        product_message = detail.length()
            ? detail
            : String("Creation externe refusee (HTTP ") + String(code) + ")";
        ui_product();
        return;
    }

    const int spool_id = extract_json_int(body, "spool_id");
    if (spool_id <= 0) {
        product_loading = false;
        product_message = "Bambuddy n'a pas retourne l'identifiant de la bobine";
        ui_product();
        return;
    }

    const String protocol = external_create.protocol;
    const String external_uid = external_create.uid;
    external_create.active = false;
    product_loading = false;
    nfc_session_spool_id = spool_id;
    nfc_session_owned = false;
    nfc_session_completed = true;
    demo_state = D_FINISHED;
    state_started = millis();

    lvgl_port_lock(-1);
    w3v03_ui_set_done_external(true, protocol.c_str());
    w3v03_ui_set_stage(W3V03_STAGE_DONE);
    lvgl_port_unlock();

    W3_LOG.printf(
        "[W3 NFC-EXT] bobine #%d creee - %s UID=%s reste READ-ONLY\n",
        spool_id, protocol.c_str(), external_uid.c_str()
    );
}

// P21: utilise la creation rapide DEJA presente pour le Web.
// Aucun UID, aucun encodage, aucune mesure fictive, aucun changement Bridge.
static void w3_p21_prepare_without_weighing() {
    if (!product_preparation_mode || !product_ready || product_loading ||
        !w3_p15_latest_filter_valid || w3_p21_commit_ambiguous ||
        !wifi_ok || !bridge_ok ||
        product_brand.isEmpty() || product_material.isEmpty() ||
        product_color.isEmpty() || product_core_catalog_id <= 0 ||
        w3_p21_nominal_weight_g < 250 || w3_p21_nominal_weight_g > 5000 ||
        product_core_weight_g < 0 || product_core_weight_g > 5000) {
        product_message="Preparation refusee : choix incomplets ou Bridge indisponible";
        ui_product(); return;
    }
    // Interdit si la bobine vient d'etre posee ou si une session NFC est armee.
    const w3::ScaleState &z = scale.state();
    if ((z.online && z.valid && !z.fault && z.weight_g > 20.f) ||
        nfc_session_owned || dual_pending || recycle_create.product_mode ||
        external_create.active) {
        product_message="Bobine presente : utilisez le parcours de pesee";
        ui_product(); return;
    }
    const String req_id="p21-"+String((unsigned long)esp_random(),HEX)+"-"+String((unsigned long)millis());
    // P21C : route preparation reservee au jeton Station.
    // Aucune masse brute inventee, aucune association NFC, aucune ecriture.
    String payload="{";
    payload += "\"brand\":\""+json_escape(product_brand)+"\",";
    payload += "\"material\":\""+json_escape(product_material)+"\",";
    payload += "\"subtype\":\""+json_escape(product_subtype)+"\",";
    payload += "\"color_name\":\""+json_escape(product_color)+"\",";
    payload += "\"rgba\":\""+json_escape(product_color_hex)+"\",";
    payload += "\"label_weight\":"+String(w3_p21_nominal_weight_g)+",";
    payload += "\"core_weight\":"+String(product_core_weight_g)+",";
    payload += "\"use_station_weight\":false,";
    payload += "\"gross_weight_g\":null,";
    payload += "\"storage_location\":\"Stock\",";
    payload += "\"tag_type\":\"NTAG215\",";
    payload += "\"associate_detected_tags\":false,";
    payload += "\"queue_nfc_write\":false";
    payload += "}";

    // La route Web n'est pas idempotente de facon garantie : ne jamais
    // redemarrer silencieusement une requete qui pourrait avoir ete appliquee.
    w3_p21_commit_ambiguous=true;
    product_loading=true; product_ready=false;
    product_message="Creation Bambuddy sans poids mesure..."; ui_product();
    W3SerialHTTPClient http;
    http.setTimeout(10000);
    const String url=w3_bridge_url("/api/station/spools/prepare");
    if (!w3_bridge_http_begin(http,url)) {
        product_loading=false; w3_p21_commit_ambiguous=false;
        product_ready=true;
        product_message="Connexion impossible : rien envoye";ui_product(); return;
    }
    http.addHeader("Content-Type","application/json");
    http.addHeader("Accept","application/json");
    const int code=W3_AUTH_POST(http,payload);
    const String body=code>0 ? http.getString() : String();
    http.end();
    W3_LOG.printf("[W3 P21] QUICK-CREATE HTTP=%d request=%s reponse=%s\n",
                  code,req_id.c_str(),body.substring(0,320).c_str());
    product_loading=false;
    if (code<200 || code>=300) {
        // 5xx, 408, 429 ou transport inconnu : le POST a pu creer la
        // bobine avant que la reponse ne soit perdue. Ne jamais doubler.
        const bool definite_rejection=(code>=400 && code<500 &&
                                      code!=408 && code!=429);
        if (definite_rejection) w3_p21_commit_ambiguous=false;
        product_ready=!w3_p21_commit_ambiguous;
        const String detail=extract_json_string(body,"detail");
        product_message=w3_p21_commit_ambiguous
            ? "Resultat incertain : verifier Bambuddy, ne pas recreer"
            : (detail.length()?detail:
                "Bridge refuse la preparation (HTTP "+String(code)+")");
        ui_product(); return;
    }
    int spool=extract_json_int(body,"spool_id");
    if(spool<=0) spool=extract_json_int(body,"id");
    if(spool<=0) {
        // Le serveur a pu creer une bobine, mais son identite n'est pas
        // exploitable par la Station. Pas de second POST automatique.
        product_message="Reponse inhabituelle : verifier Bambuddy, ne pas refaire";
        product_ready=false;ui_product();return;
    }
    // NVS : registre informatif local, pas une preuve de gravure ni un
    // identifiant de mesure. Bambuddy reste l'autorite pour la bobine.
    Preferences pref;
    if (pref.begin("w3p21prep",false)) {
        String ids=pref.getString("ids","");
        const String key=","+String(spool)+",";
        if (ids.indexOf(key)<0) {
            if (ids.length()>320) ids="";
            ids+=key;
            pref.putString("ids",ids);
        }
        pref.end();
    }
    W3_LOG.printf("[W3 P21] PREPARED spool=%d nominal=%dg / mesure=INCONNUE tags=NON_ENCODES\n",
                  spool,w3_p21_nominal_weight_g);
    product_ready=false;
    product_message="Bobine #"+String(spool)+" creee - a peser / encoder";
    ui_product();
}

static void w3_p21_adjust_nominal(int delta) {
    if (!product_preparation_mode || demo_state!=D_WAIT_CONFIRM) return;
    w3_p21_nominal_weight_g=constrain(w3_p21_nominal_weight_g+delta,250,5000);
    ui_product();
}

static void begin_encoding() {
    if (product_preparation_mode) {
        w3_p21_prepare_without_weighing(); return;
    }
    // Mesure depuis la validation tactile ; ne compte pas le choix humain
    // de la marque/couleur, qui peut prendre des minutes.
    const uint32_t w3_p6_commit_attempt_ms = millis();
    if (external_create.active) {
        begin_external_readonly_create();
        return;
    }

    if (recycle_create.product_mode) {
        begin_recycle_encoding();
        return;
    }

    if (!wifi_ok || !bridge_ok) {
        product_message = "Bridge indisponible : impossible de creer la bobine";
        ui_product();
        return;
    }

    const w3::ScaleState& scale_state = scale.state();
    if (!scale_state.online || !scale_state.valid || !scale_state.stable) {
        product_message = "La pesee reelle n'est plus stable : recommencer";
        ui_product();
        return;
    }

    w3_p6_create_confirm_ms=w3_p6_commit_attempt_ms;
    w3_p6_create_done_logged=false;
    W3_LOG.printf("[W3 BENCH-P6] creation validation tactile t=%lums depuis ouverture UI\n",
                  (unsigned long)(millis()-w3_p6_create_opened_ms));
    product_loading = true;
    product_message = "Creation Bambuddy et armement du graveur NFC...";
    ui_product();

    String payload = "{";
    payload += "\"confirmed\":true,";
    payload += "\"brand\":\"" + json_escape(product_brand) + "\",";
    payload += "\"material\":\"" + json_escape(product_material) + "\",";
    payload += "\"subtype\":\"" + json_escape(product_subtype) + "\",";
    payload += "\"color_name\":\"" + json_escape(product_color) + "\",";
    payload += "\"color_hex\":\"" + json_escape(product_color_hex) + "\",";
    payload += "\"core_name\":\"" + json_escape(product_core) + "\",";
    payload += "\"core_catalog_id\":" + String(product_core_catalog_id) + ",";
    payload += "\"core_weight_g\":" + String(product_core_weight_g) + ",";
    payload += "\"gross_weight_g\":" + String(demo_weight) + ",";
    payload += "\"nominal_weight_g\":1000";
    payload += "}";

    W3SerialHTTPClient http;
    http.setTimeout(10000);
    if (!w3_bridge_http_begin(http, W3_BRIDGE_NFC_SESSION_START_URL)) {
        product_loading = false;
        product_message = "Connexion au relais NFC impossible";
        ui_product();
        return;
    }

    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const uint32_t w3_p6_create_http_start_ms=millis();
    const int code = W3_AUTH_POST(http, payload);
    const String body = http.getString();
    http.end();
    W3_LOG.printf("[W3 BENCH-P6] creation Bridge HTTP=%d duree=%lums\n",
                  code,(unsigned long)(millis()-w3_p6_create_http_start_ms));

    if (code < 200 || code >= 300) {
        product_loading = false;
        String detail = extract_json_string(body, "detail");
        product_message = detail.length()
            ? detail
            : String("Demarrage NFC refuse (HTTP ") + String(code) + ")";
        ui_product();
        return;
    }

    const int spool_id = extract_json_int(body, "spool_id");
    if (spool_id <= 0) {
        product_loading = false;
        product_message = "Bambuddy n'a pas retourne l'identifiant de la bobine";
        ui_product();
        return;
    }

    product_loading = false;
    nfc_session_spool_id = spool_id;
    nfc_session_owned = true;
    nfc_session_completed = false;
    nfc_session_seen_pending = false;
    nfc_session_left_ui_state = 1;
    nfc_session_right_ui_state = 1;
    last_dual_status_check = 0;
    demo_state = D_LEFT_WRITE;
    state_started = millis();

    ui_stage(W3V03_STAGE_ENCODING);
    ui_encoding(1, 1);

    W3_LOG.print("[W3 HMI] Session NFC physique armee pour bobine #");
    W3_LOG.println(nfc_session_spool_id);
}

struct W3NfcMaintenanceState {
    bool active = false;
    bool awaiting_confirmation = false;
    bool awaiting_removal = false;
    bool operation_attempted = false;

    // W3_NFC_MAINT_OWNERSHIP_PREFLIGHT_V1
    bool left_owner_checked = false;
    bool right_owner_checked = false;

    bool left_assigned = false;
    bool right_assigned = false;

    int left_owner_count = 0;
    int right_owner_count = 0;

    int left_owner_spool_id = 0;
    int right_owner_spool_id = 0;

    String left_owner_label;
    String right_owner_label;

    bool left_present = false;
    bool right_present = false;

    bool left_erasable = false;
    bool right_erasable = false;

    bool left_erased = false;
    bool right_erased = false;

    uint8_t left_uid[10] = {};
    uint8_t right_uid[10] = {};
    uint8_t left_uid_length = 0;
    uint8_t right_uid_length = 0;

    w3::Ntag21xKind left_kind = w3::Ntag21xKind::UNKNOWN;
    w3::Ntag21xKind right_kind = w3::Ntag21xKind::UNKNOWN;
};

static W3NfcMaintenanceState nfc_maintenance;

// FIX-E R1: actual state is read only after its type and object exist.
static bool w3_p22_nfc_maintenance_active() {
    return nfc_maintenance.active;
}
static bool w3_p24_nfc_maintenance_readonly() {
    return nfc_maintenance.active && !nfc_maintenance.operation_attempted &&
        !nfc_maintenance.awaiting_confirmation &&
        !nfc_maintenance.awaiting_removal &&
        !nfc_maintenance.left_erased && !nfc_maintenance.right_erased;
}

static bool nfc_maintenance_is_erasable(
    w3::Ntag21xKind kind
) {
    return
        kind == w3::Ntag21xKind::NTAG213 ||
        kind == w3::Ntag21xKind::NTAG215 ||
        kind == w3::Ntag21xKind::NTAG216;
}

static bool nfc_maintenance_same_tag(
    const w3::NfcTag& tag,
    const uint8_t* uid,
    uint8_t uid_length
) {
    return
        tag.present &&
        uid &&
        uid_length > 0 &&
        tag.uidLength == uid_length &&
        memcmp(tag.uid, uid, uid_length) == 0;
}

static void nfc_maintenance_show(
    const char* title,
    const String& message,
    bool allow_erase
) {
    lvgl_port_lock(-1);

    w3v03_ui_show_nfc_maintenance(
        title,
        message.c_str(),
        allow_erase
    );

    lvgl_port_unlock();
}


struct W3NfcOwnershipCheck {
    bool ok = false;
    bool assigned = false;
    int owner_count = 0;
    int spool_id = 0;
    String label;
};

static int nfc_maintenance_count_token(
    const String& body,
    const char* token
) {
    if (!token || !*token) return 0;

    int count = 0;
    int pos = 0;
    const int token_len = strlen(token);

    while (true) {
        pos = body.indexOf(token, pos);
        if (pos < 0) break;

        ++count;
        pos += token_len;
    }

    return count;
}

static bool nfc_maintenance_check_uid(
    const char* side,
    const uint8_t* uid,
    uint8_t uid_length,
    W3NfcOwnershipCheck& out
) {
    out = W3NfcOwnershipCheck{};

    if (!uid || uid_length == 0) {
        return false;
    }

    String uid_text = nfc_uid_string(uid, uid_length);
    uid_text.replace(" ", "");

    if (!wifi_ok || !bridge_ok) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s preflight impossible : Bridge hors ligne UID=%s\n",
            side,
            uid_text.c_str()
        );
        return false;
    }

    String payload;
    payload.reserve(uid_text.length() + 16);
    payload = "{\"uid\":\"";
    payload += uid_text;
    payload += "\"}";

    int code=-1;
    String body;
    // FIX-G: preserve the authoritative ownership lookup in maintenance.
    if (!w3_p24_nfc_station_request("/api/tags/release-check",payload,
            body,false,2500,code)) {
        W3SerialHTTPClient http;
        http.setConnectTimeout(1000);
        http.setTimeout(2500);
        const String url=w3_bridge_base_url()+"/api/tags/release-check";
        if (!w3_bridge_http_begin(http,url)) {
            W3_LOG.printf("[W3 NFC-MAINT] %s preflight HTTP begin failed UID=%s\n",
                side,uid_text.c_str());
            return false;
        }
        http.addHeader("Content-Type","application/json");
        http.addHeader("Accept","application/json");
        code=W3_AUTH_POST(http,payload);
        body=code>0?http.getString():String();
        http.end();
    }

    if (code != 200) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s preflight UID=%s HTTP %d\n",
            side,
            uid_text.c_str(),
            code
        );

        if (body.length()) {
            W3_LOG.print(
                "[W3 NFC-MAINT] preflight response: "
            );
            W3_LOG.println(body);
        }

        return false;
    }

    bool assigned_found = false;

    const bool assigned = extract_json_bool(
        body,
        "assigned",
        &assigned_found
    );

    if (!assigned_found) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s preflight invalide : assigned absent\n",
            side
        );
        return false;
    }

    const int owner_count =
        nfc_maintenance_count_token(
            body,
            "\"spool_id\":"
        );

    // Un tag libre doit avoir 0 proprietaire.
    // Un tag attribue doit avoir exactement 1 proprietaire.
    // Toute incoherence est bloquante.
    if (
        (!assigned && owner_count != 0) ||
        (assigned && owner_count != 1)
    ) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s preflight incoherent assigned=%s owners=%d\n",
            side,
            assigned ? "true" : "false",
            owner_count
        );
        return false;
    }

    out.ok = true;
    out.assigned = assigned;
    out.owner_count = owner_count;

    if (assigned) {
        out.spool_id =
            extract_json_int(body, "spool_id");

        if (out.spool_id <= 0) {
            W3_LOG.printf(
                "[W3 NFC-MAINT] %s preflight owner spool invalide\n",
                side
            );
            return false;
        }

        const String brand =
            extract_json_string(body, "brand");

        const String material =
            extract_json_string(body, "material");

        const String color =
            extract_json_string(body, "color_name");

        out.label = "#";
        out.label += String(out.spool_id);

        if (brand.length()) {
            out.label += " ";
            out.label += brand;
        }

        if (material.length()) {
            out.label += " ";
            out.label += material;
        }

        if (color.length()) {
            out.label += " ";
            out.label += color;
        }

        if (out.label.length() > 42) {
            out.label =
                out.label.substring(0, 39) + "...";
        }
    }

    W3_LOG.printf(
        "[W3 NFC-MAINT] %s preflight UID=%s assigned=%s owner=%d\n",
        side,
        uid_text.c_str(),
        assigned ? "YES" : "NO",
        out.spool_id
    );

    return true;
}


static void nfc_maintenance_reset() {
    nfc_maintenance = W3NfcMaintenanceState{};
    nfc_maintenance_scan_active = false;
}

static void nfc_maintenance_start() {
    nfc_maintenance_reset();
    nfc_maintenance.active = true;
    nfc_maintenance_scan_active = true;

    // Ne surtout pas appeler clearTagState() ici.
    // Le service NFC est l'autorite sur PRESENT / REMOVED.
    // Vider artificiellement l'etat provoquerait une boucle
    // PRESENT -> REMOVED -> PRESENT en mode maintenance.

    // Deux passages permettent d'interroger les deux lecteurs
    // puisque Nfc::update() alterne LEFT / RIGHT.
    nfc.update();
    delay(25);
    nfc.update();

    const w3::NfcTag& left = nfc.left().tag();
    const w3::NfcTag& right = nfc.right().tag();

    nfc_maintenance.left_present = left.present;
    nfc_maintenance.right_present = right.present;

    if (!left.present && !right.present) {
        nfc_maintenance_show(
            "Effacement NFC",
            "En attente de tag(s)...\n\n"
            "Placez 1 ou 2 tags sur les lecteurs.\n"
            "La detection se mettra a jour automatiquement.",
            false
        );
        return;
    }

    if (left.present) {
        nfc_maintenance.left_uid_length = left.uidLength;

        memcpy(
            nfc_maintenance.left_uid,
            left.uid,
            left.uidLength
        );

        nfc_maintenance.left_kind =
            nfc.left().identifyNtag21x();

        nfc_maintenance.left_erasable =
            nfc_maintenance_is_erasable(
                nfc_maintenance.left_kind
            );
    }

    if (right.present) {
        nfc_maintenance.right_uid_length = right.uidLength;

        memcpy(
            nfc_maintenance.right_uid,
            right.uid,
            right.uidLength
        );

        nfc_maintenance.right_kind =
            nfc.right().identifyNtag21x();

        nfc_maintenance.right_erasable =
            nfc_maintenance_is_erasable(
                nfc_maintenance.right_kind
            );
    }

    // Verification proprietaire AVANT de proposer l'effacement.
    if (nfc_maintenance.left_erasable) {
        W3NfcOwnershipCheck check;

        if (nfc_maintenance_check_uid(
                "LEFT",
                nfc_maintenance.left_uid,
                nfc_maintenance.left_uid_length,
                check
            )) {

            nfc_maintenance.left_owner_checked = true;
            nfc_maintenance.left_assigned = check.assigned;
            nfc_maintenance.left_owner_count =
                check.owner_count;
            nfc_maintenance.left_owner_spool_id =
                check.spool_id;
            nfc_maintenance.left_owner_label =
                check.label;
        }
    }

    if (nfc_maintenance.right_erasable) {
        W3NfcOwnershipCheck check;

        if (nfc_maintenance_check_uid(
                "RIGHT",
                nfc_maintenance.right_uid,
                nfc_maintenance.right_uid_length,
                check
            )) {

            nfc_maintenance.right_owner_checked = true;
            nfc_maintenance.right_assigned = check.assigned;
            nfc_maintenance.right_owner_count =
                check.owner_count;
            nfc_maintenance.right_owner_spool_id =
                check.spool_id;
            nfc_maintenance.right_owner_label =
                check.label;
        }
    }

    String message;

    if (left.present) {
        message += "GAUCHE : ";
        message += nfc_uid_string(
            nfc_maintenance.left_uid,
            nfc_maintenance.left_uid_length
        );
        message += "\n";
        message += w3::ntag21xKindName(
            nfc_maintenance.left_kind
        );
        message += nfc_maintenance.left_erasable
            ? " - EFFACABLE\n"
            : " - NON PRIS EN CHARGE\n\n";

        if (nfc_maintenance.left_erasable) {
            if (!nfc_maintenance.left_owner_checked) {
                message +=
                    "Verification Bridge/Bambuddy impossible\n\n";
            } else if (nfc_maintenance.left_assigned) {
                message += "Associe a ";
                message +=
                    nfc_maintenance.left_owner_label;
                message += "\n\n";
            } else {
                message +=
                    "Libre Bridge/Bambuddy\n\n";
            }
        }
    }

    if (right.present) {
        message += "DROIT : ";
        message += nfc_uid_string(
            nfc_maintenance.right_uid,
            nfc_maintenance.right_uid_length
        );
        message += "\n";
        message += w3::ntag21xKindName(
            nfc_maintenance.right_kind
        );
        message += nfc_maintenance.right_erasable
            ? " - EFFACABLE\n"
            : " - NON PRIS EN CHARGE\n\n";

        if (nfc_maintenance.right_erasable) {
            if (!nfc_maintenance.right_owner_checked) {
                message +=
                    "Verification Bridge/Bambuddy impossible\n\n";
            } else if (nfc_maintenance.right_assigned) {
                message += "Associe a ";
                message +=
                    nfc_maintenance.right_owner_label;
                message += "\n\n";
            } else {
                message +=
                    "Libre Bridge/Bambuddy\n\n";
            }
        }
    }

    const bool can_erase =
        nfc_maintenance.left_erasable ||
        nfc_maintenance.right_erasable;

    const bool ownership_ready =
        (
            !nfc_maintenance.left_erasable ||
            nfc_maintenance.left_owner_checked
        ) &&
        (
            !nfc_maintenance.right_erasable ||
            nfc_maintenance.right_owner_checked
        );

    const bool any_assigned =
        (
            nfc_maintenance.left_erasable &&
            nfc_maintenance.left_assigned
        ) ||
        (
            nfc_maintenance.right_erasable &&
            nfc_maintenance.right_assigned
        );

    const bool allow_erase =
        can_erase && ownership_ready;

    if (allow_erase) {
        if (any_assigned) {
            message +=
                "ATTENTION : EFFACER recuperera le(s) tag(s) "
                "de la/des bobine(s) indiquee(s).\n"
                "Bobine, poids et historique seront conserves.";
        } else {
            message +=
                "Tag(s) libre(s).\n"
                "UID et configuration systeme "
                "ne seront pas touches.";
        }

        nfc_maintenance.awaiting_confirmation = true;
    } else if (can_erase) {
        message +=
            "SECURITE : verification Bridge/Bambuddy impossible.\n"
            "Effacement bloque.";
    } else {
        message +=
            "Aucun NTAG213/215/216 reinscriptible reconnu.";
    }

    nfc_maintenance_show(
        "Effacement NFC",
        message,
        allow_erase
    );

    W3_LOG.printf(
        "[W3 NFC-MAINT] scan LEFT=%s/%s RIGHT=%s/%s\n",
        left.present
            ? w3::ntag21xKindName(nfc_maintenance.left_kind)
            : "ABSENT",
        nfc_maintenance.left_erasable ? "ERASABLE" : "NO",
        right.present
            ? w3::ntag21xKindName(nfc_maintenance.right_kind)
            : "ABSENT",
        nfc_maintenance.right_erasable ? "ERASABLE" : "NO"
    );
}

static bool nfc_maintenance_release_uid(
    const char* side,
    const uint8_t* uid,
    uint8_t uid_length
) {
    if (!uid || uid_length == 0) {
        return false;
    }

    String uid_text = nfc_uid_string(uid, uid_length);
    uid_text.replace(" ", "");

    if (!wifi_ok || !bridge_ok) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s release impossible : Bridge hors ligne UID=%s\n",
            side,
            uid_text.c_str()
        );
        return false;
    }

    String payload;
    payload.reserve(uid_text.length() + 16);
    payload = "{\"uid\":\"";
    payload += uid_text;
    payload += "\"}";

    W3SerialHTTPClient http;
    http.setConnectTimeout(1000);
    http.setTimeout(4000);

    if (!w3_bridge_http_begin(http, W3_BRIDGE_TAG_RELEASE_URL)) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s release HTTP begin failed UID=%s\n",
            side,
            uid_text.c_str()
        );
        return false;
    }

    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    const int code = W3_AUTH_POST(http, payload);
    const String body = code > 0 ? http.getString() : String();
    http.end();

    const bool released =
        code >= 200 &&
        code < 300 &&
        body.indexOf("\"status\":\"released\"") >= 0;

    W3_LOG.printf(
        "[W3 NFC-MAINT] %s release UID=%s HTTP %d -> %s\n",
        side,
        uid_text.c_str(),
        code,
        released ? "OK" : "ERROR"
    );

    if (!released && body.length()) {
        W3_LOG.print("[W3 NFC-MAINT] release response: ");
        W3_LOG.println(body);
    }

    if (!released) {
        return false;
    }

    // Verification finale autoritaire :
    // "released" ne suffit pas. Le tag doit etre sans proprietaire
    // dans Bridge ET Bambuddy.
    W3NfcOwnershipCheck verify;

    if (!nfc_maintenance_check_uid(
            side,
            uid,
            uid_length,
            verify
        )) {

        W3_LOG.printf(
            "[W3 NFC-MAINT] %s release non verifiable apres POST\n",
            side
        );
        return false;
    }

    if (verify.assigned) {
        W3_LOG.printf(
            "[W3 NFC-MAINT] %s release refuse : tag encore associe owner=%d\n",
            side,
            verify.spool_id
        );
        return false;
    }

    W3_LOG.printf(
        "[W3 NFC-MAINT] %s liberation Bridge+Bambuddy VERIFIEE\n",
        side
    );

    return true;
}


static void nfc_maintenance_execute_erase() {
    if (!nfc_maintenance.active ||
        !nfc_maintenance.awaiting_confirmation) {
        return;
    }

    nfc_maintenance.awaiting_confirmation = false;

    // Ne marquer l'operation comme lancee qu'apres tous les
    // controles physiques ET Bridge/Bambuddy.
    // Ainsi un preflight refuse ne fige pas la maintenance.

    // Avant la premiere ecriture, verifier que TOUS les tags
    // selectionnes sont toujours exactement les memes.
    if (nfc_maintenance.left_erasable) {
        if (!nfc_maintenance_same_tag(
                nfc.left().tag(),
                nfc_maintenance.left_uid,
                nfc_maintenance.left_uid_length
            ) ||
            nfc.left().identifyNtag21x() !=
                nfc_maintenance.left_kind) {

            nfc_maintenance_show(
                "Effacement NFC",
                "Operation annulee.\n\n"
                "Le tag GAUCHE a ete retire ou remplace.",
                false
            );
            return;
        }
    }

    if (nfc_maintenance.right_erasable) {
        if (!nfc_maintenance_same_tag(
                nfc.right().tag(),
                nfc_maintenance.right_uid,
                nfc_maintenance.right_uid_length
            ) ||
            nfc.right().identifyNtag21x() !=
                nfc_maintenance.right_kind) {

            nfc_maintenance_show(
                "Effacement NFC",
                "Operation annulee.\n\n"
                "Le tag DROIT a ete retire ou remplace.",
                false
            );
            return;
        }
    }


    // Deuxieme verification juste avant l'effacement physique.
    // Si l'association a change depuis l'affichage de confirmation,
    // on n'efface rien.
    if (nfc_maintenance.left_erasable) {
        W3NfcOwnershipCheck check;

        if (
            !nfc_maintenance_check_uid(
                "LEFT",
                nfc_maintenance.left_uid,
                nfc_maintenance.left_uid_length,
                check
            ) ||
            check.assigned !=
                nfc_maintenance.left_assigned ||
            check.owner_count !=
                nfc_maintenance.left_owner_count ||
            check.spool_id !=
                nfc_maintenance.left_owner_spool_id
        ) {
            nfc_maintenance_show(
                "Effacement NFC",
                "Operation annulee.\n\n"
                "L'association du tag GAUCHE a change "
                "depuis la confirmation.\n"
                "Relancez la maintenance.",
                false
            );
            return;
        }
    }

    if (nfc_maintenance.right_erasable) {
        W3NfcOwnershipCheck check;

        if (
            !nfc_maintenance_check_uid(
                "RIGHT",
                nfc_maintenance.right_uid,
                nfc_maintenance.right_uid_length,
                check
            ) ||
            check.assigned !=
                nfc_maintenance.right_assigned ||
            check.owner_count !=
                nfc_maintenance.right_owner_count ||
            check.spool_id !=
                nfc_maintenance.right_owner_spool_id
        ) {
            nfc_maintenance_show(
                "Effacement NFC",
                "Operation annulee.\n\n"
                "L'association du tag DROIT a change "
                "depuis la confirmation.\n"
                "Relancez la maintenance.",
                false
            );
            return;
        }
    }

    nfc_maintenance.operation_attempted = true;

    // Feedback immediat : les ecritures/verifications sont synchrones
    // et peuvent prendre plusieurs secondes.
    nfc_maintenance_show(
        "Effacement NFC",
        "Effacement en cours...\n\n"
        "Ne retirez pas les tags.\n"
        "Ecriture et verification en cours.",
        false
    );

    // Laisser LVGL afficher le nouvel etat avant de monopoliser
    // la tache avec les ecritures NFC.
    delay(60);

    bool left_ok = false;
    bool right_ok = false;
    bool left_release_ok = false;
    bool right_release_ok = false;

    if (nfc_maintenance.left_erasable) {
        left_ok =
            nfc.left().eraseNtag21xUserMemory();

        nfc_maintenance.left_erased = left_ok;

        if (left_ok) {
            left_release_ok = nfc_maintenance_release_uid(
                "LEFT",
                nfc_maintenance.left_uid,
                nfc_maintenance.left_uid_length
            );
        }
    }

    if (nfc_maintenance.right_erasable) {
        right_ok =
            nfc.right().eraseNtag21xUserMemory();

        nfc_maintenance.right_erased = right_ok;

        if (right_ok) {
            right_release_ok = nfc_maintenance_release_uid(
                "RIGHT",
                nfc_maintenance.right_uid,
                nfc_maintenance.right_uid_length
            );
        }
    }

    nfc_maintenance.awaiting_removal =
        nfc_maintenance.left_erased ||
        nfc_maintenance.right_erased;

    String result;

    if (nfc_maintenance.left_present) {
        result += "GAUCHE : ";

        if (!nfc_maintenance.left_erasable)
            result += "NON PRIS EN CHARGE";
        else if (!left_ok)
            result += "ERREUR EFFACEMENT";
        else if (left_release_ok)
            result += "OK - EFFACE + LIBERE";
        else
            result += "EFFACE - LIBERATION NON CONFIRMEE";

        result += "\n";
    }

    if (nfc_maintenance.right_present) {
        result += "DROIT : ";

        if (!nfc_maintenance.right_erasable)
            result += "NON PRIS EN CHARGE";
        else if (!right_ok)
            result += "ERREUR EFFACEMENT";
        else if (right_release_ok)
            result += "OK - EFFACE + LIBERE";
        else
            result += "EFFACE - LIBERATION NON CONFIRMEE";

        result += "\n";
    }

    if (nfc_maintenance.awaiting_removal) {
        result +=
            "\nRetirez physiquement le(s) tag(s) efface(s) "
            "avant de fermer.";

        if (
            (left_ok && !left_release_ok) ||
            (right_ok && !right_release_ok)
        ) {
            result +=
                "\n\nATTENTION : au moins un tag est efface "
                "mais sa liberation Bridge/Bambuddy n'est pas confirmee.";
        }
    } else {
        result +=
            "\nAucun tag n'a pu etre efface.";
    }

    nfc_maintenance_show(
        "Resultat NFC",
        result,
        false
    );

    W3_LOG.printf(
        "[W3 NFC-MAINT] RESULT LEFT=%s RIGHT=%s\n",
        nfc_maintenance.left_present
            ? (
                nfc_maintenance.left_erasable
                    ? (
                        left_ok
                            ? (
                                left_release_ok
                                    ? "OK+RELEASED"
                                    : "ERASED/RELEASE_ERROR"
                              )
                            : "ERROR"
                      )
                    : "UNSUPPORTED"
              )
            : "ABSENT",
        nfc_maintenance.right_present
            ? (
                nfc_maintenance.right_erasable
                    ? (
                        right_ok
                            ? (
                                right_release_ok
                                    ? "OK+RELEASED"
                                    : "ERASED/RELEASE_ERROR"
                              )
                            : "ERROR"
                      )
                    : "UNSUPPORTED"
              )
            : "ABSENT"
    );
}

static void nfc_maintenance_service() {
    if (!nfc_maintenance.active) {
        return;
    }

    // --------------------------------------------------------
    // Avant toute operation destructive, Maintenance NFC est
    // un scanner vivant :
    // ajout / retrait / remplacement d'un tag => nouvel inventaire.
    // --------------------------------------------------------
    if (!nfc_maintenance.operation_attempted &&
        !nfc_maintenance.awaiting_removal) {

        const w3::NfcTag& left = nfc.left().tag();
        const w3::NfcTag& right = nfc.right().tag();

        const bool left_changed =
            left.present != nfc_maintenance.left_present ||
            (
                left.present &&
                nfc_maintenance.left_present &&
                !nfc_maintenance_same_tag(
                    left,
                    nfc_maintenance.left_uid,
                    nfc_maintenance.left_uid_length
                )
            );

        const bool right_changed =
            right.present != nfc_maintenance.right_present ||
            (
                right.present &&
                nfc_maintenance.right_present &&
                !nfc_maintenance_same_tag(
                    right,
                    nfc_maintenance.right_uid,
                    nfc_maintenance.right_uid_length
                )
            );

        if (left_changed || right_changed) {
            W3_LOG.printf(
                "[W3 NFC-MAINT] changement tags -> rescan LEFT=%s RIGHT=%s\n",
                left.present ? "PRESENT" : "ABSENT",
                right.present ? "PRESENT" : "ABSENT"
            );

            nfc_maintenance_start();
        }

        return;
    }

    // --------------------------------------------------------
    // Une operation a ete lancee.
    // Ne jamais masquer le resultat par un nouveau scan.
    // Si au moins un effacement a reussi, attendre son retrait.
    // --------------------------------------------------------
    if (!nfc_maintenance.awaiting_removal) {
        return;
    }

    const bool left_still_here =
        nfc_maintenance.left_erased &&
        nfc_maintenance_same_tag(
            nfc.left().tag(),
            nfc_maintenance.left_uid,
            nfc_maintenance.left_uid_length
        );

    const bool right_still_here =
        nfc_maintenance.right_erased &&
        nfc_maintenance_same_tag(
            nfc.right().tag(),
            nfc_maintenance.right_uid,
            nfc_maintenance.right_uid_length
        );

    if (left_still_here || right_still_here) {
        return;
    }

    W3_LOG.println(
        "[W3 NFC-MAINT] tags retires -> retour Reglages"
    );

    lvgl_port_lock(-1);
    w3v03_ui_close_nfc_notice();
    lvgl_port_unlock();

    nfc_maintenance_reset();

    ui_show_health();
}

static bool nfc_maintenance_handle_action(
    W3V03Action action
) {
    // Le bouton Maintenance NFC sert aussi de "rescanner".
    // Ainsi une ancienne session incomplete ne peut jamais bloquer l'outil.
    if (action ==
        W3V03_ACTION_SHOW_NFC_MAINTENANCE) {

        nfc_maintenance_start();
        return true;
    }

    if (!nfc_maintenance.active) {
        return false;
    }

    if (action ==
        W3V03_ACTION_NFC_MAINTENANCE_ERASE) {

        nfc_maintenance_execute_erase();
        return true;
    }

    if (action ==
        W3V03_ACTION_NFC_MAINTENANCE_CLOSE) {

        if (nfc_maintenance.awaiting_removal) {
            const bool left_still_here =
                nfc_maintenance.left_erased &&
                nfc_maintenance_same_tag(
                    nfc.left().tag(),
                    nfc_maintenance.left_uid,
                    nfc_maintenance.left_uid_length
                );

            const bool right_still_here =
                nfc_maintenance.right_erased &&
                nfc_maintenance_same_tag(
                    nfc.right().tag(),
                    nfc_maintenance.right_uid,
                    nfc_maintenance.right_uid_length
                );

            if (left_still_here ||
                right_still_here) {

                nfc_maintenance_show(
                    "Effacement NFC",
                    "Retirez d'abord physiquement le(s) tag(s) efface(s).\n\n"
                    "Cela evite que la Station les traite immediatement comme de nouveaux tags vierges.",
                    false
                );

                return true;
            }
        }

        lvgl_port_lock(-1);
        w3v03_ui_close_nfc_notice();
        lvgl_port_unlock();

        nfc_maintenance_reset();

        W3_LOG.println(
            "[W3 NFC-MAINT] maintenance fermee"
        );

        return true;
    }

    return false;
}

// W3_P21D_PREPARED_STATUS_HMI
// 3.5B ne doit pas considerer weight_used=0 comme une vraie pesee.
// Le Bridge fournit un statut distinct, durable meme apres redemarrage HMI.
static bool w3_p21d_load_prepared_states() {
    for (int i=0;i<existing_spool_count;++i) existing_spool_prepare_state[i]=0;
    String body;
    int code=-1;
    if (!w3_p24_nfc_station_request("/api/station/spools/prepared", "",
        body, true, 2500, code)) {
        W3SerialHTTPClient http;
        http.setConnectTimeout(700);http.setTimeout(2500);
        if (!w3_bridge_http_begin(http,w3_bridge_url("/api/station/spools/prepared")))
            return false;
        code=W3_AUTH_GET(http);
        if (code==200) body=http.getString();
        http.end();
    }
    if (code!=200) {
        W3_LOG.printf("[W3 P21D] GET prepared HTTP=%d; serveur gardera les protections\n",code);
        return false;
    }
    int begin=0,end=0;
    if (!json_array_bounds(body,"items",begin,end)) return false;
    int cursor=begin;String obj;
    while (next_object_in_array(body,end,cursor,obj)) {
        const int id=json_object_int(obj,"spool_id",0);
        const String status=extract_json_string(obj,"status");
        const uint8_t phase=status=="prepared"?1:status=="weighed"?2:status=="encoded"?3:0;
        for (int i=0;i<existing_spool_count;++i)
            if (existing_spool_ids[i]==id) existing_spool_prepare_state[i]=phase;
    }
    return true;
}

static void existing_spools_show_current() {
    for (int i = 0; i < existing_spool_count; ++i) {
        existing_spool_items[i] =
            existing_spool_labels[i].c_str();
    }

    lvgl_port_lock(-1);
    w3v03_ui_show_existing_spools(
        existing_spool_items,
        existing_spool_count
    );
    lvgl_port_unlock();

    existing_spool_selector_open = true;
}


static bool existing_spools_open() {
    existing_spool_selected_id = 0;

    if (!wifi_ok || !bridge_ok) {
        W3_LOG.println(
            "[W3 EXISTING-SPOOL] Bridge indisponible"
        );
        return false;
    }

    String body;
    int code=-1;
    if (!w3_p24_nfc_station_request("/api/station/spools", "",
        body, true, 3000, code)) {
        W3SerialHTTPClient http;
        http.setConnectTimeout(700);
        http.setTimeout(3000);
        if (!w3_bridge_http_begin(http, W3_BRIDGE_EXISTING_SPOOLS_URL)) {
            W3_LOG.println("[W3 EXISTING-SPOOL] HTTP begin failed");
            return false;
        }
        code=W3_AUTH_GET(http);
        if (code==200) body=http.getString();
        http.end();
    }

    W3_LOG.printf(
        "[W3 EXISTING-SPOOL] list HTTP %d bytes=%u\n",
        code,
        (unsigned)body.length()
    );

    if (code != 200) {
        return false;
    }

    existing_spool_count = 0;

    int array_begin = 0;
    int array_end = 0;

    if (!json_array_bounds(
            body,
            "spools",
            array_begin,
            array_end
        )) {

        W3_LOG.println(
            "[W3 EXISTING-SPOOL] tableau spools introuvable"
        );
        return false;
    }

    int cursor = array_begin;
    String obj;

    while (
        existing_spool_count < W3_EXISTING_SPOOL_MAX &&
        next_object_in_array(
            body,
            array_end,
            cursor,
            obj
        )
    ) {
        const int spool_id =
            json_object_int(obj, "spool_id", 0);

        if (spool_id <= 0)
            continue;

        bool has_tags_found = false;
        const bool has_tags =
            extract_json_bool(
                obj,
                "has_tags",
                &has_tags_found
            );

        // Cette premiere version ne propose que les bobines
        // qui n'ont encore aucun tag associe.
        if (has_tags_found && has_tags)
            continue;

        String label;
        if (!json_object_string(
                obj,
                "label",
                label
            )) {
            label =
                String("#") +
                String(spool_id);
        }

        existing_spool_ids[existing_spool_count] =
            spool_id;

        existing_spool_labels[existing_spool_count] =
            label;

        ++existing_spool_count;
    }

    const bool status_known=w3_p21d_load_prepared_states();
    // Si le serveur ne repond pas, son garde protege toujours la queue;
    // aucune session NFC P21D ne peut se lancer avant la pesee autorisee.
    if (status_known) {
        for (int i=0;i<existing_spool_count;++i) {
            if (existing_spool_prepare_state[i]==1)
                existing_spool_labels[i]=String("[A PESER] ")+existing_spool_labels[i];
            else if (existing_spool_prepare_state[i]==2)
                existing_spool_labels[i]=String("[PESE OK] ")+existing_spool_labels[i];
        }
    }
    W3_LOG.printf(
        "[W3 EXISTING-SPOOL] %d bobine(s) sans tags\n",
        existing_spool_count
    );

    existing_spools_show_current();
    return true;
}


static void existing_spool_queue(int spool_id, int tag_count);

static void existing_spool_ask_tag_count(int index) {
    if (
        index < 0 ||
        index >= existing_spool_count
    ) {
        return;
    }

    existing_spool_selected_id = existing_spool_ids[index];
    w3_p21d_selected_prepare_state = existing_spool_prepare_state[index];
    if (w3_p21d_selected_prepare_state==2) {
        // Une vraie premiere pesee est deja stockee. Toujours DEUX tags.
        const int id=existing_spool_selected_id;
        existing_spool_selector_open=false;
        lvgl_port_lock(-1);w3v03_ui_close_existing_spools();lvgl_port_unlock();
        existing_spool_selected_id=0;
        existing_spool_queue(id,2);
        return;
    }
    lvgl_port_lock(-1);
    w3v03_ui_close_existing_spools();
    if (w3_p21d_selected_prepare_state==1) {
        const auto &s=scale.state();
        w3v03_ui_show_prepared_spool_weigh(existing_spool_selected_id,
            s.online && s.valid ? (int)lroundf(s.weight_g) : 0,nullptr);
    } else {
        w3v03_ui_show_existing_spool_tag_count(existing_spool_selected_id);
    }
    lvgl_port_unlock();
    existing_spool_selector_open = false;

    W3_LOG.printf(
        "[W3 EXISTING-SPOOL] spool #%d "
        "selectionne -> choix 1/2 tags\n",
        existing_spool_selected_id
    );
}


static void existing_spool_queue(
    int spool_id,
    int tag_count
) {
    if (
        spool_id <= 0 ||
        (tag_count != 1 && tag_count != 2)
    ) {
        W3_LOG.printf(
            "[W3 EXISTING-SPOOL] REFUS queue "
            "spool=%d tag_count=%d\n",
            spool_id,
            tag_count
        );
        return;
    }

    // Queue cote Bridge est aussi protegee pour chaque etat prepare.
    if (w3_p21d_selected_prepare_state==1 ||
        (w3_p21d_selected_prepare_state==2 && tag_count!=2)) {
        W3_LOG.printf("[W3 P21D] REFUS queue NFC premature spool=%d\n",spool_id);
        existing_spools_show_current();return;
    }
    String payload =
        String("{\"spool_id\":") +
        String(spool_id) +
        ",\"tag_count\":" +
        String(tag_count) +
        "}";

    W3SerialHTTPClient http;
    http.setConnectTimeout(700);
    http.setTimeout(5000);

    if (!w3_bridge_http_begin(http, 
            W3_BRIDGE_QUEUE_NFC_WRITE_URL
        )) {

        W3_LOG.println(
            "[W3 EXISTING-SPOOL] queue HTTP begin failed"
        );
        existing_spools_show_current();
        return;
    }

    http.addHeader(
        "Content-Type",
        "application/json"
    );
    http.addHeader(
        "Accept",
        "application/json"
    );

    const int code =
        W3_AUTH_POST(http, payload);

    const String body =
        code > 0
            ? http.getString()
            : String();

    http.end();

    if (code < 200 || code >= 300) {
        String detail =
            extract_json_string(
                body,
                "detail"
            );

        W3_LOG.printf(
            "[W3 EXISTING-SPOOL] queue spool #%d "
            "tag_count=%d HTTP %d : %s\n",
            spool_id,
            tag_count,
            code,
            detail.length()
                ? detail.c_str()
                : body.c_str()
        );

        existing_spools_show_current();
        return;
    }

    W3_LOG.printf(
        "[W3 EXISTING-SPOOL] spool #%d "
        "NFC QUEUED tag_count=%d\n",
        spool_id,
        tag_count
    );

    // P23A: capture ownership only AFTER the Bridge accepted the job;
    // never attribute a destination for a legacy/unknown spool by guesswork.
    w3_p23a_prepared_dest_spool =
        w3_p21d_selected_prepare_state == 2 && tag_count == 2 ? spool_id : 0;
    if (w3_p23a_prepared_dest_spool)
        W3_LOG.printf("[W3 P23A] spool #%d: choix destination apres double ACK NFC\n", spool_id);

    // W3_EXISTING_DIRECT_ENCODING_V1
    // Le POST queue-nfc-write a reussi : inutile d'attendre
    // le prochain polling pour afficher l'ecran d'encodage.
    dual_status_known = true;
    dual_pending = true;
    dual_spool_id = spool_id;
    dual_required_tags = tag_count;

    w3_p21d_complete_home_after_ms=0;
    w3_p21d_complete_spool_id=0;
    existing_spool_waiting_pending = true;
    existing_spool_waiting_spool_id = spool_id;
    existing_spool_pending_grace_until_ms =
        millis() + EXISTING_SPOOL_PENDING_GRACE_MS;
    existing_spool_pending_wait_logged = false;

    dual_left_known = false;
    dual_left_verified = false;
    dual_right_known = false;
    dual_right_verified = false;

    manual_health_screen = false;
    manual_scale_screen = false;
    offline_alert_screen = false;

    live_session_screen = true;
    ui_live_session();

    // Le polling reste la source de verite et confirme
    // immediatement l'etat reel du Bridge.
    last_dual_status_check = 0;

    lvgl_port_lock(-1);
    w3v03_ui_close_nfc_notice();
    lvgl_port_unlock();

    existing_spool_selector_open = false;
    existing_spool_selected_id = 0;
    existing_spool_from_product = false;

    manual_health_screen = false;
    last_dual_status_check = 0;

    // La session vient d'etre armee par le Bridge.
    // Le polling generique la detecte et ouvre l'ecran
    // d'encodage existant.
    check_dual_status_if_due();
}



// W3_P21D_WEIGH_COMMIT_HMI
static void w3_p21d_weigh_prepared_spool() {
    const int spool_id=existing_spool_selected_id;
    if (spool_id<=0 || w3_p21d_selected_prepare_state!=1 ||
        !wifi_ok || !bridge_ok || dual_pending || nfc_session_owned) return;
    const auto &s=scale.state();
    const bool valid=s.online && s.valid && s.tare_ok && s.cal_ok &&
        s.stable && !s.fault && isfinite(s.weight_g) &&
        s.weight_g>=30.0f && s.weight_g<=5000.0f;
    if (!valid) {
        W3_LOG.printf("[W3 P21F] premiere pesee refusee #%d : U177=%.1fg stable=%d valid=%d; aucun NFC\n",
            spool_id, (double)s.weight_g, (int)s.stable, (int)s.valid);
        lvgl_port_lock(-1);
        w3v03_ui_show_prepared_spool_weigh(spool_id,
           s.online && s.valid ? (int)lroundf(s.weight_g):0,
           "Posez la bobine; attendez le poids STABLE.\n"
           "Zero/calibration U177 requis, aucun NFC lance.");
        lvgl_port_unlock();
        return;
    }
    const int gross=(int)lroundf(s.weight_g);
    String payload=String("{\"spool_id\":")+String(spool_id)+
        ",\"gross_weight_g\":"+String(gross)+",\"stable\":true}";
    W3SerialHTTPClient http;http.setConnectTimeout(700);http.setTimeout(6500);
    if (!w3_bridge_http_begin(http,w3_bridge_url("/api/station/spools/weigh"))) {
        W3_LOG.println("[W3 P21D] weigh begin impossible");return;
    }
    http.addHeader("Content-Type","application/json");
    const int code=W3_AUTH_POST(http,payload);
    const String body=code>0 ? http.getString():String();http.end();
    W3_LOG.printf("[W3 P21D] WEIGH spool=%d gross=%dg HTTP=%d body=%s\n",
        spool_id,gross,code,body.substring(0,190).c_str());
    if (code!=200 || extract_json_int(body,"spool_id")!=spool_id) {
        const String detail=extract_json_string(body,"detail");
        lvgl_port_lock(-1);
        w3v03_ui_show_prepared_spool_weigh(spool_id,gross,
           detail.length()?detail.c_str():
           "Bridge n'a pas confirme la pesee.\nAucun NFC lance.");
        lvgl_port_unlock();return;
    }
    const String state=extract_json_string(body,"status");
    if (state!="weighed" && state!="already_weighed") {
        W3_LOG.println("[W3 P21D] Etat Bridge inattendu; NFC interdit");return;
    }
    w3_p21d_selected_prepare_state=2;
    lvgl_port_lock(-1);w3v03_ui_close_nfc_notice();lvgl_port_unlock();
    // Meme spool Bambuddy, poids verifie et enregistre, double NFC.
    existing_spool_selected_id=0;
    existing_spool_queue(spool_id,2);
}

static void nfc_cancel_active_write() {
    // Une creation peut encore etre "owned" ou etre reprise au boot en
    // "live_session". Dans les deux cas, le Bridge est l'autorite.
    const int spool_id = nfc_cancel_dialog_spool_id;
    if (!nfc_cancel_dialog_open || spool_id <= 0 ||
        !dual_pending || dual_spool_id != spool_id ||
        (nfc_session_owned && nfc_session_completed)) {
        W3_LOG.println("[W3 NFC-CANCEL] refus : session changee/terminee");
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_cancel_error(
            "La session a change. Aucune annulation locale effectuee.");
        lvgl_port_unlock();
        return;
    }
    if (!wifi_ok || !bridge_ok) {
        W3_LOG.println("[W3 NFC-CANCEL] Bridge indisponible, aucun nettoyage local");
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_cancel_error(
            "Bridge hors ligne. Impossible de confirmer l'annulation.");
        lvgl_port_unlock();
        return;
    }

    // Verrou UI leve uniquement apres confirmation par le Bridge.
    // Le POST n'efface ni la bobine Bambuddy ni la memoire du tag.

    const String payload =
        "{\"spool_id\":" +
        String(spool_id) +
        "}";

    String response;

    const int code = station_request(
        "/api/spool/cancel-nfc-write",
        payload,
        response
    );

    W3_LOG.printf("[W3 NFC-CANCEL] spool #%d POST HTTP %d body=%s\n",
                  spool_id, code, response.c_str());

    if (code < 200 || code >= 300) {
        String detail = extract_json_string(response, "detail");
        if (!detail.length())
            detail = String("Annulation refusee (HTTP ")+String(code)+")";
        // Garder l'ecriture physique suspendue tant que l'utilisateur n'a pas
        // choisi explicitement de reprendre apres le refus.
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_cancel_error(detail.c_str());
        lvgl_port_unlock();
        return;
    }

    // Lire l'etat serveur apres le POST. Revenir a l'accueil uniquement si
    // la session du spool concerne n'est plus pending. Ne jamais considerer
    // un 200 HTTP seul comme une preuve suffisante.
    bool released = false;
    W3SerialHTTPClient verify;
    verify.setConnectTimeout(700);
    verify.setTimeout(2200);
    if (w3_bridge_http_begin(verify, W3_BRIDGE_DUAL_STATUS_URL)) {
        const int verify_code = W3_AUTH_GET(verify);
        if (verify_code == 200) {
            const String status = verify.getString();
            const bool pending = status.indexOf("\"pending\":true") >= 0 ||
                                 status.indexOf("\"pending\": true") >= 0;
            const int reported_spool = extract_json_int(status, "spool_id");
            released = !pending || reported_spool != spool_id;
            W3_LOG.printf("[W3 NFC-CANCEL] verification spool=%d pending=%s (HTTP 200)\n",
                          reported_spool, pending ? "true" : "false");
        } else {
            W3_LOG.printf("[W3 NFC-CANCEL] verification HTTP %d\n",verify_code);
        }
        verify.end();
    }
    if (!released) {
        // Un acquittement tardif peut encore annuler la session dans le Bridge.
        // Garder le verrou jusqu'au retour volontaire a l'encodage.
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_cancel_error(
            "Annulation demandee, mais le Bridge n'a pas confirme\n"
            "la fin de la session. Verifier son etat avant de continuer.");
        lvgl_port_unlock();
        last_dual_status_check = 0;
        return;
    }

    W3_LOG.printf("[W3 NFC-CANCEL] spool #%d annulation confirmee\n", spool_id);
    if (w3_p23a_prepared_dest_spool==spool_id)
        w3_p23a_prepared_dest_spool=0; // No destination on canceled NFC.
    nfc_cancel_dialog_open = false;
    nfc_cancel_dialog_spool_id = 0;

    // Nettoyage du contexte NFC local.
    nfc_bridge_reset_session();

    nfc_preflight_pair = "";
    nfc_preflight_allowed = false;
    nfc_preflight_cancelled = false;
    nfc_preflight_retry_ms = 0;
    nfc_recycle_plan = "";
    nfc_recycle_pair = "";

    dual_pending = false;
    dual_spool_id = 0;
    dual_status_known = false;
    dual_left_known = dual_right_known = false;
    dual_left_verified = dual_right_verified = false;

    existing_spool_waiting_pending = false;
    existing_spool_waiting_spool_id = 0;
    existing_spool_pending_grace_until_ms = 0;
    existing_spool_pending_wait_logged = false;

    live_session_screen = false;
    manual_health_screen = false;
    manual_scale_screen = false;
    offline_alert_screen = false;

    last_dual_status_check = 0;

    lvgl_port_lock(-1);
    w3v03_ui_close_nfc_notice();
    lvgl_port_unlock();

    reset_demo();
}


static String bridge_setup_last_tested_url;
static bool bridge_setup_last_test_ok = false;

static String bridge_setup_normalize(
    const char* raw
) {
    String value =
        raw ? String(raw) : String();

    value.trim();

    while (
        value.length() &&
        value.endsWith("/")
    ) {
        value.remove(
            value.length() - 1
        );
    }

    if (!value.length())
        return String();

    if (
        !value.startsWith("http://") &&
        !value.startsWith("https://")
    ) {
        // P20: aucun transport non chiffre choisi implicitement.
        // Utiliser la touche HTTP explicite pour un Bridge LAN prive.
        value =
            String("https://") +
            value;
    }

    if (
        value.indexOf(' ') >= 0 ||
        value.length() < 10 ||
        !w3_bridge_url_allowed(value)
    ) {
        return String();
    }

    return value;
}

// W3 1.8.94C - test HTTPS explicite avec TLS verifie et details d'erreur.
// Cette fonction ne modifie PAS l'URL NVS : seule l'action ENREGISTRER le fait.
static int bridge_setup_test_route(const String& url, const char* label, int begin_error) {
    const bool secure = url.startsWith("https://");
    NetworkClientSecure tls;
    W3SerialHTTPClient http;

    // 700 ms est trop court pour etablir un TLS complet sur ESP32-S3.
    http.setConnectTimeout(secure ? 8000 : 700);
    http.setTimeout(secure ? 8000 : 2500);
    http.setReuse(false);

    bool started = false;
    if (secure) {
        // Gere le lancement NTP et le refus d'un appareil non synchronise
        // via notre fonction existante, sans jamais envoyer de requete.
        W3SerialHTTPClient clock_gate;
        if (!w3_bridge_http_begin(clock_gate, url)) {
            W3_LOG.printf("[W3 TLS] %s horloge non prete, epoch=%lld\n",
                          label, (long long)time(nullptr));
            return begin_error;
        }
        clock_gate.end();

        const uint32_t int_free = heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        const uint32_t int_max = heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        const uint32_t ps_free = heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        const uint32_t ps_max = heap_caps_get_largest_free_block(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        W3_LOG.printf("[W3 TLS] %s epoch=%lld heap=%u int_free=%u int_max=%u psram_free=%u psram_max=%u\n",
                      label, (long long)time(nullptr), (unsigned)ESP.getFreeHeap(),
                      (unsigned)int_free, (unsigned)int_max,
                      (unsigned)ps_free, (unsigned)ps_max);
        if (int_max < 32768) {
            W3_LOG.println("[W3 TLS] AVERTISSEMENT : bloc RAM interne < 32 KiB, TLS possiblement impossible");
        }
        // Aucun setInsecure() : la CA publique conserve sa verification.
        tls.setCACert(w3_tls_trust_ca_pem());
        tls.setHandshakeTimeout(12);
        started = http.begin(tls, url);
    } else {
        started = w3_bridge_http_begin(http, url);
    }
    if (!started) {
        W3_LOG.printf("[W3 NET] Test %s : begin refuse (HTTPS=%d)\n", label, (int)secure);
        return begin_error;
    }

    const int code = W3_AUTH_GET(http);
    W3_LOG.printf("[W3 NET] Test Bridge %s HTTP=%d\n", label, code);
    if (code < 0) {
        W3_LOG.printf("[W3 NET] Detail HTTP %s : %s\n",
                      label, http.errorToString(code).c_str());
        if (secure) {
            char ssl_error[180] = {0};
            const int tls_error = tls.lastError(ssl_error, sizeof(ssl_error));
            W3_LOG.printf("[W3 TLS] Detail SSL code=%d message=%s\n",
                          tls_error, ssl_error[0] ? ssl_error : "(aucun detail SSL)");
        }
    }
    http.end();
    if (secure) {
        W3_LOG.printf("[W3 TLS] apres test int_free=%u int_max=%u psram_free=%u\n",
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                      (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                      (unsigned)heap_caps_get_free_size(MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    return code;
}

static int bridge_setup_test_health(const String& base_url) {
    if (WiFi.status() != WL_CONNECTED) return -1001;

    const int health_code = bridge_setup_test_route(
        base_url + "/api/health", "health", -1002);
    if (health_code != 200) return health_code;

    const int capabilities_code = bridge_setup_test_route(
        base_url + "/api/station/nfc/capabilities", "capabilities", -1003);
    if (capabilities_code != 200) return capabilities_code;

    return 200;
}

static void handle_action(W3V03Action action) {

    // Pendant une tare asynchrone, aucune action tactile ne doit pouvoir
    // lancer une autre commande ou quitter l'ecran sous la fenetre modale.
    if (tare_overlay_active) {
        W3_LOG.println("[W3 M5 U177] TARE UI : commande tactile ignoree pendant progression");
        return;
    }

    if (action == W3V03_ACTION_NFC_CANCEL_REQUEST ||
        action == W3V03_ACTION_CANCEL_EXISTING_NFC_WRITE) {
        const int spool_id = nfc_session_owned
            ? nfc_session_spool_id : dual_spool_id;
        if (!wifi_ok || !bridge_ok || !dual_pending ||
            spool_id <= 0 || spool_id != dual_spool_id ||
            (nfc_session_owned && nfc_session_completed)) {
            W3_LOG.println("[W3 NFC-CANCEL] demande refusee : aucune session active annulable");
            return;
        }
        nfc_cancel_dialog_open = true;
        nfc_cancel_dialog_spool_id = spool_id;
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_cancel_confirm(
            spool_id, dual_left_verified || dual_right_verified);
        lvgl_port_unlock();
        return;
    }
    if (action == W3V03_ACTION_NFC_CANCEL_KEEP) {
        nfc_cancel_dialog_open = false;
        nfc_cancel_dialog_spool_id = 0;
        lvgl_port_lock(-1);
        w3v03_ui_close_nfc_notice();
        lvgl_port_unlock();
        return;
    }
    if (action == W3V03_ACTION_NFC_CANCEL_CONFIRM) {
        nfc_cancel_active_write();
        return;
    }

    if (action == W3V03_ACTION_SHOW_TOOLS && demo_state == D_HOME &&
        !nfc_session_owned && !dual_pending) {
        // Permet CAL / ZERO depuis Outils, en conservant les verrous existants.
        w3_tools_from_scale=manual_scale_screen;
        manual_scale_screen=true;
        manual_health_screen=!w3_tools_from_scale;
        ui_stage(W3V03_STAGE_ADVANCED);
        ui_scale();  // Diagnostic U177 mis a jour sans ecriture NFC ni tare.
        return;
    }
    if (action == W3V03_ACTION_TOOLS_BACK) {
        if (w3_tools_from_scale) {
            manual_health_screen=false;
            manual_scale_screen=true;
            ui_stage(W3V03_STAGE_SCALE);
            ui_scale();
        } else {
            manual_scale_screen=false;
            manual_health_screen=true;
            ui_show_health();
        }
        return;
    }
    if ((int)action >= W3V03_ACTION_DEST_OPEN && (int)action <= W3V03_ACTION_SLEEP_DURATION) {
        dest_handle_action(action);
        return;
    }
    if (nfc_maintenance_handle_action(action)) return;

    // Le recyclage propose par process-weigh utilise le meme popup tactile
    // mais une orchestration serveur differente (/api/spool/recycle-create).
    if (recycle_handle_offer_action(action)) return;
    if (nfc_handle_recycle_action(action)) return;
    if (action == W3V03_ACTION_NONE)
        return;

    if (action == W3V03_ACTION_WEIGH_BEEP_VOLUME) {
        switch (w3_audio_weigh_volume) {
            case 0: w3_audio_weigh_volume = 10; break;
            case 10: w3_audio_weigh_volume = 20; break;
            case 20: w3_audio_weigh_volume = 25; break;
            default: w3_audio_weigh_volume = 0; break;
        }
        const bool saved = w3_audio_weigh_volume_save();
        W3_LOG.printf("[W3 AUDIO-P7] reglage fin pesee=%d%% NVS=%s\n",
            w3_audio_weigh_volume, saved ? "OK" : "ERREUR");
        lvgl_port_lock(-1);
        w3v03_ui_set_weigh_beep_volume(w3_audio_weigh_volume);
        lvgl_port_unlock();
        // Apercu sans effectuer de transaction ni toucher aux tags NFC.
        if (w3_audio_weigh_volume > 0 && w3_audio_ready && w3_audio_codec) {
            int applied = -1;
            esp_err_t err = es8311_voice_volume_set(
                w3_audio_codec, w3_audio_weigh_volume, &applied);
            if (err == ESP_OK) err = es8311_voice_mute(w3_audio_codec, false);
            if (err == ESP_OK) w3_audio_beep(1300, 100);
            w3_audio_apply_volume();
        }
        return;
    }

    if (action == W3V03_ACTION_AUDIO_VOLUME) {
        switch (w3_audio_volume) {
            case 0:  w3_audio_volume = 25;  break;
            case 25: w3_audio_volume = 50;  break;
            case 50: w3_audio_volume = 75;  break;
            case 75: w3_audio_volume = 90;  break;
            case 90: w3_audio_volume = 100; break;
            default: w3_audio_volume = 0;   break;
        }

        const bool saved =
            w3_audio_volume_save();

        const bool applied =
            w3_audio_ready
                ? w3_audio_apply_volume()
                : false;

        W3_LOG.printf(
            "[W3 AUDIO] volume utilisateur=%d%% saved=%s applied=%s\n",
            w3_audio_volume,
            saved ? "oui" : "non",
            applied ? "oui" : "non"
        );

        lvgl_port_lock(-1);
        w3v03_ui_set_audio_volume(
            w3_audio_volume
        );
        lvgl_port_unlock();

        // Feedback immédiat pour comparer les niveaux.
        if (
            w3_audio_ready &&
            w3_audio_volume > 0
        ) {
            w3_audio_beep(
                1200,
                80
            );
        }

        return;
    }

    if (action == W3V03_ACTION_PAIR_OPEN) {
        lvgl_port_lock(-1);
        w3v03_ui_pair_show((int)W3Pair::state(),W3Pair::code(),
                          W3Pair::message(),W3Pair::has_existing_token());
        w3v03_ui_set_stage(W3V03_STAGE_PAIR_STATION);
        lvgl_port_unlock();
        return;
    }
    if (action == W3V03_ACTION_PAIR_START) {
        // Le serveur n'approuve RIEN ici. Il attend un accord du Web admin.
        W3Pair::start();
        lvgl_port_lock(-1);
        w3v03_ui_pair_show((int)W3Pair::state(),W3Pair::code(),
                          W3Pair::message(),W3Pair::has_existing_token());
        lvgl_port_unlock();
        return;
    }
    if (action == W3V03_ACTION_PAIR_CHECK) {
        W3Pair::service();
        lvgl_port_lock(-1);
        w3v03_ui_pair_show((int)W3Pair::state(),W3Pair::code(),
                          W3Pair::message(),W3Pair::has_existing_token());
        lvgl_port_unlock();
        return;
    }
    if (action == W3V03_ACTION_PAIR_CANCEL) {
        W3Pair::cancel();
        lvgl_port_lock(-1);
        w3v03_ui_bridge_set_base_url(w3_bridge_base_url().c_str());
        w3v03_ui_set_stage(W3V03_STAGE_BRIDGE_SETUP);
        lvgl_port_unlock();
        return;
    }

    if (action == W3V03_ACTION_BRIDGE_OPEN) {
        bridge_setup_last_test_ok = false;
        bridge_setup_last_tested_url = "";

        W3_LOG.print(
            "[W3 NET] Ouverture ecran Bridge cible="
        );
        W3_LOG.println(
            w3_bridge_base_url()
        );

        lvgl_port_lock(-1);

        w3v03_ui_bridge_set_base_url(
            w3_bridge_base_url().c_str()
        );

        w3v03_ui_set_stage(
            W3V03_STAGE_BRIDGE_SETUP
        );

        lvgl_port_unlock();

        return;
    }

    if (action == W3V03_ACTION_BRIDGE_TEST) {
        char raw[128] = {};

        lvgl_port_lock(-1);

        const bool copied =
            w3v03_ui_bridge_copy_base_url(
                raw,
                sizeof(raw)
            );

        if (copied) {
            w3v03_ui_bridge_status(
                "TEST..."
            );
        }

        lvgl_port_unlock();

        if (!copied)
            return;

        const String candidate =
            bridge_setup_normalize(raw);

        if (!candidate.length()) {
            bridge_setup_last_test_ok = false;
            bridge_setup_last_tested_url = "";

            lvgl_port_lock(-1);
            w3v03_ui_bridge_status(
                "Adresse invalide."
            );
            lvgl_port_unlock();

            return;
        }

        const int code =
            bridge_setup_test_health(
                candidate
            );

        bridge_setup_last_test_ok =
            code == 200;

        bridge_setup_last_tested_url =
            bridge_setup_last_test_ok
                ? candidate
                : String();

        W3_LOG.printf(
            "[W3 NET] Test Bridge cible=%s HTTP=%d\n",
            candidate.c_str(),
            code
        );

        char status[112];

        if (code == 200) {
            snprintf(
                status,
                sizeof(status),
                "TEST OK"
            );
        }
        else if (code == -1001) {
            snprintf(
                status,
                sizeof(status),
                "Wi-Fi OFF"
            );
        }
        else {
            snprintf(
                status,
                sizeof(status),
                "ECHEC HTTP %d",
                code
            );
        }

        lvgl_port_lock(-1);
        w3v03_ui_bridge_status(status);
        lvgl_port_unlock();

        return;
    }

    if (action == W3V03_ACTION_BRIDGE_SAVE) {
        w3_backup_last_nfc_hint = w3backup::NfcAssociationHint{};
        char raw[128] = {};

        lvgl_port_lock(-1);

        const bool copied =
            w3v03_ui_bridge_copy_base_url(
                raw,
                sizeof(raw)
            );

        lvgl_port_unlock();

        if (!copied)
            return;

        const String candidate =
            bridge_setup_normalize(raw);

        if (
            !bridge_setup_last_test_ok ||
            candidate !=
                bridge_setup_last_tested_url
        ) {
            lvgl_port_lock(-1);
            w3v03_ui_bridge_status(
                "TEST REQUIS"
            );
            lvgl_port_unlock();
            return;
        }

        if (
            !w3_bridge_set_base_url(
                candidate
            )
        ) {
            lvgl_port_lock(-1);
            w3v03_ui_bridge_status(
                "Erreur sauvegarde NVS."
            );
            lvgl_port_unlock();
            return;
        }

        bridge_ok = true;
        bridge_fail_count = 0;
        last_bridge_check = 0;

        W3_LOG.print(
            "[W3 NET] Bridge sauvegarde : "
        );
        W3_LOG.println(
            w3_bridge_base_url()
        );
        W3_LOG.printf("[W3 P20] Transport Station=%s (aucun fallback implicite)\n",
            w3_bridge_base_url().startsWith("http://") ? "HTTP-LAN" : "HTTPS-CA");

        lvgl_port_lock(-1);

        w3v03_ui_set_network(
            WiFi.status() == WL_CONNECTED,
            true
        );

        w3v03_ui_bridge_status(
            "ENREGISTRE"
        );

        lvgl_port_unlock();

        return;
    }

    if (action == W3V03_ACTION_BRIDGE_FORGET) {
        w3_backup_last_nfc_hint = w3backup::NfcAssociationHint{};
        bridge_setup_last_test_ok = false;
        bridge_setup_last_tested_url = "";

        if (!w3_bridge_clear()) {
            W3_LOG.println(
                "[W3 NET] ERREUR effacement Bridge NVS"
            );

            lvgl_port_lock(-1);
            w3v03_ui_bridge_status(
                "ERREUR NVS"
            );
            lvgl_port_unlock();

            return;
        }

        bridge_ok = false;
        bridge_fail_count = 0;
        last_bridge_check = 0;
        health_known = false;

        W3_LOG.println(
            "[W3 NET] Bridge oublie"
        );

        lvgl_port_lock(-1);

        w3v03_ui_set_network(
            WiFi.status() == WL_CONNECTED,
            false
        );

        w3v03_ui_bridge_set_base_url("");
        w3v03_ui_bridge_status(
            "BRIDGE OUBLIE"
        );

        // Redessine la page avec le champ vide.
        w3v03_ui_set_stage(
            W3V03_STAGE_BRIDGE_SETUP
        );

        lvgl_port_unlock();

        return;
    }
    if (action == W3V03_ACTION_BRIDGE_CLOSE) {
        bridge_setup_last_test_ok = false;
        bridge_setup_last_tested_url = "";

        lvgl_port_lock(-1);

        w3v03_ui_set_stage(
            W3V03_STAGE_HEALTH
        );

        lvgl_port_unlock();

        return;
    }
    if (action == W3V03_ACTION_WIFI_OPEN) {
        W3_LOG.println("[W3 NET] Ouverture ecran Wi-Fi");

        wifi_setup_screen_active = true;
        wifi_setup_connecting = false;
        wifi_setup_selected_index = -1;

        lvgl_port_lock(-1);
        w3v03_ui_set_stage(W3V03_STAGE_WIFI_SETUP);
        lvgl_port_unlock();

        wifi_request_scan();

        return;
    }

    if (action == W3V03_ACTION_WIFI_RESCAN) {
        wifi_request_scan();
        return;
    }

    if (action == W3V03_ACTION_WIFI_FORGET) {
        w3_usb_wifi_abort_for_touchscreen();
        W3_LOG.println(
            "[W3 NET] Demande oubli du reseau Wi-Fi"
        );

        WiFi.disconnect(false, false);

        wifi_credentials_clear_only();

        wifi_ok = false;
        bridge_ok = false;
        bridge_fail_count = 0;
        last_bridge_check = 0;

        wifi_state = W3_WIFI_DISABLED;

        wifi_setup_screen_active = true;
        wifi_setup_connecting = false;
        wifi_setup_selected_index = -1;

        lvgl_port_lock(-1);
        w3v03_ui_set_network(false, false);
        w3v03_ui_set_stage(W3V03_STAGE_WIFI_SETUP);
        w3v03_ui_wifi_status("Aucun reseau enregistre.");
        lvgl_port_unlock();

        wifi_request_scan();

        return;
    }

    if (action == W3V03_ACTION_WIFI_CLOSE) {
        w3_usb_wifi_abort_for_touchscreen();
        W3_LOG.println("[W3 NET] Fermeture ecran Wi-Fi");

        if (wifi_setup_connecting) {
            WiFi.disconnect(false, false);
        }

        wifi_setup_screen_active = false;
        wifi_setup_connecting = false;
        wifi_setup_selected_index = -1;

        // Recharge toujours les derniers identifiants VALIDES du NVS.
        wifi_credentials_loaded = false;
        wifi_credentials_load();
    w3_bridge_runtime_begin();

        if (WiFi.status() != WL_CONNECTED) {
            wifi_ok = false;
            bridge_ok = false;
            wifi_state = W3_WIFI_IDLE;
        }

        // Retour reel a l'accueil : oublier l'etat des panneaux techniques.
        // Sinon auto_scale_screen_service() reste bloque apres une simple
        // visite de Reglages -> Wi-Fi, meme si l'accueil est visible.
        manual_health_screen = false;
        manual_scale_screen = false;
        lvgl_port_lock(-1);
        w3v03_ui_set_stage(W3V03_STAGE_HOME);
        lvgl_port_unlock();
        W3_LOG.println("[W3 UI] accueil restaure apres Wi-Fi; balance auto rearmee sur plateau vide");
        return;
    }

    const int wifi_action = (int)action;

    if (
        wifi_action >=
            W3V03_ACTION_WIFI_NETWORK_BASE &&
        wifi_action <
            W3V03_ACTION_WIFI_NETWORK_BASE +
            wifi_scan_count
    ) {
        const int index =
            wifi_action -
            W3V03_ACTION_WIFI_NETWORK_BASE;

        W3_LOG.print(
            "[W3 NET] Wi-Fi selection SSID="
        );
        W3_LOG.println(
            wifi_scan_ssid[index]
        );

        wifi_setup_selected_index = index;

        lvgl_port_lock(-1);

        w3v03_ui_wifi_network_selected(
            wifi_scan_ssid[index].c_str(),
            wifi_scan_open[index]
        );

        lvgl_port_unlock();

        return;
    }

    if (action == W3V03_ACTION_WIFI_CONNECT) {
        w3_usb_wifi_abort_for_touchscreen();
        const int index =
            wifi_setup_selected_index;

        if (
            index < 0 ||
            index >= wifi_scan_count
        ) {
            return;
        }

        char password[65] = {};

        lvgl_port_lock(-1);

        const bool copied =
            w3v03_ui_wifi_copy_password(
                password,
                sizeof(password)
            );

        lvgl_port_unlock();

        if (!copied) {
            return;
        }

        if (
            !wifi_scan_open[index] &&
            strlen(password) < 8
        ) {
            lvgl_port_lock(-1);
            w3v03_ui_wifi_status(
                "Mot de passe : 8 caracteres minimum."
            );
            lvgl_port_unlock();
            return;
        }

        wifi_ssid =
            wifi_scan_ssid[index];

        wifi_password =
            wifi_scan_open[index]
                ? ""
                : String(password);

        // IMPORTANT :
        // pas de sauvegarde NVS ici.
        // On sauvegarde uniquement apres WL_CONNECTED.
        W3_LOG.print(
            "[W3 NET] Assistant : connexion SSID="
        );
        W3_LOG.println(wifi_ssid);

        WiFi.disconnect(false, false);

        wifi_ok = false;
        bridge_ok = false;
        bridge_fail_count = 0;
        last_bridge_check = 0;

        wifi_state = W3_WIFI_IDLE;
        wifi_setup_connecting = true;

        lvgl_port_lock(-1);
        w3v03_ui_wifi_status(
            "Connexion en cours..."
        );
        lvgl_port_unlock();

        return;
    }

    if (action == W3V03_ACTION_CANCEL) {
        if (nfc_session_owned && !nfc_session_completed) {
            W3_LOG.println("[W3 HMI] Annulation UI ignoree : session NFC physique active");
            return;
        }
        reset_demo();
        return;
    }

    if (
        action == W3V03_ACTION_SHOW_HEALTH &&
        demo_state == D_HOME &&
        !live_session_screen
    ) {
        manual_health_screen = true;
        offline_alert_screen = false;
        ui_show_health();
        return;
    }

    if (
        action == W3V03_ACTION_SHOW_EXISTING_SPOOLS &&
        demo_state == D_HOME &&
        !live_session_screen
    ) {
        existing_spool_from_product = false;
        (void)existing_spools_open();
        return;
    }

    // FIX-N-RF1-UI1 : ne jamais creer une seconde bobine Bambuddy.
    // On quitte proprement la creation et on reutilise la queue NFC
    // Bridge-authoritative (validation UID, ecriture et read-back inchanges).
    if (action == W3V03_ACTION_PRODUCT_EXISTING_SPOOL &&
        demo_state == D_WAIT_CONFIRM && !live_session_screen) {
        if (!wifi_ok || !bridge_ok || dual_pending ||
            nfc_session_owned || existing_spool_waiting_pending) {
            W3_LOG.println("[W3 UI1] Bobine existante refusee : Bridge/session indisponible");
            product_message = "Bridge indisponible ou NFC occupe";
            ui_product();
            return;
        }
        auto_scale_disarm();
        reset_demo();  // invalide les reponses catalogue en vol
        existing_spool_from_product = existing_spools_open();
        if (!existing_spool_from_product)
            W3_LOG.println("[W3 UI1] Liste Bambuddy indisponible, retour Accueil");
        return;
    }

    if (
        action == W3V03_ACTION_EXISTING_SPOOLS_CLOSE &&
        existing_spool_selector_open
    ) {
        lvgl_port_lock(-1);
        w3v03_ui_close_existing_spools();
        lvgl_port_unlock();

        existing_spool_selector_open = false;
        existing_spool_selected_id = 0;
        if (existing_spool_from_product) {
            existing_spool_from_product = false;
            reset_demo();
        } else {
            ui_show_health();
        }
        return;
    }

    if (action == W3V03_ACTION_PREPARED_WEIGH_CONFIRM) {
        w3_p21d_weigh_prepared_spool();return;
    }

    if (
        action == W3V03_ACTION_EXISTING_SPOOL_TAGS_1 ||
        action == W3V03_ACTION_EXISTING_SPOOL_TAGS_2
    ) {
        const int spool_id =
            existing_spool_selected_id;

        const int tag_count =
            action == W3V03_ACTION_EXISTING_SPOOL_TAGS_1
                ? 1
                : 2;

        existing_spool_selected_id = 0;

        lvgl_port_lock(-1);
        w3v03_ui_close_nfc_notice();
        lvgl_port_unlock();

        existing_spool_queue(
            spool_id,
            tag_count
        );
        return;
    }

    if (
        action == W3V03_ACTION_EXISTING_SPOOL_TAGS_CANCEL
    ) {
        existing_spool_selected_id = 0;
        w3_p21d_selected_prepare_state = 0;

        lvgl_port_lock(-1);
        w3v03_ui_close_nfc_notice();
        lvgl_port_unlock();

        existing_spools_show_current();
        return;
    }

    const int existing_spool_raw_action =
        (int)action;

    if (
        existing_spool_selector_open &&
        existing_spool_raw_action >=
            W3V03_ACTION_EXISTING_SPOOL_CHOICE_BASE &&
        existing_spool_raw_action <
            W3V03_ACTION_EXISTING_SPOOL_CHOICE_BASE +
            existing_spool_count
    ) {
        const int index =
            existing_spool_raw_action -
            W3V03_ACTION_EXISTING_SPOOL_CHOICE_BASE;

        existing_spool_ask_tag_count(index);
        return;
    }

    if (action == W3V03_ACTION_NFC_PENDING_LATER) {
        lvgl_port_lock(-1);
        w3v03_ui_ack_nfc_pending_popup();
        lvgl_port_unlock();
        W3_LOG.println("[W3 NFC-DIRTY] notification reportee (aucun job modifie)");
        return;
    }
    if (
        action == W3V03_ACTION_SHOW_NFC_SYNC &&
        demo_state == D_HOME &&
        !live_session_screen
    ) {
        lvgl_port_lock(-1);
        w3v03_ui_ack_nfc_pending_popup();
        lvgl_port_unlock();
        manual_health_screen = false;
        manual_scale_screen = false;
        offline_alert_screen = false;
        offline_saved_screen = false;
        nfc_dirty_screen = true;
        nfc_dirty_selected_index = -1;
        nfc_dirty_left_done = false;
        nfc_dirty_right_done = false;
        nfc_dirty_refused = false;
        nfc_dirty_refresh(true);
        nfc_dirty_show_list();
        return;
    }

    const int nfc_sync_raw_action = (int)action;
    if (
        nfc_dirty_screen &&
        nfc_sync_raw_action >= W3V03_ACTION_NFC_SYNC_CHOICE_BASE &&
        nfc_sync_raw_action < W3V03_ACTION_NFC_SYNC_CHOICE_BASE + W3_NFC_DIRTY_MAX
    ) {
        const int index = nfc_sync_raw_action - W3V03_ACTION_NFC_SYNC_CHOICE_BASE;
        if (index >= 0 && index < nfc_dirty_count) {
            nfc_dirty_select(index);
        }
        return;
    }

    if (
        action == W3V03_ACTION_SHOW_OFFLINE_QUEUE &&
        demo_state == D_HOME && !live_session_screen
    ) {
        const int pending=(int)offline_weight_queue.pendingCount();
        const int review=(int)offline_weight_queue.reviewCount();
        offline_saved_screen=true;
        manual_health_screen=false;
        lvgl_port_lock(-1);
        w3v03_ui_show_offline_saved(offline_weight_queue.lastGrossG(),
            pending,review,false,nfc_dirty_total);
        lvgl_port_unlock();
        return;
    }

    if (
        action == W3V03_ACTION_SHOW_SCALE &&
        demo_state == D_HOME &&
        !live_session_screen
    ) {
        auto_scale_disarm();
        auto_scale_opened = false;
        manual_scale_screen = true;
        manual_health_screen = false;
        offline_alert_screen = false;
        ui_stage(W3V03_STAGE_SCALE);
        ui_scale();
        return;
    }

    // V1.8.89 : recuperation exceptionnelle du zero, independante de CALIBRER.
    // Aucun I2C depuis le callback LVGL : actions traitees par cette tache.
    if (action == W3V03_ACTION_ZERO_OPEN && manual_scale_screen &&
        demo_state == D_HOME && !nfc_session_owned && !dual_pending &&
        !nfc_maintenance_scan_active && !w3_m5_u177_cal_busy() && !tare_overlay_active && !cal_wait_active) {
        auto_scale_opened = false;
        auto_tare_pending = false;
        zero_touch_active = true;
        zero_touch_processing = false;
        zero_touch_result = 0;
        zero_touch_result_message = "";
        zero_touch_feedback = "";
        zero_touch_last_ui_ms = millis();
        ui_zero_recovery();
        ui_stage(W3V03_STAGE_ZERO_RECOVERY);
        return;
    }
    if (zero_touch_active) {
        if (action == W3V03_ACTION_ZERO_CANCEL) {
            if (zero_touch_processing || w3_m5_u177_cal_busy()) return;
            // Apres CAL OK/ECHEC, bouton Retour : ne pas afficher
            // un faux message d'annulation d'une tare deja terminee.
            if (!zero_touch_result &&
                !w3_m5_u177_zero_action(W3U177ZeroAction::Cancel)) return;
            zero_touch_active = false;
            zero_touch_result = 0;
            ui_stage(W3V03_STAGE_SCALE);
            ui_scale();
            return;
        }
        if (zero_touch_processing || zero_touch_result) return;
        W3U177ZeroAction command = W3U177ZeroAction::Prepare;
        bool expected = false;
        if (action == W3V03_ACTION_ZERO_PREPARE) {
            command = W3U177ZeroAction::Prepare;
            expected = true;
        } else if (action == W3V03_ACTION_ZERO_LOAD) {
            command = W3U177ZeroAction::Load;
            expected = true;
        } else if (action == W3V03_ACTION_ZERO_CONFIRM) {
            command = W3U177ZeroAction::Confirm;
            expected = true;
        }
        if (expected) {
            const bool accepted = w3_m5_u177_zero_action(command);
            W3U177ZeroStatus feedback;
            w3_m5_u177_zero_status(feedback);
            zero_touch_feedback = accepted ? "" : String(feedback.message);
            if (accepted && command == W3U177ZeroAction::Confirm)
                zero_touch_processing = true;
            ui_zero_recovery();
        }
        return;
    }

    // CALIBRATION M5 U177 : la validation des poids NFC est automatiquement
    // suspendue pendant la tare et la calibration.
    if (action == W3V03_ACTION_CAL_OPEN && manual_scale_screen) {
        auto_scale_opened = false;
        auto_tare_pending = false;
        cal_wait_active = false;
        cal_step = 0;
        cal_ref_text[0] = 0;
        cal_reference_g = cal_measured_g = cal_old_gap = cal_new_gap = cal_verified_g = 0;
        cal_status = "Retirer tous les objets";
        ui_calibration();
        ui_stage(W3V03_STAGE_SCALE_CAL);
        return;
    }
    if (manual_scale_screen && action == W3V03_ACTION_CAL_CLOSE) {
        // Refuser de quitter lors d'une ecriture ou restauration du GAP.
        if (w3_m5_u177_cal_busy() || cal_wait_active) return;
        cal_status = "";
        ui_stage(W3V03_STAGE_SCALE);
        ui_scale();
        return;
    }
    if (manual_scale_screen && action == W3V03_ACTION_CAL_TARE && cal_step == 0) {
        if (w3_m5_u177_cal_start_tare())
            cal_status = "Controle du plateau vide...";
        else cal_status = "Capteur indisponible. Reessayer.";
        ui_calibration();
        return;
    }
    const int digit_action = (int)action;
    if (manual_scale_screen && cal_step == 1 &&
        digit_action >= W3V03_ACTION_CAL_DIGIT_BASE &&
        digit_action <= W3V03_ACTION_CAL_DIGIT_BASE + 9) {
        const int digit = digit_action - W3V03_ACTION_CAL_DIGIT_BASE;
        const size_t n = strlen(cal_ref_text);
        if (n < 4 && (n != 0 || digit != 0)) {
            cal_ref_text[n] = (char)('0' + digit);
            cal_ref_text[n+1] = 0;
        }
        cal_status = "";
        ui_calibration();
        return;
    }
    if (manual_scale_screen && cal_step == 1 && action == W3V03_ACTION_CAL_ERASE) {
        const size_t n = strlen(cal_ref_text);
        if (n > 0) cal_ref_text[n-1] = 0;
        cal_status = "";
        ui_calibration();
        return;
    }
    if (manual_scale_screen && cal_step == 1 && action == W3V03_ACTION_CAL_NEXT) {
        const int ref = atoi(cal_ref_text);
        if (ref < 100 || ref > 4000) cal_status = "Poids valide : 100 a 4000 g";
        else {
            cal_reference_g = (float)ref;
            cal_step = 2;
            cal_wait_active = false;
            cal_status = "";
        }
        ui_calibration();
        return;
    }
    if (manual_scale_screen && action == W3V03_ACTION_CAL_BACK) {
        if (w3_m5_u177_cal_busy() || cal_wait_active) return;
        if (cal_step == 2) cal_step = 1;
        else if (cal_step == 3) cal_step = 2;
        cal_status = "GAP inchange. Vous pouvez recommencer.";
        ui_calibration();
        return;
    }
    if (manual_scale_screen && action == W3V03_ACTION_CAL_MEASURE && cal_step == 2) {
        if (cal_wait_active || w3_m5_u177_cal_busy()) return;
        W3M5U177View state;
        w3_m5_u177_get_view(state);
        if (!state.online || !state.valid || state.weight_g < 100.0f) {
            cal_status = "Bobine non detectee : posez-la puis reessayez.";
        } else if (cal_reference_g < 100.0f || cal_reference_g > 4000.0f) {
            cal_status = "Poids de reference invalide.";
        } else {
            cal_wait_active = true;
            cal_wait_start_ms = millis();
            cal_wait_last_seconds = 5;
            cal_status = "";
            W3_LOG.println("[W3 M5 U177] Bobine posee : attente 5 s");
        }
        ui_calibration();
        return;
    }
    if (manual_scale_screen && action == W3V03_ACTION_CAL_APPLY && cal_step == 3) {
        if (w3_m5_u177_cal_start_apply(cal_reference_g, cal_old_gap, cal_new_gap))
            cal_status = "Verification avant enregistrement...";
        else cal_status = "Calibration non disponible. Refaire MESURER.";
        ui_calibration();
        return;
    }

    if (action == W3V03_ACTION_ZERO_AUTO_TOGGLE && manual_scale_screen &&
        !w3_m5_u177_cal_busy() && !tare_overlay_active && !zero_touch_active) {
        const bool next = !zero_auto_enabled;
        Preferences prefs;
        if (prefs.begin("w3autoz0", false)) {
            const bool saved = prefs.putBool("enabled", next) == 1;
            prefs.end();
            if (saved) {
                zero_auto_enabled = next;
                zero_auto_stable_since_ms = 0;
                zero_auto_last_seen_ms = 0;
                W3_LOG.printf("[W3 ZERO AUTO] Option %s\n", next ? "ACTIVE" : "DESACTIVEE");
                lvgl_port_lock(-1);
                w3v03_ui_set_zero_auto(next);
                lvgl_port_unlock();
            }
        }
        return;
    }

    if (
        action == W3V03_ACTION_TARE_SCALE &&
        manual_scale_screen
    ) {
        if (!w3_m5_u177_cal_busy() && !tare_overlay_active) {
            auto_tare_pending = false;
            tare_start_ui(false);
        }
        return;
    }

    if (action == W3V03_ACTION_SCALE_SIM_EMPTY && manual_scale_screen) {
        scale.setSimulatedWeight(0.0f, true);
        W3_LOG.println("[W3 SCALE] simulation -> vide 0 g");
        ui_scale();
        return;
    }

    if (action == W3V03_ACTION_SCALE_SIM_SPOOL && manual_scale_screen) {
        scale.setSimulatedWeight(842.0f, true);
        W3_LOG.println("[W3 SCALE] simulation -> bobine 842 g stable");
        ui_scale();
        return;
    }

    if (action == W3V03_ACTION_SCALE_SIM_USED && manual_scale_screen) {
        scale.setSimulatedWeight(731.0f, true);
        W3_LOG.println("[W3 SCALE] simulation -> bobine 731 g stable");
        ui_scale();
        return;
    }

    if (action == W3V03_ACTION_SCALE_SIM_MINUS_10 && manual_scale_screen) {
        const float current_g = scale.state().weight_g;
        const float next_g = max(0.0f, current_g - 10.0f);
        scale.setSimulatedWeight(next_g, true);
        W3_LOG.printf("[W3 SCALE] simulation -10 g -> %.0f g stable\n", (double)next_g);
        ui_scale();
        return;
    }

    if (action == W3V03_ACTION_SCALE_SIM_PLUS_10 && manual_scale_screen) {
        const float current_g = scale.state().weight_g;
        const float next_g = min(5000.0f, current_g + 10.0f);
        scale.setSimulatedWeight(next_g, true);
        W3_LOG.printf("[W3 SCALE] simulation +10 g -> %.0f g stable\n", (double)next_g);
        ui_scale();
        return;
    }

    if (action == W3V03_ACTION_NFC_OVERRIDE && manual_scale_screen) {
        const uint32_t now = millis();
        if (deadline_active(now, nfc_manual_until_ms)) {
            nfc_manual_until_ms = 0;
            W3_LOG.println("[W3 NFC] override manuel OFF");
        } else {
            nfc_manual_until_ms = now + W3_NFC_MANUAL_MS;
            W3_LOG.println("[W3 NFC] override manuel ON (30 s)");
        }
        nfc_ui_state_known = false;
        return;
    }

    if (action == W3V03_ACTION_BACK_HOME) {
        // Respecter le choix de retour : pas de nouvelle ouverture tant que
        // la charge actuelle n'a pas ete retiree de la balance.
        auto_scale_disarm();
        auto_scale_opened = false;
        reset_demo();
        return;
    }

    if (
        action == W3V03_ACTION_START_DEMO &&
        demo_state == D_HOME &&
        !live_session_screen
    ) {
        start_demo();
        return;
    }

    int raw_action = (int)action;

    if (
        raw_action >= W3V03_ACTION_PRODUCT_FAVORITE_BASE &&
        raw_action < W3V03_ACTION_PRODUCT_FAVORITE_BASE + PRODUCT_MAX_SELECTOR_ITEMS &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_toggle_facet_favorite(
            raw_action - W3V03_ACTION_PRODUCT_FAVORITE_BASE
        );
        return;
    }

    if (
        raw_action >= W3V03_ACTION_PRODUCT_CHOICE_BASE &&
        raw_action < W3V03_ACTION_PRODUCT_CHOICE_BASE + PRODUCT_MAX_SELECTOR_ITEMS &&
        demo_state == D_WAIT_CONFIRM
    ) {
        product_apply_choice(
            raw_action - W3V03_ACTION_PRODUCT_CHOICE_BASE
        );
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_SELECTOR_CANCEL &&
        demo_state == D_WAIT_CONFIRM
    ) {
        product_selector = PRODUCT_SELECTOR_NONE;
        lvgl_port_lock(-1);
        w3v03_ui_close_product_selector();
        lvgl_port_unlock();
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_BRAND &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_show_selector(PRODUCT_SELECTOR_BRAND, "Choisir la marque");
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_MATERIAL &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_show_selector(PRODUCT_SELECTOR_MATERIAL, "Choisir la matiere");
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_SUBTYPE &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_show_selector(PRODUCT_SELECTOR_SUBTYPE, "Choisir la gamme");
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_COLOR &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_show_selector(PRODUCT_SELECTOR_COLOR, "Choisir la couleur");
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_CORE &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        product_show_selector(PRODUCT_SELECTOR_CORE, "Choisir la bobine");
        return;
    }

    if (
        action == W3V03_ACTION_PRODUCT_RESET_FILTERS &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading
    ) {
        // FIX-D: never allocate a 135 KiB body/JSON worker under the
        // already fragmented catalogue TLS heap just to clear selections.
        if (!w3_p21_reset_to_initial_facets()) {
            w3_p15_latest_filter_valid=false;
            product_ready=false;
            product_loading=false;
            product_message="Reset indisponible - Retour puis rouvrir Nouvelle bobine";
            W3_LOG.println("[W3 P21] Reset refuse: snapshot initial absent/invalide (aucun GET)");
            ui_product();
        }
        return;
    }


    if (
        action == W3V03_ACTION_PRODUCT_CORE_WEIGHT &&
        demo_state == D_WAIT_CONFIRM &&
        !product_loading &&
        product_core.length()
    ) {
        lvgl_port_lock(-1);
        w3v03_ui_show_product_weight_editor();
        lvgl_port_unlock();
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_MINUS_10
    ) {
        product_adjust_weight(-10);
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_MINUS_1
    ) {
        product_adjust_weight(-1);
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_PLUS_1
    ) {
        product_adjust_weight(1);
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_PLUS_10
    ) {
        product_adjust_weight(10);
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_RESET
    ) {
        product_reset_weight_override();
        return;
    }

    if (
        demo_state == D_WAIT_CONFIRM &&
        action == W3V03_ACTION_PRODUCT_WEIGHT_CLOSE
    ) {
        lvgl_port_lock(-1);
        w3v03_ui_close_product_weight_editor();
        lvgl_port_unlock();
        return;
    }

    if (demo_state == D_WAIT_CONFIRM && product_preparation_mode) {
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_EDIT) {
            lvgl_port_lock(-1);
            w3v03_ui_show_product_nominal_editor();
            lvgl_port_unlock();
            return;
        }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_MINUS_100) { w3_p21_adjust_nominal(-100); return; }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_PLUS_100) { w3_p21_adjust_nominal(100); return; }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_MINUS_500) { w3_p21_adjust_nominal(-500); return; }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_PLUS_500) { w3_p21_adjust_nominal(500); return; }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_RESET) { w3_p21_nominal_weight_g=1000; ui_product(); return; }
        if (action == W3V03_ACTION_PRODUCT_NOMINAL_CLOSE) {
            lvgl_port_lock(-1); w3v03_ui_close_product_nominal_editor();lvgl_port_unlock();return;
        }
    }

    if (
        action == W3V03_ACTION_CONFIRM_PRODUCT &&
        demo_state == D_WAIT_CONFIRM &&
        product_ready &&
        !product_loading
    ) {
        // P19: liberer les buffers TLS du catalogue AVANT d'armer les
        // transactions NFC / Bambuddy synchrones.
        w3_p19_catalog_close_if_idle("avant-encodage");
        begin_encoding();
        return;
    }

    if (
        action == W3V03_ACTION_NEW_SPOOL &&
        demo_state == D_FINISHED
    ) {
        W3_LOG.println("[W3 HMI] Nouvelle bobine -> nouveau parcours");
        start_demo();
        return;
    }
}

static void tick_demo() {
    uint32_t now = millis();
    uint32_t elapsed = now - state_started;

    switch (demo_state) {
        case D_HOME:
            break;

        case D_WEIGHT_RAMP: {
            const w3::ScaleState& scale_state = scale.state();
            const bool usable = (
                scale_state.online &&
                scale_state.valid &&
                !scale_state.fault
            );
            const int value = usable
                ? max(0, (int)lroundf(scale_state.weight_g))
                : 0;

            if (value != demo_weight || scale_state.stable) {
                demo_weight = value;
                ui_weight(demo_weight, usable && scale_state.stable);
            }

            if (usable && scale_state.stable && demo_weight > 20) {
                if (nfc_session_stable_since_ms == 0)
                    nfc_session_stable_since_ms = now;
            } else {
                nfc_session_stable_since_ms = 0;
            }

            if (
                nfc_session_stable_since_ms != 0 &&
                now - nfc_session_stable_since_ms >= 800
            ) {
                ui_weight(demo_weight, true);
                demo_state = D_WEIGHT_STABLE;
                state_started = now;
            }
            break;
        }

        case D_WEIGHT_STABLE:
            if (elapsed >= 350) {
                product_preparation_mode = false;
                product_preparation_stable_since_ms = 0;
                demo_state = D_WAIT_CONFIRM;
                state_started = now;
                product_loading = true;
                product_ready = false;
                product_message = "Chargement du catalogue Bambuddy...";
                ui_stage(W3V03_STAGE_PRODUCT);
                ui_product();
                product_load_initial();
            }
            break;

        case D_WAIT_CONFIRM:
            // P12 : si la page a ete ouverte hors ligne, un seul nouvel essai
            // est autorise apres retour du Bridge (30 s entre deux tentatives).
            if (w3_p12_catalog_retry_needed && product_brand_count==0 &&
                !w3_p15_retry_pending && !w3_p13_running && !w3_p13_queued &&
                !product_loading && product_selector==PRODUCT_SELECTOR_NONE &&
                wifi_ok && bridge_ok && !product_brand.length() &&
                !product_material.length() && !product_color.length() &&
                (uint32_t)(now-w3_p12_last_catalog_retry_ms)>=30000UL) {
                w3_p12_last_catalog_retry_ms=now;
                W3_LOG.println("[W3 P15] reconnexion : catalogue vide, nouvel essai");
                w3_p13_queue(W3_P13_INITIAL,true);
                product_message="Chargement du catalogue Bambuddy...";
                ui_product();
            }
            if (product_preparation_mode) {
                const w3::ScaleState& scale_state = scale.state();
                const bool usable = (
                    scale_state.online &&
                    scale_state.valid &&
                    !scale_state.fault &&
                    scale_state.stable &&
                    scale_state.weight_g > 20.0f
                );

                if (usable) {
                    if (product_preparation_stable_since_ms == 0)
                        product_preparation_stable_since_ms = now;
                } else {
                    product_preparation_stable_since_ms = 0;
                }

                if (
                    product_preparation_stable_since_ms != 0 &&
                    now - product_preparation_stable_since_ms >= 800
                ) {
                    demo_weight = max(0, (int)lroundf(scale_state.weight_g));
                    product_preparation_mode = false;
                    product_preparation_stable_since_ms = 0;
                    product_ready = (
                        w3_p15_latest_filter_valid &&
                        product_brand.length() &&
                        product_material.length() &&
                        product_color.length() &&
                        product_core.length() &&
                        product_core_catalog_id > 0 &&
                        demo_weight > 20
                    );
                    product_update_message(true);
                    ui_product();
                    W3_LOG.printf(
                        "[W3 HMI] Preparation -> pesee acquise %d g, creation rearmee\n",
                        demo_weight
                    );
                }
            }
            break;

        case D_LEFT_WRITE:
            if (nfc_session_owned) break;
            if (elapsed >= 1350) {
                ui_encoding(2, 0);
                demo_state = D_LEFT_DONE;
                state_started = now;
            }
            break;

        case D_LEFT_DONE:
            if (nfc_session_owned) break;
            if (elapsed >= 350) {
                ui_encoding(2, 1);
                demo_state = D_RIGHT_WRITE;
                state_started = now;
            }
            break;

        case D_RIGHT_WRITE:
            if (nfc_session_owned) break;
            if (elapsed >= 1350) {
                ui_encoding(2, 2);
                demo_state = D_DONE;
                state_started = now;
            }
            break;

        case D_DONE:
            if (elapsed >= 100) {
                // Le dual write principal est termine, mais les 32 octets du
                // bloc poids dynamique (pages 112/120) doivent encore etre
                // synchronises sur les DEUX tags avant d'autoriser le retrait.
                //
                // Les anciens parcours de demonstration sans vraie bobine
                // conservent leur comportement historique.
                const bool physical_nfc_session =
                    nfc_session_completed && nfc_session_spool_id > 0;

                if (!physical_nfc_session) {
                    ui_stage(W3V03_STAGE_DONE);
                    demo_state = D_FINISHED;
                    nfc_session_owned = false;
                    state_started = now;
                    W3_LOG.println("[W3 HMI] Etat final stable");
                    break;
                }

                // Liberer les lecteurs pour nfc_weight_sync_service().
                if (nfc_session_owned) {
                    nfc_session_owned = false;
                    W3_LOG.println(
                        "[W3 HMI] Ecriture principale terminee -> finalisation poids LEFT+RIGHT"
                    );
                }

                const String current_pair = station_pair_key();
                const bool weight_finalized =
                    current_pair.length() &&
                    weight_sync.pair == current_pair &&
                    weight_sync.measured &&
                    weight_sync.left_done &&
                    weight_sync.right_done;

                if (!weight_finalized) break;

                // C'est seulement ici que TOUT est termine :
                // image principale + verification + bloc poids LEFT + RIGHT.
                if (w3_p6_create_confirm_ms && !w3_p6_create_done_logged) {
                    W3_LOG.printf("[W3 BENCH-P6] creation COMPLETE spool=%d confirm->complete=%lums UI->complete=%lums\n",
                                  nfc_session_spool_id,
                                  (unsigned long)(millis()-w3_p6_create_confirm_ms),
                                  (unsigned long)(millis()-w3_p6_create_opened_ms));
                    w3_p6_create_done_logged=true;
                }
                ui_stage(W3V03_STAGE_DONE);
                demo_state = D_FINISHED;
                state_started = now;

                W3_LOG.printf(
                    "[W3 HMI] Ecriture + controles + poids termines (%d g) -> retrait autorise\n",
                    weight_sync.sent_g
                );

                W3_LOG.println(
                    "[W3 AUDIO] NFC + POIDS COMPLETE -> BEEP"
                );
                w3_audio_beep();
            }
            break;

        case D_FINISHED:
            // Pas de minuterie de choix : conserver le resultat de creation
            // tant que la bobine est posee sur le plateau.
            if (nfc_session_completed && nfc_session_spool_id > 0) {
                dest_new_spool(nfc_session_spool_id);
                // dest_removed_service gere Stock au retrait et page Accueil.
            } else if (elapsed >= 1800) {
                reset_demo(); // historique demo sans creation verifiee
            }
            break;
    }
}

// V1.8.94P : les travaux HTTP de fond sont des snapshots immuables.
// Le worker n'accede JAMAIS aux etats Scale/NFC/UI/Preferences ; les
// reponses sont reintegrees sur app_task avec garde d'epoch et de contexte.
static bool w3_p_bg_pending = false;
static uint32_t w3_p_bg_epoch = 1;
static uint32_t w3_p_bg_last_dropped_ms = 0;
static uint32_t w3_p_bg_sent_ms = 0;
static uint32_t w3_p_bg_dirty_snapshot_ms = 0;
static String w3_p_bg_auth_sent;
// P5 : le pont Debian peut etre sain alors que la pile TLS ESP ne sait
// plus ouvrir de socket. Un circuit-breaker revient au transport local.
static uint32_t w3_p5_worker_cooldown_until=0;
static uint8_t w3_p5_worker_tls_errors=0;

static void w3_p_bg_invalidate(const char* why) {
    ++w3_p_bg_epoch; // requete deja envoyee peut terminer, mais sa reponse sera ignoree
    if (!w3_p_bg_epoch) ++w3_p_bg_epoch;
    W3_LOG.printf("[W3 PERF-P] epoch=%lu invalidate=%s\n",
        (unsigned long)w3_p_bg_epoch, why);
}

static void w3_p_ensure_ntp() {
    // Le premier HTTPS ne peut pas verifier la CA avant NTP.
    // Amorcer uniquement depuis app_task, jamais dans le worker.
    static bool requested=false;
    static String gateway;
    if (time(nullptr) < 1760000000 && !requested &&
        WiFi.status()==WL_CONNECTED) {
        gateway=WiFi.gatewayIP().toString();
        configTime(0,0,gateway.c_str(),"pool.ntp.org","time.cloudflare.com");
        requested=true;
        W3_LOG.println("[W3 PERF-P] synchronisation heure TLS lancee");
    }
}

static bool w3_p_bg_post(W3BgKind kind, const String& route,
                         const String& payload = String()) {
    if (w3_p_bg_pending || !wifi_ok || !w3_bridge_configured() ||
        !w3_bg_ready()) return false;
    // Les requetes de fond ordinaires ne remplacent pas les autorisations
    // obligatoires. La connexion de fond est volontairement best-effort.
    if (w3_bridge_base_url().startsWith("https://")) {
        w3_p_ensure_ntp();
        if (time(nullptr) < 1760000000) return false;
    }
    const String url = w3_bridge_url(route.c_str());
    const String token = w3_bridge_auth_token_snapshot();
    const String push_token = kind == W3_BG_LIVE ? String(W3_SCALE_PUSH_TOKEN) : String();
    if (!w3_bg_submit(kind, w3_p_bg_epoch, url, token, payload, push_token)) return false;
    w3_p_bg_pending = true;
    w3_p_bg_sent_ms = millis();
    w3_p_bg_auth_sent = token;
    return true;
}

static void w3_p_bg_poll() {
    W3BgResult* result = w3_bg_receive();
    if (!result) return;
    if(w3_backup_runtime_consume(*result)) {w3_bg_release(result);return;}
    if(!w3_p_bg_pending) {w3_bg_release(result);return;}
    w3_p_bg_pending = false;
    const bool context_ok = result->epoch == w3_p_bg_epoch && wifi_ok &&
        w3_bridge_configured() &&
        w3_p_bg_auth_sent == w3_bridge_auth_token_snapshot() &&
        String(result->url).startsWith(w3_bridge_base_url() + "/") &&
        (uint32_t)(millis()-w3_p_bg_sent_ms) < 7000UL;
    w3_p_bg_auth_sent = String();
    if (!context_ok) {
        const uint32_t now = millis();
        if (!w3_p_bg_last_dropped_ms || now-w3_p_bg_last_dropped_ms > 5000UL) {
            W3_LOG.println("[W3 PERF-P] reponse ancienne ignoree (Wi-Fi/Bridge/config)");
            w3_p_bg_last_dropped_ms = now;
        }
        w3_bg_release(result);
        return;
    }
    const int code = result->code;
    const String body = code == 200 ? String(result->body) : String();
    switch (result->kind) {
        case W3_BG_HEALTH:
            if (code == 200) {
                bridge_fail_count=0;
                bridge_ok=true;
            } else if (bridge_fail_count < 255) {
                ++bridge_fail_count;
                if (bridge_fail_count >= 3) bridge_ok=false;
            }
            W3_LOG.printf("[W3 HMI] Bridge HTTP %d / fails=%u\n",
                code,(unsigned)bridge_fail_count);
            break;
        case W3_BG_LIVE:
            if (code != 200) {
                static uint32_t last_warn_ms = 0;
                if (!last_warn_ms || millis()-last_warn_ms >= 30000UL) {
                    W3_LOG.printf("[W3 SCALE-LIVE] Bridge HTTP %d\n",code);
                    last_warn_ms=millis();
                }
            }
            break;
        case W3_BG_SYNC:
            w3_p_apply_sync_status(code,body);
            break;
        case W3_BG_DIRTY:
            // Ne jamais reconstruire un menu NFC selectionne avec une reponse
            // perimee. Forcage UI continuera via nfc_dirty_refresh(true).
            if (nfc_dirty_selected_index < 0 &&
                nfc_dirty_last_check_ms == w3_p_bg_dirty_snapshot_ms)
                w3_p_apply_nfc_dirty(code,body,false);
            break;
        case W3_BG_DUAL:
            // Un polling de repos ne peut PAS annuler une nouvelle session.
            if (!dual_pending && !nfc_session_owned &&
                !existing_spool_waiting_pending && !nfc_bridge_session_active)
                w3_p_dual_apply_response(code,body);
            break;
    }
    W3_LOG.printf("[W3 PERF-P] bg-%s=%lums http=%d loop=libre\n",
        w3_bg_name(result->kind), (unsigned long)result->duration_ms, code);
    // FIX-N: the two-minute circuit breaker protects repeated TLS failures.
    // In explicit HTTP-LAN mode there is no TLS handshake to exhaust memory;
    // keep the worker available to recover naturally when the LAN returns.
    const bool bridge_tls = w3_bridge_base_url().startsWith("https://");
    if (!bridge_tls || code==200) w3_p5_worker_tls_errors=0;
    else if (code==-1 && w3_p5_worker_tls_errors < 255)
        ++w3_p5_worker_tls_errors;
    if (bridge_tls && w3_p5_worker_tls_errors>=3) {
        // Le worker n'est jamais detruit pendant un HTTPS actif.
        // La requete vient d'etre terminee et son resultat publie.
        w3_p5_worker_cooldown_until=millis()+120000UL;
        w3_bg_stop_async();
        w3_p_bg_invalidate("p5-tls-circuit-breaker");
        W3_LOG.println("[W3 PERF-P5] 3 refus TLS successifs: worker arret cooperatif, secours foreground 120s");
        w3_p5_worker_tls_errors=0;
    }
    if (code < 0) {
        static uint32_t last_tls_diag_ms=0;
        const uint32_t now=millis();
        if (!last_tls_diag_ms || now-last_tls_diag_ms>=10000UL) {
            W3_LOG.printf("[W3 TLS-DIAG] worker http=%d wifi=%d int_free=%u int_largest=%u\n",
                code, result->wifi_status, (unsigned)result->internal_free,
                (unsigned)result->internal_largest);
            last_tls_diag_ms=now;
        }
    }
    w3_bg_release(result);
}

// P21E: while the manual "A PESER" popup is open, the TLS/HTTP background
// worker is intentionally stopped by the load safety policy. Publish a
// read-only U177 snapshot on the existing foreground route at a low rate.
// The routine is NEVER called while a dual NFC job is active and inherits
// the existing 300ms connect / 650ms request timeouts.
static void w3_p21e_prepared_weight_service() {
    if (existing_spool_selected_id <= 0 || w3_p21d_selected_prepare_state != 1)
        return;
    const auto& s=scale.state();
    const bool valid = !scale.isSimulated() && s.online && s.valid &&
        s.tare_ok && s.cal_ok && !s.fault && !auto_tare_pending &&
        !w3_m5_u177_cal_busy() && isfinite(s.weight_g);
    lvgl_port_lock(-1);
    const bool shown=w3v03_ui_update_prepared_spool_weight(
        valid ? (int)lroundf(s.weight_g) : 0, valid, valid && s.stable);
    lvgl_port_unlock();
    if (!shown || !wifi_ok || !bridge_ok || dual_pending ||
        nfc_session_owned || nfc_bridge_session_active ||
        nfc_maintenance.active || nfc_maintenance_scan_active ||
        w3_bg_active() || w3_p21e_post_encode_hold) return;
    static uint32_t last_push_ms=0;
    const uint32_t now=millis();
    if (last_push_ms && (uint32_t)(now-last_push_ms)<4000UL) return;
    last_push_ms=now;
    scale_live_web_service(); // read-only Web telemetry, no Bambuddy mutation
    W3_LOG.printf("[W3 P21E] U177 live prepared spool=%d gross=%.1fg stable=%d\n",
        existing_spool_selected_id,(double)s.weight_g,(int)s.stable);
}

static bool w3_p_bg_submit_live() {
    static uint32_t last_attempt_ms = 0;
    const uint32_t now=millis();
    if (last_attempt_ms && now-last_attempt_ms < 2000UL) return false;
    if (!wifi_ok || !bridge_ok || scale.isSimulated() ||
        nfc_session_owned || nfc_bridge_session_active || dual_pending ||
        nfc_maintenance_scan_active || w3_m5_u177_cal_busy()) return false;
    const w3::ScaleState& state=scale.state();
    const bool ready=state.online && state.valid && state.tare_ok &&
        state.cal_ok && !state.fault && !auto_tare_pending;
    String payload="{\"source\":\"u177\",\"weight_g\":";
    payload += ready ? String(state.weight_g,2) : String("null");
    payload += String(",\"online\":")+(state.online?"true":"false");
    payload += String(",\"valid\":")+(ready?"true":"false");
    payload += String(",\"stable\":")+(ready && state.stable?"true":"false");
    payload += String(",\"tare_ok\":")+(state.tare_ok?"true":"false");
    payload += String(",\"cal_ok\":")+(state.cal_ok?"true":"false");
    payload += String(",\"fault\":")+(state.fault?"true":"false");
    payload += "}";
    if (w3_p_bg_post(W3_BG_LIVE,"/api/station/scale/live",payload)) {
        last_attempt_ms=now;
        return true;
    }
    return false;
}

static bool w3_p_bg_submit_health() {
    const uint32_t now=millis();
    if (last_bridge_check && now-last_bridge_check < 10000UL) return false;
    if (w3_p_bg_post(W3_BG_HEALTH,"/api/health")) {
        last_bridge_check=now;
        return true;
    }
    return false;
}

static bool w3_p_bg_submit_sync() {
    const uint32_t now=millis();
    if (!bridge_ok || (last_sync_status_check &&
        now-last_sync_status_check < 5000UL)) return false;
    if (w3_p_bg_post(W3_BG_SYNC,"/api/offline-weight/sync-status")) {
        last_sync_status_check=now;
        return true;
    }
    return false;
}

static bool w3_p_bg_submit_dirty() {
    const uint32_t now=millis();
    if (!bridge_ok || nfc_dirty_selected_index >= 0 ||
        (nfc_dirty_last_check_ms && now-nfc_dirty_last_check_ms < 5000UL))
        return false;
    if (w3_p_bg_post(W3_BG_DIRTY,"/api/station/nfc/weight-dirty")) {
        nfc_dirty_last_check_ms=now;
        w3_p_bg_dirty_snapshot_ms=now;
        return true;
    }
    return false;
}

static bool w3_p_bg_submit_dual() {
    const uint32_t now=millis();
    if (!bridge_ok || dual_pending || nfc_session_owned ||
        existing_spool_waiting_pending || nfc_bridge_session_active ||
        (last_dual_status_check && now-last_dual_status_check < 2000UL))
        return false;
    if (w3_p_bg_post(W3_BG_DUAL,"/api/nfc/dual/status")) {
        last_dual_status_check=now;
        return true;
    }
    return false;
}

// V1.8.94P : one background HTTPS snapshot queued per scheduling slot.
// Pure I/O is isolated on core1; result interpretation remains in app_task.
// Authoritative Bambuddy / PN532 / NVS writes remain synchronous and unchanged.
static uint32_t w3_p3_last_load_ms = 0;
static void w3_p3_worker_lifecycle() {
    const uint32_t now=millis();
    const auto& s=scale.state();
    const bool loaded = (s.online && s.valid && !s.fault &&
        ((isfinite(s.instant_g) && s.instant_g >= 25.0f) ||
         (isfinite(s.weight_g) && s.weight_g >= 25.0f))) ||
        nfc.left().tag().present || nfc.right().tag().present ||
        w3_u177_auto_started || nfc_session_owned || dual_pending ||
        nfc_maintenance.active || nfc_maintenance_scan_active ||
        nfc_dirty_selected_index >= 0 || demo_state == D_WAIT_CONFIRM ||
        w3_p13_running || w3_p13_queued;
    // Detect completed shutdown, ensuring old results/requests cannot
    // be confused with snapshots created by a replacement worker.
    if (w3_p3_stop_announced && !w3_bg_active()) {
        w3_p3_last_stop_ms=now;
        w3_p3_stop_announced=false;
        w3_p_bg_invalidate("worker-shutdown");
        if (w3_p_bg_pending) {
            w3_p_bg_pending=false;
            w3_p_bg_auth_sent=String();
        }
        W3_LOG.printf("[W3 PERF-P3] worker arrete, TLS interne liberee: free=%u largest=%u\n",
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }

    // P23: if the user opens another page or starts an NFC operation,
    // stop the shared worker cooperatively before P19 can close its socket.
    // The single HTTPS mutex ensures an in-flight GET/POST completes first.
    if (w3_bg_is_shared() && !w3_p22_home_keepalive_allowed(true)) {
        w3_bg_stop_async();
        if (!w3_p3_stop_announced) {
            W3_LOG.println("[W3 P23] shared worker: arret contexte HOME");
            w3_p3_stop_announced=true;
        }
        return;
    }
    if (loaded) {
        w3_p3_last_load_ms = now;
        if (w3_bg_active()) {
            w3_bg_stop_async();
            if (!w3_p3_stop_announced) {
                W3_LOG.println("[W3 PERF-P3] charge: arret cooperatif du worker TLS");
                w3_p3_stop_announced=true;
            }
        }
        return;
    }
    // P23: resume the normal Bridge BG lanes over the SAME CA-verified TLS socket
    // while idle HOME. Only queues/task stack are allocated; no new handshake.
    // The callback refuses backup jobs (different pin/origin), and the HOME
    // admission gates must remain true throughout this shared mode.
    if (w3_p22_home_keepalive_allowed()) {
        if (!w3_bg_active()) {
            const size_t free_i=heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            const size_t largest=heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
            // Distinct conservative budget for queues/task bookkeeping: no
            // TLS handshake is attempted by the shared worker.
            if (free_i>=24000U && largest>=6000U &&
                w3_bg_begin_shared()) {
                W3_LOG.printf("[W3 P23] HOME BG partage demarre: int_free=%u largest=%u\n",
                    (unsigned)free_i,(unsigned)largest);
            } else {
                static uint32_t last_note=0;
                if (!last_note || (uint32_t)(now-last_note)>=60000UL) {
                    W3_LOG.printf("[W3 P23] HOME BG partage differe: int_free=%u largest=%u\n",
                        (unsigned)free_i,(unsigned)largest);
                    last_note=now;
                }
            }
        }
        return;
    }
    // Do not repeatedly recreate a TLS task during rapid spool changes;
    // pending durable ACK/Stock calls have priority after real unload.
    const uint32_t since_load = w3_p3_last_load_ms ? now-w3_p3_last_load_ms : now;
    dest_queue_load();
    bool stock_pending=false;
    for (const auto& job: w3_dest_queue)
        if (job.spool_id > 0) { stock_pending=true; break; }
    if (wifi_ok && !w3_bg_active() &&
        (!w3_p5_worker_cooldown_until ||
         (int32_t)(now-w3_p5_worker_cooldown_until)>=0) &&
        !stock_pending &&
        weight_ack_queue.pending()==0 && since_load >= 15000UL &&
        (!w3_p3_last_stop_ms || now-w3_p3_last_stop_ms >= 10000UL)) {
        // P16: la P15 restait coincee a largest=31732 < 33000 apres un
        // catalogue reussi. La pile de la tache IDLE utilise desormais la
        // PSRAM si le core l'autorise, exactement comme le worker catalogue.
        // Une marge de memoire INTERNE demeure obligatoire pour mbedTLS.
        // Sans piles externes, conserver le seuil protecteur de la P15.
        const size_t largest = heap_caps_get_largest_free_block(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        const size_t free_internal = heap_caps_get_free_size(
            MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT);
        // FIX-N: do not require the 26 KiB contiguous TLS handshake budget
        // when the operator has explicitly selected plain HTTP to a private
        // LAN IPv4 endpoint. The HTTP worker still needs a conservative
        // allocation margin for HTTPClient, queues and app activity.
        // When an internal 10 KiB task stack is necessary, keep the original
        // larger guard: otherwise the task itself could exhaust the heap.
        const bool bridge_http_lan =
            w3_bridge_base_url().startsWith("http://") &&
            w3_bridge_url_allowed(w3_bridge_base_url());
#if defined(CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM) && CONFIG_FREERTOS_TASK_CREATE_ALLOW_EXT_MEM
        const size_t min_largest=bridge_http_lan ? 16000U : 26000U;
        const size_t min_internal=bridge_http_lan ? 40000U : 48000U;
#else
        const size_t min_largest=33000U;
        const size_t min_internal=48000U;
#endif
        if (largest < min_largest || free_internal < min_internal) {
            static uint32_t last_warning_ms=0;
            if (!last_warning_ms || now-last_warning_ms>=60000UL) {
                W3_LOG.printf("[W3 FIX-N] %s worker differe: int_free=%u largest=%u minimum=%u/%u\n",
                    bridge_http_lan ? "HTTP-LAN" : "HTTPS-CA",
                    (unsigned)free_internal,(unsigned)largest,
                    (unsigned)min_internal,(unsigned)min_largest);
                last_warning_ms=now;
            }
            return;
        }
        if (w3_bg_begin()) {
            W3_LOG.printf("[W3 FIX-N] bg-IDLE %s relance: free=%u largest=%u\n",
                bridge_http_lan ? "HTTP-LAN" : "HTTPS-CA",
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        } else {
            static uint32_t last_start_error_ms=0;
            if (!last_start_error_ms || now-last_start_error_ms>=30000UL) {
                W3_LOG.println("[W3 P16] bg-IDLE Echec creation worker, aucun changement NVS/NFC");
                last_start_error_ms=now;
            }
        }
    }
}

static uint32_t w3_o_next_background_slot_ms = 0;
static uint32_t w3_o_last_live_loaded_ms = 0;
static uint32_t w3_o_last_loaded_health_ms = 0;
static uint8_t w3_o_background_lane = 0;
static uint32_t w3_o_last_app_loop_ms = 0;

static void w3_o_trace_time(const char* name, uint32_t started_ms) {
    const uint32_t ms = (uint32_t)(millis() - started_ms);
    if (ms >= 450UL) {
        W3_LOG.printf("[W3 PERF-O] %s=%lums%s\n", name,
            (unsigned long)ms, ms >= 1200UL ? " [LONG]" : "");
    }
}

static void w3_o_background_network_service(bool transaction_priority) {
    if (!w3_bg_ready()) {
        // P6: aucune deuxieme tache HTTPS ne peut concurrencer les ACK/Stock.
        // P3: never fall back to recurring sync HTTPS polls while the worker
        // is stopped for a scale/NFC transaction. The only foreground idle
        // work here is durable Stock and NFC ACK delivery, one per slot.
        static uint32_t next_critical_ms=0;
        static bool stock_next=true;
        const uint32_t now=millis();
        if (w3_bg_active() ||
            (next_critical_ms && (int32_t)(now-next_critical_ms)<0)) return;
        // P20: During the product form the existing TLS session is the only
        // connection guaranteed to fit in RAM. Probe HEALTH over that same
        // CA-verified socket, without being fooled by an uncalibrated U177's
        // apparent >=25g. Never probe during a real NFC/stock transaction.
        static uint32_t next_catalog_health_ms=0;
        if (wifi_ok && (demo_state==D_WAIT_CONFIRM || demo_state==D_HOME) &&
            w3_p20_health_reuse_ready() && !transaction_priority &&
            !nfc_session_owned && !dual_pending && !nfc_bridge_session_active &&
            !nfc_maintenance.active && !nfc_maintenance_scan_active &&
            !w3_u177_auto_started && !w3_m5_u177_cal_busy() &&
            (!next_catalog_health_ms ||
             (int32_t)(now-next_catalog_health_ms)>=0)) {
            check_bridge_if_due();
            next_catalog_health_ms=millis()+25000UL;
            next_critical_ms=millis()+700UL;
            return;
        }
        // Wi-Fi may connect while a spool is already on the balance.
        // One read-only health check is necessary to establish bridge_ok,
        // because the idle worker is intentionally disabled while loaded.
        if (wifi_ok && !bridge_ok && w3_bridge_configured() &&
            !w3_p19_catalog_live) {
            const uint32_t t=millis();
            check_bridge_if_due();
            w3_o_trace_time("p3-health-recovery",t);
            next_critical_ms=millis()+1200UL;
            return;
        }
        if (transaction_priority) return;

        // UI2-NFC-POLL: do not lose foreground NFC session polling when the
        // background HTTP/TLS worker is intentionally stopped under load.
        // This remains a read-only, authenticated Bridge GET. No tag write,
        // Bambuddy creation, or relaxation of RF/session guards happens here.
        // Existing check_dual_status_if_due() provides the 250 ms session
        // throttle and retains the previous status on HTTP failures.
        if (wifi_ok && bridge_ok &&
            (nfc_session_owned || dual_pending ||
             existing_spool_waiting_pending || nfc_bridge_session_active)) {
            const uint32_t poll_started = millis();
            check_dual_status_if_due();
            w3_o_trace_time("ui2-nfc-status-without-worker", poll_started);
            next_critical_ms = millis() + 260UL;
            return;
        }

        const auto& s=scale.state();
        if ((s.online && s.valid &&
             ((isfinite(s.instant_g) && s.instant_g >= 25.0f) ||
              (isfinite(s.weight_g) && s.weight_g >= 25.0f))) ||
            nfc.left().tag().present || nfc.right().tag().present ||
            w3_u177_auto_started || nfc_session_owned || dual_pending ||
            nfc_maintenance.active || nfc_maintenance_scan_active) return;
        const uint32_t t=millis();
        if (stock_next) dest_retry_service();
        else weight_ack_retry_service();
        w3_o_trace_time(stock_next ? "p3-stock-queue" : "p3-ack-queue", t);
        stock_next=!stock_next;
        // P5: keep an accurate Bridge indicator if RAM fragmentation prevents
        // restarting the worker. Synchronous health ONLY at idle and at most
        // once every 30s; durable ACK/Stock remain higher priority.
        static uint32_t next_idle_health_ms=0;
        if (wifi_ok && w3_bridge_configured() &&
            !w3_p19_catalog_live &&
            weight_ack_queue.pending()==0 &&
            (!next_idle_health_ms || (int32_t)(millis()-next_idle_health_ms)>=0)) {
            bool dest_pending=false;
            for (const auto& job:w3_dest_queue)
                if (job.spool_id>0) { dest_pending=true; break; }
            if (!dest_pending) {
                check_bridge_if_due();
                next_idle_health_ms=millis()+30000UL;
            }
        }
        next_critical_ms=millis()+700UL;
        return;
    }
    const uint32_t now = millis();
    const auto& s = scale.state();
    // Instant weight catches a spool before the confirmed/stable weight.
    const bool physically_loaded =
        (s.online && s.valid && !s.fault &&
         ((isfinite(s.weight_g) && s.weight_g >= 25.0f) ||
          (isfinite(s.instant_g) && s.instant_g >= 25.0f))) ||
        nfc.left().tag().present || nfc.right().tag().present;
    const bool manual_pair_session = dual_pending || nfc_session_owned ||
        nfc_bridge_session_active || existing_spool_waiting_pending;
    const bool priority = transaction_priority || physically_loaded ||
        manual_pair_session || nfc_maintenance.active ||
        nfc_maintenance_scan_active || recycle_create.sync_blocked ||
        nfc_dirty_selected_index >= 0;

    if (priority) {
        // A manually armed session must keep the old fast status polling.
        // Do not starve the session-status GET while tags are present.
        if (manual_pair_session &&
            (!w3_o_next_background_slot_ms ||
             (int32_t)(now - w3_o_next_background_slot_ms) >= 0)) {
            const uint32_t t = millis();
            check_dual_status_if_due();
            w3_o_trace_time("dual-active", t);
            w3_o_next_background_slot_ms = millis() + 260UL;
        }
        bool background_sent = false;
        if (physically_loaded && w3_u177_auto_completed &&
            !transaction_priority && !manual_pair_session &&
            !nfc_maintenance.active &&
            !nfc_maintenance_scan_active && !w3_m5_u177_cal_busy()) {
            // Preserve U177 read-only Web telemetry, but lower its duty cycle
            // while weighing so HTTP does not interrupt every other sample.
            if (!w3_o_last_live_loaded_ms ||
                (uint32_t)(now - w3_o_last_live_loaded_ms) >= 5000UL) {
                w3_o_last_live_loaded_ms = now;
                const uint32_t t = millis();
                background_sent = w3_p_bg_submit_live();
                w3_o_trace_time("live-loaded", t);
            }
        }
        // A connection can drop during a long weighing session. Check only
        // occasionally rather than leaving stale connectivity indefinitely.
        if (!background_sent && wifi_ok && physically_loaded &&
            w3_u177_auto_completed && !transaction_priority &&
            !manual_pair_session &&
            !nfc_maintenance.active && !nfc_maintenance_scan_active &&
            (!w3_o_last_loaded_health_ms ||
             (uint32_t)(now - w3_o_last_loaded_health_ms) >= 30000UL)) {
            w3_o_last_loaded_health_ms = now;
            const uint32_t t = millis();
            w3_p_bg_submit_health();
            w3_o_trace_time("health-loaded", t);
        }
        return;
    }

    if (w3_o_next_background_slot_ms &&
        (int32_t)(now - w3_o_next_background_slot_ms) < 0) return;
    // Backup never preempts a scale/NFC transaction or another queued request.
    if(!w3_bg_is_shared() && w3_backup_runtime_needs_network())
        w3_p_ensure_ntp(); // pinned backup always uses its own secure session
    // P23: backup pinned TLS is NOT equivalent to the Bridge CA socket.
    // Never downgrade its identity/pinning to reuse the home connection.
    if(!w3_bg_is_shared() && !w3_p_bg_pending && w3_backup_runtime_service()) {
        w3_o_next_background_slot_ms=millis()+280UL;
        return;
    }
    // Exactly one *candidate* housekeeping operation per slot. The called
    // service retains its own existing due-time and security preconditions.
    const uint8_t lane = w3_o_background_lane;
    w3_o_background_lane = (uint8_t)((lane + 1U) % 7U);
    const uint32_t t = millis();
    switch (lane) {
        case 0: w3_p_bg_submit_health();          w3_o_trace_time("health-submit", t); break;
        case 1: w3_p_bg_submit_live();            w3_o_trace_time("live-submit", t); break;
        case 2: w3_p_bg_submit_sync();            w3_o_trace_time("sync-submit", t); break;
        case 3: w3_p_bg_submit_dirty();           w3_o_trace_time("dirty-submit", t); break;
        case 4:
            if (!dual_pending && !nfc_session_owned &&
                !recycle_create.product_mode && !nfc_maintenance.active)
                dest_retry_service();
            w3_o_trace_time("stock-queue", t);
            break;
        case 5:
            if (!dual_pending && !nfc_session_owned &&
                !recycle_create.product_mode && !nfc_maintenance.active)
                weight_ack_retry_service();
            w3_o_trace_time("ack-queue", t);
            break;
        case 6: w3_p_bg_submit_dual();            w3_o_trace_time("dual-submit", t); break;
    }
    // Interval begins AFTER the possibly synchronous HTTPS call completes.
    w3_o_next_background_slot_ms = millis() + 280UL;
}

#include "w3_backup_app_reader.h"

static void app_task(void *) {
    W3_LOG.println("[W3 HMI] App V0.7.5.5 V1.8.92 PAIR-UI-VISIBLE task start");
    if (!w3_audio_begin()) {
        W3_LOG.println(
            "[W3 AUDIO] notifications disabled"
        );
    }

    lvgl_port_lock(-1);
    w3v03_ui_set_audio_volume(w3_audio_volume);
    w3v03_ui_set_weigh_beep_volume(w3_audio_weigh_volume);
    lvgl_port_unlock();

    if (weight_ack_queue.begin()) {
        W3_LOG.printf("[W3 NFC-ACK] file NVS pending=%u review=%u\n",
            (unsigned)weight_ack_queue.pending(),(unsigned)weight_ack_queue.reviews());
    } else {
        W3_LOG.println("[W3 NFC-ACK] ERREUR initialisation NVS, aucun ACK differe autorise");
    }
    if (offline_weight_queue.begin()) {
        W3_LOG.printf(
            "[W3 OFFLINE] queue NVS ready pending=%u review=%u\n",
            (unsigned)offline_weight_queue.pendingCount(),
            (unsigned)offline_weight_queue.reviewCount()
        );
    } else {
        W3_LOG.println("[W3 OFFLINE] ERREUR initialisation queue NVS");
    }
    lvgl_port_lock(-1);
    w3v03_ui_set_offline_count((int)offline_weight_queue.pendingCount(),
                               (int)offline_weight_queue.reviewCount());
    lvgl_port_unlock();

    wifi_credentials_load();
    w3_bridge_runtime_begin();

    WiFi.persistent(false);
    WiFi.mode(WIFI_STA);
    WiFi.setAutoReconnect(false);

    // P3: create the transport mutex now, but start the FreeRTOS worker
    // only when the balance is idle and Wi-Fi is connected. Keeping its
    // 10 KiB internal-RAM stack during a Bambuddy transaction exhausted
    // contiguous RAM on P1/P2 in hardware tests.
    if (!w3_http_serial_init())
        W3_LOG.println("[W3 PERF-P3] ERREUR mutex HTTPS, worker inactif");
    else
        W3_LOG.println("[W3 PERF-P3] TLS mutex pret, worker demarre seulement au repos");
    w3_bg_set_shared_tls_handler(w3_p23_shared_bg_request);

    // Premiere mise en service / reseau oublie :
    // ouvrir automatiquement l'assistant tactile.
    if (!wifi_credentials_configured()) {
        W3_LOG.println(
            "[W3 NET] Premier demarrage Wi-Fi : ouverture assistant"
        );

        wifi_setup_screen_active = true;
        wifi_setup_connecting = false;
        wifi_setup_selected_index = -1;
        wifi_state = W3_WIFI_DISABLED;

        lvgl_port_lock(-1);
        w3v03_ui_set_stage(W3V03_STAGE_WIFI_SETUP);
        lvgl_port_unlock();

        wifi_request_scan();
    }

    if (w3_bridge_configured()) {
        W3_LOG.print("[W3 NET] Bridge cible : ");
        W3_LOG.println(w3_bridge_base_url());
    }
    else {
        W3_LOG.println(
            "[W3 NET] Bridge : non configure"
        );
    }

    w3_backup_runtime_register_application_reader(w3_backup_read_app_settings);
    w3_backup_postboot_ready(); // Marker only; no NVS initialization/read.

    for (;;) {
        w3_backup_postboot_poll(); // Bounded refusal/no request; legacy services keep running.
        // Read the gap at the head of the loop, rather than deriving loop
        // latency from asynchronous Serial print timing.
        const uint32_t w3_o_this_loop_ms = millis();
        if (w3_o_last_app_loop_ms &&
            (uint32_t)(w3_o_this_loop_ms - w3_o_last_app_loop_ms) >= 1400UL)
            W3_LOG.printf("[W3 PERF-O] app-loop gap=%lums\n",
                (unsigned long)(w3_o_this_loop_ms - w3_o_last_app_loop_ms));
        w3_o_last_app_loop_ms = w3_o_this_loop_ms;
        // IMPORTANT V1.8.26:
        // Les services NFC et HTTP sont encore synchrones. Un appui peut donc
        // arriver pendant un service. On recontrole l'action APRES CHAQUE
        // operation potentiellement bloquante et, si une action est trouvee,
        // on termine immediatement ce tour de boucle pour laisser LVGL rendre
        // la nouvelle page avant de reprendre les I/O de fond.
        if (service_ui_action_if_pending("loop-start")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        // Fast HMI path: acquire the next U177 sample BEFORE the potentially
        // blocking Wi-Fi/HTTPS/NFC services. No extra I2C reads: the original
        // U177 service call later in the loop is moved here.
        if (!nfc_session_owned || w3_m5_u177_cal_busy() || cal_wait_active)
            w3_m5_u177_service();
        if (!nfc_session_owned && !zero_touch_active) {
            scale.service();
            dest_sleep_service(); // Wake physically on load BEFORE network I/O.
            auto_scale_screen_service();
        }

        // P3: worker stays off throughout a physical NFC/scale transaction.
        // The TLS stack is reclaimed before identify/Bambuddy/NVS-authoritative
        // calls. No forced delete while an HTTPS socket is still active.
        w3_p3_worker_lifecycle();

        wifi_scan_service();

        // Association code 8 chiffres : controle apres approbation Web.
        // L'ancien jeton reste utilisable tant que le nouveau n'est pas NVS.
        const uint32_t w3_o_pair_start_ms = millis();
        const bool w3_o_pair_changed = W3Pair::service();
        w3_o_trace_time("pairing-service", w3_o_pair_start_ms);
        if (w3_o_pair_changed) {
            lvgl_port_lock(-1);
            w3v03_ui_pair_show((int)W3Pair::state(),W3Pair::code(),
                              W3Pair::message(),W3Pair::has_existing_token());
            lvgl_port_unlock();
        }

        // V1.8.94H : rafraichir l'etat U177 et ouvrir la page Balance
        // AVANT nfc_service(), qui peut bloquer pendant un POST HTTPS.
        // Il s'agit uniquement de l'interface; le flux NFC exige
        // toujours poids stable + deux UID + reponse Bridge autorisee.
        if (!zero_touch_active) {
            const uint32_t t = millis();
            nfc_service();
            w3_o_trace_time("nfc-service", t);
        }
        w3_p21e_post_encode_unload_service();

        // Maintenance NFC : detecte automatiquement le retrait
        // apres un effacement/verif reussi.
        {
            const uint32_t t = millis();
            nfc_maintenance_service();
            w3_o_trace_time("nfc-maintenance", t);
        }

        if (service_ui_action_if_pending("after-nfc")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        // V1.8.70 : w3::Scale recoit le poids confirme du U177. Le moteur NFC
        // reste inchange ; instant_g reste reserve a l'UI locale.
        if (!nfc_session_owned)
            scale.service();
        // L'assistant de calibration doit continuer a progresser meme si
        // une session NFC est detectee sous la bobine de reference.
        tare_auto_service();
        zero_auto_service();
        cal_wait_service();
        cal_progress_service();
        zero_touch_service();
        if (!nfc_session_owned) {
            const bool simChanged = scale.consumeChanged();
            const bool m5Changed = w3_m5_u177_consume_changed();
            if (simChanged || m5Changed)
                ui_scale();
        }
        if (service_ui_action_if_pending("after-scale")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        w3_p21e_prepared_weight_service();
        auto_scale_screen_service();
        dest_removed_service();
        dest_sleep_service();
        w3_p8_ready_indicator_service();

        bool old_wifi = wifi_ok;
        bool old_bridge = bridge_ok;

        {
            const uint32_t t = millis();
            wifi_service();
            w3_o_trace_time("wifi-service", t);
        }
        // Les retours HTTP sont appliques exclusivement ici dans app_task.
        if (old_wifi != wifi_ok) w3_p_bg_invalidate("wifi-transition");
        w3_p_bg_poll();
        w3_p13_service();
        const bool w3_p32_wait_idle_tls=w3_p32_seed_home_tls_before_background();
        if (service_ui_action_if_pending("after-wifi")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

#if W3_U177_ENABLE_AUTO_WRITES != 0
        const bool w3_auto_fast_path =
            wifi_ok && bridge_ok &&
            w3_u177_auto_started && w3_u177_auto_authorized &&
            !w3_u177_auto_completed && !weight_sync.refused &&
            scale.state().online && scale.state().valid &&
            scale.state().weight_g>=30.0f &&
            w3_u177_auto_fast_since_ms != 0 &&
            (uint32_t)(millis() - w3_u177_auto_fast_since_ms) < 25000UL &&
            !nfc_session_owned && !dual_pending &&
            !nfc_maintenance.active && !recycle_create.sync_blocked &&
            nfc_dirty_selected_index < 0;
        // Avant l'identification, ne pas intercaler des polls HTTPS lorsque
        // les deux UID d'une bobine connue sont deja visibles sur la balance.
        // Conserver tous les verrous des sessions manuelles/recyclage/NFC-DIRTY.
        // Limite stricte de 12 secondes, puis reprendre les polls normaux.
        const auto& priority_scale = scale.state();
        const bool w3_auto_preflight_priority =
            wifi_ok && bridge_ok && !w3_p21e_post_encode_hold &&
            !w3_p21f_manual_assignment_ui_active() &&
            !w3_u177_auto_started &&
            demo_state == D_HOME && !live_session_screen &&
            !dual_pending && !nfc_session_owned &&
            !nfc_maintenance.active && !nfc_maintenance_scan_active &&
            !external_create.active && !recycle_create.sync_blocked &&
            !recycle_create.offer_active && !recycle_create.product_mode &&
            nfc_dirty_selected_index < 0 && !nfc_dirty_wait_pair_removal &&
            priority_scale.online && priority_scale.valid &&
            priority_scale.tare_ok && priority_scale.cal_ok &&
            !priority_scale.fault && priority_scale.weight_g >= 30.0f &&
            nfc.left().tag().present && nfc.right().tag().present &&
            w3_u177_auto_candidate_since_ms != 0 &&
            (uint32_t)(millis() - w3_u177_auto_candidate_since_ms) < 12000UL;
        const bool w3_auto_network_priority =
            w3_auto_fast_path || w3_auto_preflight_priority;
#else
        const bool w3_auto_network_priority = false;
#endif
        // V1.8.94P: five read-only / telemetry jobs are offloaded to core 1.
        // ACK/Stock still run from app_task with NVS ownership unchanged;
        // authoritative Bambuddy and NFC permissions stay on app_task.
        if (!product_loading && !w3_p13_running && !w3_p13_queued &&
            !w3_p32_wait_idle_tls)
            w3_o_background_network_service(w3_auto_network_priority);
        if (service_ui_action_if_pending("after-health")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        if (service_ui_action_if_pending("after-sync")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }
        if (service_ui_action_if_pending("after-dual")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        // V1.8.75 : une session confirmee par dual/status doit etre traitee
        // physiquement. Sans cet appel, l'ESP32 reste en waiting_left alors
        // que les deux UID sont presents : aucun tag_present/write-job/result.
        // Le service garde ses verrous existants (Bridge OK, pending, preflight,
        // NTAG215 physique, puis READ-BACK obligatoire avant ACK HTTP).
        {
            const uint32_t t = millis();
            nfc_bridge_service();
            w3_o_trace_time("nfc-bridge", t);
        }

        // /api/nfc/dual/event n'accepte des evenements que lorsqu'un write_tag
        // Bambuddy est actif. Le transport reste separe du driver PN532.
#if W3_U177_ENABLE_AUTO_WRITES != 0
    // Synchronisation en ligne seulement. Les queues offline ne sont pas
    // rejouees ici; Bambuddy et les NTAG exigent un acquittement autoritaire.
#endif
        recycle_clear_after_pair_change();
#if W3_U177_ENABLE_AUTO_WRITES != 0
    if (!nfc_maintenance.active && nfc_dirty_selected_index >= 0 &&
        !w3_u177_auto_started) nfc_dirty_sync_service();
    // Le flag post-NFC-DIRTY doit etre solde meme sans pesage automatique,
    // sinon la prochaine bobine resterait bloquee jusqu'au reboot.
    if (!w3_u177_auto_started && nfc_dirty_wait_pair_removal)
        nfc_weight_sync_service();
    // Voie A : spool connu -> synchronisation Bambuddy autoritaire + verification
    // physique locale; seuls les ACK certifies NVS sont differees.
    // Voie B : nouvelle bobine/refill confirme -> encodage principal termine,
    //          puis meme contrat Bambuddy -> LEFT -> RIGHT.
    if (!nfc_maintenance.active && !recycle_create.sync_blocked &&
        nfc_dirty_selected_index < 0 &&
        (w3_u177_auto_guard() || w3_u177_manual_weight_finalizing())) {
        const uint32_t t = millis();
        nfc_weight_sync_service();
        w3_o_trace_time("weight-transaction", t);
        w3_p8_ready_indicator_service();
    }
#endif
        if (service_ui_action_if_pending("after-nfc-bridge")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        if (
            old_wifi != wifi_ok ||
            old_bridge != bridge_ok
        ) {
            // P33 diagnostic: one line per real connectivity transition,
            // never log a station token, certificate, password or payload.
            const auto& d = scale.state();
            W3_LOG.printf(
                "[W3 P33] LINK wifi=%d bridge=%d tls_live=%d "
                "auto_started=%d tare_ok=%d cal_ok=%d "
                "heap_free=%u heap_largest=%u\n",
                (int)wifi_ok,(int)bridge_ok,(int)w3_p19_catalog_live,
                (int)w3_u177_auto_started,(int)d.tare_ok,(int)d.cal_ok,
                (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
            ui_network();
            ui_health();

            if (
                old_bridge &&
                !bridge_ok &&
                demo_state == D_HOME &&
                !offline_saved_screen
            ) {
                live_session_screen = false;
                manual_health_screen = false;
                offline_alert_screen = true;
                ui_show_health();
            }

            if (
                !old_bridge &&
                bridge_ok &&
                offline_alert_screen
            ) {
                reset_demo();
            }
        }

        tick_demo();
        if (service_ui_action_if_pending("after-demo")) {
            vTaskDelay(pdMS_TO_TICKS(1));
            continue;
        }

        vTaskDelay(pdMS_TO_TICKS(20));
    }
}

} // namespace


void w3_setup_serial_status_emit() {
    const bool connected = (WiFi.status() == WL_CONNECTED);
    const IPAddress ip = connected ? WiFi.localIP() : IPAddress(0,0,0,0);
    const bool has_ip = connected && ((uint32_t)ip != 0U);
    const String text = has_ip ? ip.toString() : String("NONE");
    W3_LOG.printf("W3SETUP/1 WIFI=%s IP=%s BRIDGE=%s\n",
                  has_ip?"CONNECTED":"OFFLINE",text.c_str(),
                  w3_bridge_configured()?"YES":"NO");
}

void w3v03_app_begin() {
    if (app_task_handle)
        return;

    W3_LOG.println("[W3 HMI] Initialisation NFC locale...");
    const bool nfc_ok = nfc.begin();
    W3_LOG.printf("[W3 HMI] NFC local : %s\n", nfc_ok ? "OK" : "ERREUR");

    scale.begin();
    W3_LOG.printf("[W3 SCALE] backend : %s\n", scale.backendName());
    W3_LOG.println("[W3 SCALE] U177 -> ScaleState confirme; poids instantane uniquement UI");
#if W3_U177_ENABLE_AUTO_WRITES == 0
    W3_LOG.println("[W3 REAL-SCALE] SECURITE : AUTO-WRITES=OFF, preview NFC uniquement");
#else
    W3_LOG.println("[W3 AUTO] MULTI-SPOOL + CREATE/REFILL : offline NVS stocke sans replay; retour -> re-pesee + 2 tags");
#endif
    w3_m5_u177_probe();
    {
        Preferences prefs;
        if (prefs.begin("w3autoz0", true)) {
            zero_auto_enabled = prefs.getBool("enabled", false);
            prefs.end();
        }
        lvgl_port_lock(-1);
        w3_backup_auto_zero_ready = true;
        w3v03_ui_set_zero_auto(zero_auto_enabled);
        lvgl_port_unlock();
    }
    {
        Preferences prefs;
        if (prefs.begin("w3screen",true)) {
            bool on=prefs.getBool("on",false);
            int mins=prefs.getInt("mins",5);
            if (mins!=1 && mins!=5 && mins!=10 && mins!=30) mins=5;
            prefs.end();
            lvgl_port_lock(-1);
            w3v03_ui_set_sleep(on,mins);
            lvgl_port_unlock();
        }
    }
    auto_tare_start_ms = millis();
    auto_tare_pending = true;
    ui_scale();
    ui_nfc_mode(false, false);
    // Arduino/LVGL tourne normalement sur le coeur Arduino.
    // Le reseau Wylyn3D est volontairement isole sur le coeur 0.
    xTaskCreatePinnedToCore(
        app_task,
        "w3_hmi_app",
        8192,
        nullptr,
        1,
        &app_task_handle,
        0
    );
}

