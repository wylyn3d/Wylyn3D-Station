#pragma once
#include <lvgl.h>

enum W3V03Action {
    W3V03_ACTION_NONE = 0,
    W3V03_ACTION_START_DEMO,
    W3V03_ACTION_CONFIRM_PRODUCT,
    W3V03_ACTION_CANCEL,
    W3V03_ACTION_NEW_SPOOL,
    W3V03_ACTION_SHOW_HEALTH,
    W3V03_ACTION_BACK_HOME,
    W3V03_ACTION_SHOW_SCALE,
    W3V03_ACTION_TARE_SCALE,
    W3V03_ACTION_SCALE_SIM_EMPTY,
    W3V03_ACTION_SCALE_SIM_SPOOL,
    W3V03_ACTION_NFC_OVERRIDE,
    W3V03_ACTION_SCALE_SIM_USED,
    W3V03_ACTION_SCALE_SIM_MINUS_10,
    W3V03_ACTION_SCALE_SIM_PLUS_10,

    W3V03_ACTION_PRODUCT_BRAND = 20,
    W3V03_ACTION_PRODUCT_MATERIAL,
    W3V03_ACTION_PRODUCT_SUBTYPE,
    W3V03_ACTION_PRODUCT_COLOR,
    W3V03_ACTION_PRODUCT_CORE,
    W3V03_ACTION_PRODUCT_CORE_WEIGHT,
    W3V03_ACTION_PRODUCT_FAVORITES_FILTER,
    W3V03_ACTION_PRODUCT_FAVORITE_TOGGLE,
    W3V03_ACTION_PRODUCT_RESET_FILTERS,
    W3V03_ACTION_PRODUCT_SELECTOR_CANCEL = 29,

    W3V03_ACTION_PRODUCT_WEIGHT_MINUS_10 = 30,
    W3V03_ACTION_PRODUCT_WEIGHT_MINUS_1,
    W3V03_ACTION_PRODUCT_WEIGHT_PLUS_1,
    W3V03_ACTION_PRODUCT_WEIGHT_PLUS_10,
    W3V03_ACTION_PRODUCT_WEIGHT_RESET,
    W3V03_ACTION_PRODUCT_WEIGHT_CLOSE,

    W3V03_ACTION_RECYCLE_TAGS = 40,
    W3V03_ACTION_NFC_DISMISS,
    W3V03_ACTION_SHOW_NFC_SYNC,
    W3V03_ACTION_SHOW_NFC_MAINTENANCE,
    W3V03_ACTION_NFC_MAINTENANCE_ERASE,
    W3V03_ACTION_NFC_MAINTENANCE_CLOSE,
    W3V03_ACTION_SHOW_EXISTING_SPOOLS,
    W3V03_ACTION_EXISTING_SPOOLS_CLOSE,
    W3V03_ACTION_CANCEL_EXISTING_NFC_WRITE,

    // WYLYN3D_EXISTING_SPOOL_TAG_COUNT_UI_V1
    // Valeurs explicites hors des plages BASE+index.
    W3V03_ACTION_EXISTING_SPOOL_TAGS_1 = 49,
    W3V03_ACTION_EXISTING_SPOOL_TAGS_2 = 50,
    W3V03_ACTION_EXISTING_SPOOL_TAGS_CANCEL = 51,

    W3V03_ACTION_WIFI_OPEN = 52,
    W3V03_ACTION_WIFI_RESCAN = 53,
    W3V03_ACTION_WIFI_CONNECT = 54,
    W3V03_ACTION_WIFI_CLOSE = 55,
    W3V03_ACTION_WIFI_FORGET = 56,
    W3V03_ACTION_AUDIO_VOLUME = 57,

    W3V03_ACTION_BRIDGE_OPEN = 58,
    W3V03_ACTION_BRIDGE_TEST = 59,
    W3V03_ACTION_BRIDGE_SAVE = 60,
    W3V03_ACTION_BRIDGE_CLOSE = 61,
    W3V03_ACTION_BRIDGE_FORGET = 62,

    W3V03_ACTION_CAL_OPEN = 63,
    W3V03_ACTION_CAL_TARE = 64,
    W3V03_ACTION_CAL_NEXT = 65,
    W3V03_ACTION_CAL_ERASE = 66,
    W3V03_ACTION_CAL_MEASURE = 67,
    W3V03_ACTION_CAL_APPLY = 68,
    W3V03_ACTION_CAL_CLOSE = 69,
    W3V03_ACTION_CAL_BACK = 70,
    W3V03_ACTION_NFC_CANCEL_REQUEST = 71,
    W3V03_ACTION_NFC_CANCEL_CONFIRM = 72,
    W3V03_ACTION_NFC_CANCEL_KEEP = 73,
    W3V03_ACTION_SHOW_OFFLINE_QUEUE = 74,
    W3V03_ACTION_ZERO_OPEN = 75,
    W3V03_ACTION_ZERO_PREPARE = 76,
    W3V03_ACTION_ZERO_LOAD = 77,
    W3V03_ACTION_ZERO_CONFIRM = 78,
    W3V03_ACTION_ZERO_CANCEL = 79,
    W3V03_ACTION_PAIR_OPEN = 80,
    W3V03_ACTION_PAIR_START = 81,
    W3V03_ACTION_PAIR_CHECK = 82,
    W3V03_ACTION_PAIR_CANCEL = 83,
    W3V03_ACTION_ZERO_AUTO_TOGGLE = 84,
    W3V03_ACTION_DEST_OPEN = 85,
    W3V03_ACTION_DEST_STOCK = 86,
    W3V03_ACTION_DEST_EXTERNAL = 87,
    W3V03_ACTION_DEST_PRINTER_NEXT = 88,
    W3V03_ACTION_DEST_SLOT_NEXT = 89,
    W3V03_ACTION_DEST_AMS_APPLY = 90,
    W3V03_ACTION_DEST_BACK = 91,
    W3V03_ACTION_SLEEP_TOGGLE = 92,
    W3V03_ACTION_SLEEP_DURATION = 93,
    W3V03_ACTION_SHOW_TOOLS = 94,
    W3V03_ACTION_TOOLS_BACK = 95,
    W3V03_ACTION_NFC_PENDING_LATER = 96,
    W3V03_ACTION_WEIGH_BEEP_VOLUME = 97,
    W3V03_ACTION_PRODUCT_NOMINAL_EDIT = 98,
    W3V03_ACTION_PRODUCT_NOMINAL_MINUS_100 = 99,
    W3V03_ACTION_PRODUCT_NOMINAL_PLUS_100 = 100,
    W3V03_ACTION_PRODUCT_NOMINAL_MINUS_500 = 101,
    W3V03_ACTION_PRODUCT_NOMINAL_PLUS_500 = 102,
    W3V03_ACTION_PRODUCT_NOMINAL_RESET = 103,
    W3V03_ACTION_PRODUCT_NOMINAL_CLOSE = 104,
    W3V03_ACTION_PREPARED_WEIGH_CONFIRM = 105,
    // FIX-N-RF1-UI1 : ouvrir les bobines Bambuddy depuis Creation.
    W3V03_ACTION_PRODUCT_EXISTING_SPOOL = 106,

    W3V03_ACTION_CAL_DIGIT_BASE = 3100,

    W3V03_ACTION_WIFI_NETWORK_BASE = 3000,

    // Les choix d'une liste modale sont encodes comme BASE + index.
    // L'application les decode sans toucher a LVGL.
    W3V03_ACTION_PRODUCT_CHOICE_BASE = 1000,
    W3V03_ACTION_PRODUCT_FAVORITE_BASE = 1500,
    W3V03_ACTION_NFC_SYNC_CHOICE_BASE = 2000,
    W3V03_ACTION_EXISTING_SPOOL_CHOICE_BASE = 2500
};

enum W3V03Stage {
    W3V03_STAGE_HOME = 0,
    W3V03_STAGE_WEIGHT,
    W3V03_STAGE_PRODUCT,
    W3V03_STAGE_ENCODING,
    W3V03_STAGE_DONE,
    W3V03_STAGE_LIVE_SESSION,
    W3V03_STAGE_HEALTH,
    W3V03_STAGE_SCALE,
    W3V03_STAGE_NFC_SYNC,
    W3V03_STAGE_OFFLINE_SAVED,
    W3V03_STAGE_WIFI_SETUP,
    W3V03_STAGE_BRIDGE_SETUP,
    W3V03_STAGE_SCALE_CAL,
    W3V03_STAGE_ZERO_RECOVERY,
    W3V03_STAGE_PAIR_STATION,
    W3V03_STAGE_DESTINATION,
    W3V03_STAGE_ADVANCED
};

void w3v03_ui_show_prepared_spool_weigh(int spool_id, int gross_g, const char* message);
// Retourne false si la fenetre de premiere pesee n'est pas active.
bool w3v03_ui_update_prepared_spool_weight(int gross_g, bool valid, bool stable);
void w3v03_ui_show_existing_spool_tag_count(int spool_id);

void w3v03_ui_create();
// Etat 0=pret, 1=attente, 2=associe, 3=expire, 4=erreur
void w3v03_ui_pair_show(int state, const char* code, const char* message, bool has_token);
void w3v03_ui_cal_show(int step, const char* reference_text,
                        float measured_g, float old_gap, float proposed_gap,
                        float verified_g, const char* message,
                        bool busy, int collected, int total, int valid,
                        int wait_seconds);
void w3v03_ui_tare_progress(const char* title, const char* status,
                             bool busy, bool success, int collected, int total);
void w3v03_ui_tare_hide();
// Affichage tactile 480x320, uniquement sous verrou LVGL.
// step : 0=intro, 1=masse, 2=retrait, 3=tare, 4=OK, 5=echec.
void w3v03_ui_zero_recovery_show(int step, const char* message, int seconds);
void w3v03_ui_set_network(bool wifi_ok, bool bridge_ok);
void w3v03_ui_set_audio_volume(int volume);
void w3v03_ui_set_weigh_beep_volume(int volume);
// P8: indicateur visuel uniquement, sans impact sur les transactions NFC.
// 0 attente, 1 pret, 2 en cours, 3 bip OK / retirez la bobine.
void w3v03_ui_set_next_spool_state(int state);

void w3v03_ui_wifi_scan_started();
void w3v03_ui_wifi_set_networks(
    const char* const* labels,
    int count
);
void w3v03_ui_wifi_network_selected(
    const char* ssid,
    bool open_network
);
bool w3v03_ui_wifi_copy_password(
    char* out,
    size_t out_size
);
void w3v03_ui_wifi_status(
    const char* message
);
void w3v03_ui_bridge_set_base_url(const char* base_url);
bool w3v03_ui_bridge_copy_base_url(
    char* out,
    size_t out_size
);
void w3v03_ui_bridge_status(const char* message);

void w3v03_ui_set_stage(W3V03Stage stage);
// Acquitte seulement la notification visuelle, sans toucher a la file NFC.
// Appeler avec le mutex LVGL acquis.
void w3v03_ui_ack_nfc_pending_popup();
// Destination selection: invoke only with the LVGL mutex held.
void w3v03_ui_destination_show(int spool_id, const char* printer_name,
                               const char* slot_name, const char* status,
                               int confirmed_mode, int confirmed_state,
                               const char* confirmed_label, bool switchable_printer,
                               bool ams_choice_matches, int slot_count);
void w3v03_ui_set_sleep(bool enabled, int minutes);
// Affiche un dialogue modal; ne touche ni aux tags ni au Bridge.
void w3v03_ui_show_nfc_cancel_confirm(int spool_id, bool partial);
void w3v03_ui_show_nfc_cancel_error(const char* message);

// Call only while the LVGL lock is held.
bool w3v03_ui_is_home_unobstructed();
bool w3v03_ui_is_scale_unobstructed();

void w3v03_ui_set_bridge_session(
    bool known,
    bool pending,
    int spool_id
);
void w3v03_ui_set_live_session(
    int spool_id,
    bool left_known,
    bool left_verified,
    bool right_known,
    bool right_verified
);

void w3v03_ui_set_health(
    bool bridge_online,
    bool known,
    int protocol_version,
    int pending_weight_states,
    int registered_devices,
    int uid_cache_entries,
    int uid_cache_revision,
    bool bambuddy_writes_enabled
);
void w3v03_ui_set_weight(int weight_g, bool stable);
void w3v03_ui_set_scale(
    bool link_online,
    bool valid,
    bool tare_ok,
    bool cal_ok,
    bool stable,
    bool fault,
    int raw,
    int fault_count,
    float weight_g,
    float instant_g,
    float range_g,
    const char *message
);
// Metadonnees Bambuddy de la derniere paire NFC effectivement identifiee.
// L'interface affiche le filament restant en grand pour une paire reconnue,
// et le poids brut si aucune tare Bambuddy fiable n'est connue.
// Le verrou LVGL doit etre detenu par l'appelant.
void w3v03_ui_set_known_spool(
    int spool_id, const char* brand, const char* material,
    const char* color, int remaining_g, int core_g
);
void w3v03_ui_clear_known_spool();

void w3v03_ui_set_encoding(
    int left_state,
    int right_state
);
void w3v03_ui_set_nfc_mode(bool active, bool manual_override);

void w3v03_ui_show_nfc_maintenance(
    const char* title,
    const char* message,
    bool allow_erase
);

// V0.7.4.3 — Produit stable + surcharge locale du poids de bobine.
void w3v03_ui_show_existing_spools(
    const char* const* labels,
    int count
);
void w3v03_ui_close_existing_spools();

void w3v03_ui_set_product(
    const char *brand,
    const char *material,
    const char *subtype,
    const char *color,
    const char *color_hex,
    const char *core,
    int core_weight_g,
    int core_catalog_weight_g,
    int gross_weight_g,
    bool loading,
    bool ready,
    bool favorites_only,
    bool current_favorite,
    int favorites_count,
    bool preparation_mode,
    int nominal_weight_g,
    const char *message
);

void w3v03_ui_show_product_selector(
    const char *title,
    const char * const *options,
    const bool *favorite_flags,
    bool allow_favorites,
    int count,
    int selected_index
);

void w3v03_ui_close_product_selector();

void w3v03_ui_set_product_selector_favorite(
    int index,
    bool favorite
);
void w3v03_ui_show_product_nominal_editor();
void w3v03_ui_close_product_nominal_editor();
void w3v03_ui_show_product_weight_editor();
void w3v03_ui_close_product_weight_editor();
void w3v03_ui_set_done_external(bool external_read_only, const char *protocol);

W3V03Action w3v03_ui_take_action();
void w3v03_ui_clear_action();

void w3v03_ui_show_nfc_notice(const char* message, bool recyclable);
void w3v03_ui_close_nfc_notice();



void w3v03_ui_set_weight_sync_message(const char* message);
void w3v03_ui_set_offline_count(int pending, int review);
// V1.8.37 — coherence explicite Bambuddy <-> copie physique NFC.
void w3v03_ui_set_nfc_dirty_count(int count);
void w3v03_ui_show_nfc_sync_list(
    const char * const *labels,
    int count,
    bool fresh
);
void w3v03_ui_show_nfc_sync_selected(
    int spool_id,
    const char *label,
    int remaining_g,
    int left_state,
    int right_state,
    const char *message
);
void w3v03_ui_show_offline_saved(
    int gross_g,
    int pending_count,
    int review_count,
    bool bambuddy_synced,
    int nfc_dirty_count
);


// Reglage local (modifie uniquement dans la tache app, affichage sous mutex LVGL).
void w3v03_ui_set_zero_auto(bool enabled);
