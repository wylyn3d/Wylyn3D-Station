#include "w3_log.h"
#include <Arduino.h>
#include <string.h>
#include "esp_heap_caps.h"
#include "wylyn3d_v03_ui.h"

#ifndef W3_DEBUG_SCALE_SIM_UI
#define W3_DEBUG_SCALE_SIM_UI 0
#endif

namespace {

// Native LVGL canvas: 480x320 landscape. The panel itself is 320x480 and is
// rotated in lvgl_port.cpp only at the final flush step.
constexpr int UI_W = 480;
constexpr int UI_H = 320;
constexpr int HEADER_H = 42;
constexpr int CONTENT_H = UI_H - HEADER_H;
constexpr int FONT_SMALL = 14;

static lv_obj_t *scr = nullptr;
static lv_obj_t *content = nullptr;
static lv_obj_t *wifi_chip = nullptr, *wifi_label = nullptr;
static lv_obj_t *bridge_chip = nullptr, *bridge_label = nullptr;
static lv_obj_t *bridge_session_chip = nullptr, *bridge_session_label = nullptr;
static lv_obj_t *offline_chip = nullptr, *offline_chip_label = nullptr;
static lv_obj_t *weight_value = nullptr, *weight_chip = nullptr, *weight_chip_label = nullptr;
static lv_obj_t *scale_home_chip = nullptr, *scale_home_chip_label = nullptr;
// V1.8.94N3: memoriser le statut des deux badges entre les reconstructions
// de l'accueil (NFC-DIRTY, file offline, navigation). Un vrai changement de
// diagnostic continue a changer instantanement le badge.
static char home_scale_badge_text[64] = "Balance : ...";
// P8 : etat persistant pour les changements de page (aucun rebuild inutile).
// 0 attente, 1 prete, 2 encodage/mesure, 3 fini : retirer bobine.
static int next_spool_indicator = 0;
static lv_obj_t* home_next_spool_label = nullptr;

static int home_scale_badge_state = 1;
static char home_encoding_badge_text[80] = "Encodage : lecture...";
static int home_encoding_badge_state = 1;
static lv_obj_t *scale_value = nullptr, *scale_state_chip = nullptr, *scale_state_label = nullptr;
static lv_obj_t *scale_title = nullptr, *scale_gross_label = nullptr, *scale_info_title = nullptr;
static bool scale_known_layout = false;
static lv_obj_t *scale_link_chip = nullptr, *scale_link_label = nullptr;
static lv_obj_t *scale_instant_label = nullptr, *scale_range_label = nullptr;
static lv_obj_t *scale_raw_label = nullptr, *scale_config_label = nullptr, *scale_message_label = nullptr;
static lv_obj_t* scale_next_spool_label = nullptr;
static lv_obj_t *scale_tare_button = nullptr;
static bool scale_auto_zero_enabled = false;
static bool sleep_enabled_ui = false;
static int sleep_minutes_ui = 5;
static int destination_ui_spool = 0;
static char destination_ui_printer[88] = "";
static char destination_ui_slot[88] = "";
static char destination_ui_status[174] = "";
// P23C: confirmation distincte du slot simplement selectionne.
static char destination_ui_confirmed[110] = "";
static int destination_ui_confirm_state = 0; // 0 aucun, 1 NVS/attente, 2 confirme, 3 erreur
static int destination_ui_confirm_mode = 0; // 1 stock, 2 externe, 3 AMS
static bool destination_ui_printer_switchable = false;
static bool destination_ui_ams_choice_matches = false;
static int destination_ui_slot_count = 0;
static lv_obj_t *scale_auto_zero_label = nullptr;
// Assistant tactile de zero : donnees copiees, jamais de I2C dans LVGL.
static int zero_ui_step = 0;
static int zero_ui_seconds = -1;
static char zero_ui_message[160] = "";
static lv_obj_t *zero_ui_timer_label = nullptr;
// V1.8.84: informations Bambuddy obtenues APRES validation d'une paire NFC.
// Ne pas les presenter comme du texte extrait des NTAG215 eux-memes.
static int scale_known_spool_id = 0;
static int scale_known_remaining_g = 0;
static int scale_known_core_g = 0;
static char scale_known_brand[64] = "";
static char scale_known_material[48] = "";
static char scale_known_color[64] = "";
// Modal de tare non bloquant. Attache a l'ecran (pas a content), donc
// conserve pendant le rafraichissement des pages LVGL.
static lv_obj_t *tare_modal = nullptr;
static lv_obj_t *tare_title_label = nullptr;
static lv_obj_t *tare_status_label = nullptr;
static lv_obj_t *tare_bar = nullptr;
static lv_obj_t *tare_count_label = nullptr;
// Calibration: donnees d'affichage en copie (pas de pointeurs temporaires).
static int cal_step = 0;
static char cal_reference[8] = {};
static char cal_message[128] = {};
static bool cal_ui_busy = false;
static int cal_ui_collected = 0, cal_ui_total = 18, cal_ui_valid = 0;
static int cal_ui_wait_seconds = -1;
static float cal_measured = 0, cal_old_gap = 0, cal_new_gap = 0, cal_verified = 0;
static lv_obj_t *scale_sim_minus_button = nullptr, *scale_sim_plus_button = nullptr;
static lv_obj_t *scale_sim_empty_button = nullptr, *scale_sim_spool_button = nullptr, *scale_sim_used_button = nullptr;
static lv_obj_t *scale_nfc_override_label = nullptr;
static lv_obj_t *advanced_u177_label = nullptr;
static lv_obj_t *nfc_home_chip = nullptr, *nfc_home_chip_label = nullptr;
static bool nfc_ui_active = false, nfc_ui_manual = false;
static lv_obj_t *left_chip = nullptr, *left_chip_label = nullptr;
static lv_obj_t *right_chip = nullptr, *right_chip_label = nullptr;
static lv_obj_t *encoding_instruction_label = nullptr, *encoding_progress_chip = nullptr, *encoding_progress_label = nullptr;

static char product_brand[48] = "--";
static char product_material[40] = "--";
static char product_subtype[40] = "";
static char product_color[48] = "--";
static char product_color_hex[16] = "";
static char product_core[80] = "Choisir la bobine";
static char product_message[100] = "Attente des donnees Bambuddy...";
static int product_core_weight_g = 0;
static int product_core_catalog_weight_g = 0;
static int product_gross_weight_g = 0;
static bool product_loading = false;
static bool product_ready = false;
static bool product_favorites_only = false;
static bool product_current_favorite = false;
static int product_favorites_count = 0;
static bool product_preparation_mode_ui = false;
static int product_nominal_weight_g_ui = 1000;
static bool done_external_read_only = false;
static char done_external_protocol[40] = "";

static lv_obj_t *product_selector = nullptr;
static lv_obj_t *nfc_notice = nullptr;
// P21E: non-owning label handle. Invalidated when the popup or stage closes.
static lv_obj_t *w3_p21e_prepared_weight_label = nullptr;
static bool w3_p21e_prepared_weight_open = false;

// Alerte non bloquante pour l'automatisme Balance (pose de bobine prioritaire).
// Un acquittement ne modifie jamais les NFC a resynchroniser.
static lv_obj_t *nfc_pending_popup = nullptr;
static int nfc_pending_popup_ack_count = 0;
static lv_obj_t *weight_sync_label = nullptr;
static char weight_sync_message[120] = "";
static int offline_queue_pending_ui = 0, offline_queue_review_ui = 0;
static constexpr int PRODUCT_SELECTOR_MAX_OPTIONS = 256;
static constexpr int PRODUCT_SELECTOR_OPTION_TEXT = 128;
static constexpr int PRODUCT_SELECTOR_PAGE_SIZE = 5;
// V1.8.94D: 32 KiB de libelles transitoires hors de la RAM interne.
// Ces textes n'ont pas besoin de DMA : la PSRAM convient.
static char (*product_selector_options)[PRODUCT_SELECTOR_OPTION_TEXT] = nullptr;
static bool product_selector_favorite_flags[PRODUCT_SELECTOR_MAX_OPTIONS];
static bool product_selector_allow_favorites = false;
static int product_selector_option_count = 0;
static int product_selector_selected_index = -1;
static int product_selector_page = 0;
static int product_selector_match_count = 0;
static lv_obj_t *product_selector_count_label = nullptr;
static lv_obj_t *product_selector_list = nullptr;
static lv_obj_t *product_selector_prev_button = nullptr, *product_selector_next_button = nullptr;
static lv_obj_t *product_nominal_editor = nullptr;
static lv_obj_t *product_nominal_editor_value_label = nullptr;
static lv_obj_t *product_nominal_button = nullptr, *product_nominal_button_label = nullptr;
static lv_obj_t *product_weight_editor = nullptr;
static lv_obj_t *product_weight_editor_value_label = nullptr, *product_weight_editor_catalog_label = nullptr;

static lv_obj_t *product_brand_button = nullptr, *product_brand_button_label = nullptr;
static lv_obj_t *product_material_button = nullptr, *product_material_button_label = nullptr;
static lv_obj_t *product_subtype_button = nullptr, *product_subtype_button_label = nullptr;
static lv_obj_t *product_color_button = nullptr, *product_color_button_label = nullptr;
static lv_obj_t *product_core_button = nullptr, *product_core_button_label = nullptr;
static lv_obj_t *product_core_weight_button = nullptr, *product_core_weight_button_label = nullptr;
static lv_obj_t *product_summary_label = nullptr, *product_color_info_label = nullptr, *product_message_label = nullptr;
static lv_obj_t *product_confirm_button = nullptr, *product_confirm_button_label = nullptr;
static lv_obj_t *product_favorites_filter_button = nullptr, *product_favorites_filter_label = nullptr;
static lv_obj_t *product_favorite_toggle_button = nullptr, *product_favorite_toggle_label = nullptr;

static volatile int pending_action = W3V03_ACTION_NONE;

// V1.8.50 - scan Wi-Fi tactile
static constexpr int WIFI_UI_MAX_NETWORKS = 12;
static constexpr int WIFI_UI_PAGE_SIZE = 4;
static constexpr int WIFI_UI_LABEL_LEN = 110;

static char wifi_ui_labels[WIFI_UI_MAX_NETWORKS][WIFI_UI_LABEL_LEN] = {};
static int wifi_ui_count = 0;
static int wifi_ui_page = 0;
static bool wifi_ui_scanning = false;
static char wifi_ui_selected_ssid[40] = "";

static bool wifi_ui_password_view = false;
static bool wifi_ui_selected_open = false;
static bool wifi_ui_password_visible = false;

// 0 = abc, 1 = ABC, 2 = symboles
static int wifi_ui_keyboard_mode = 0;

static char wifi_ui_status[112] = "";

static lv_obj_t* wifi_ui_password_ta = nullptr;
static lv_obj_t* wifi_ui_keyboard = nullptr;
static lv_obj_t* wifi_ui_status_label = nullptr;

// Clavier tactile partage Wi-Fi / Bridge.
static lv_obj_t* ui_keyboard_target_ta = nullptr;

static char bridge_ui_base[128] = "";
static char bridge_ui_status[112] = "";
static lv_obj_t* bridge_ui_address_ta = nullptr;
static lv_obj_t* bridge_ui_status_label = nullptr;

// Bridge : pavé numérique par défaut.
// false = IP/port, true = alphabet.
static bool bridge_ui_keyboard_alpha = false;

static constexpr int EXISTING_SPOOL_MAX = 64;
static constexpr int EXISTING_SPOOL_PAGE_SIZE = 4;

// 7 KiB supplementaires liberes en RAM interne.
static char (*existing_spool_labels)[112] = nullptr;
static int existing_spool_count = 0;
static int existing_spool_page = 0;

static W3V03Stage current_stage = W3V03_STAGE_HOME;
static int live_spool_id = 0;
static bool live_left_known = false, live_left_verified = false;
static bool live_right_known = false, live_right_verified = false;

static bool health_bridge_online = false, health_known = false;
static int health_audio_volume = 50;
static int health_weigh_beep_volume = 20;
static int health_protocol_version = 0, health_pending_weight_states = 0;
static int health_registered_devices = 0, health_uid_cache_entries = 0, health_uid_cache_revision = 0;
static bool health_bambuddy_writes_enabled = false;
// V1.8.37 — etat de coherence poids Bambuddy / copie physique NFC.
static int nfc_dirty_count = 0;
static constexpr int NFC_SYNC_MAX_ITEMS = 16;
static constexpr int NFC_SYNC_LABEL_LEN = 112;
static constexpr int NFC_SYNC_PAGE_SIZE = 4;
static char nfc_sync_labels[NFC_SYNC_MAX_ITEMS][NFC_SYNC_LABEL_LEN];
static int nfc_sync_item_count = 0;
// FIX-H: a failed refresh must not be displayed as 'tout est a jour'.
static bool nfc_sync_list_fresh = false;
static int nfc_sync_page = 0;
static bool nfc_sync_selected = false;
static int nfc_sync_selected_spool = 0;
static int nfc_sync_selected_remaining = 0;
static int nfc_sync_left_state = 0;
static int nfc_sync_right_state = 0;
static char nfc_sync_selected_label[NFC_SYNC_LABEL_LEN] = "";
static char nfc_sync_message[160] = "";
static lv_obj_t *nfc_sync_count_chip = nullptr, *nfc_sync_count_label = nullptr;
static lv_obj_t *nfc_sync_prev_button = nullptr, *nfc_sync_next_button = nullptr;

static int offline_saved_gross = 0;
static int offline_saved_pending = 0;
static int offline_saved_review = 0;
static int offline_saved_dirty = 0;
static bool offline_saved_synced = false;

static lv_style_t st_root, st_header, st_card, st_soft, st_ok, st_warn, st_bad, st_info, st_btn, st_btn_secondary;
static bool styles_ready = false;

static void render();
static int pair_ui_state = 0;
static bool pair_ui_has_token = false;
static char pair_ui_code[9] = "";
static char pair_ui_info[120] = "Pret a generer un code.";

static lv_color_t C(uint32_t hex) { return lv_color_hex(hex); }

static void init_styles() {
    if (styles_ready) return;
    styles_ready = true;
    lv_style_init(&st_root); lv_style_set_bg_color(&st_root, C(0x10151D)); lv_style_set_bg_opa(&st_root, LV_OPA_COVER); lv_style_set_text_color(&st_root, C(0xF5F7FA));
    lv_style_init(&st_header); lv_style_set_bg_color(&st_header, C(0x1A2B3E)); lv_style_set_bg_opa(&st_header, LV_OPA_COVER); lv_style_set_border_width(&st_header, 0); lv_style_set_radius(&st_header, 0);
    lv_style_init(&st_card); lv_style_set_bg_color(&st_card, C(0x1B232D)); lv_style_set_bg_opa(&st_card, LV_OPA_COVER); lv_style_set_border_width(&st_card, 1); lv_style_set_border_color(&st_card, C(0x455365)); lv_style_set_radius(&st_card, 10); lv_style_set_pad_all(&st_card, 8); lv_style_set_text_color(&st_card, C(0xF5F7FA));
    lv_style_init(&st_soft); lv_style_set_bg_color(&st_soft, C(0x151C25)); lv_style_set_bg_opa(&st_soft, LV_OPA_COVER); lv_style_set_border_width(&st_soft, 1); lv_style_set_border_color(&st_soft, C(0x344151)); lv_style_set_radius(&st_soft, 8); lv_style_set_pad_all(&st_soft, 7); lv_style_set_text_color(&st_soft, C(0xF5F7FA));
    lv_style_init(&st_ok); lv_style_set_bg_color(&st_ok, C(0x173C2B)); lv_style_set_bg_opa(&st_ok, LV_OPA_COVER); lv_style_set_border_width(&st_ok, 1); lv_style_set_border_color(&st_ok, C(0x41D887)); lv_style_set_radius(&st_ok, 7); lv_style_set_text_color(&st_ok, C(0x9AF0C1)); lv_style_set_pad_all(&st_ok, 0);
    lv_style_init(&st_warn); lv_style_set_bg_color(&st_warn, C(0x453615)); lv_style_set_bg_opa(&st_warn, LV_OPA_COVER); lv_style_set_border_width(&st_warn, 1); lv_style_set_border_color(&st_warn, C(0xF0B633)); lv_style_set_radius(&st_warn, 7); lv_style_set_text_color(&st_warn, C(0xFFD66C)); lv_style_set_pad_all(&st_warn, 0);
    lv_style_init(&st_bad); lv_style_set_bg_color(&st_bad, C(0x451E25)); lv_style_set_bg_opa(&st_bad, LV_OPA_COVER); lv_style_set_border_width(&st_bad, 1); lv_style_set_border_color(&st_bad, C(0xE95F70)); lv_style_set_radius(&st_bad, 7); lv_style_set_text_color(&st_bad, C(0xFF9DA8)); lv_style_set_pad_all(&st_bad, 0);
    lv_style_init(&st_info); lv_style_set_bg_color(&st_info, C(0x17304C)); lv_style_set_bg_opa(&st_info, LV_OPA_COVER); lv_style_set_border_width(&st_info, 1); lv_style_set_border_color(&st_info, C(0x4A9CF4)); lv_style_set_radius(&st_info, 7); lv_style_set_text_color(&st_info, C(0x9CCAFF)); lv_style_set_pad_all(&st_info, 0);
    lv_style_init(&st_btn); lv_style_set_bg_color(&st_btn, C(0x347FF2)); lv_style_set_bg_opa(&st_btn, LV_OPA_COVER); lv_style_set_radius(&st_btn, 8); lv_style_set_text_color(&st_btn, C(0xFFFFFF));
    lv_style_init(&st_btn_secondary); lv_style_set_bg_color(&st_btn_secondary, C(0x28323E)); lv_style_set_bg_opa(&st_btn_secondary, LV_OPA_COVER); lv_style_set_border_width(&st_btn_secondary, 1); lv_style_set_border_color(&st_btn_secondary, C(0x536173)); lv_style_set_radius(&st_btn_secondary, 8); lv_style_set_text_color(&st_btn_secondary, C(0xF0F3F7));
}

static lv_obj_t *lbl(lv_obj_t *parent, const char *text, lv_align_t align, int x, int y, const lv_font_t *font = &lv_font_montserrat_14) {
    lv_obj_t *o = lv_label_create(parent);
    lv_label_set_text(o, text);
    lv_obj_set_style_text_font(o, font, 0);
    lv_obj_set_style_text_color(o, C(0xF5F7FA), 0);
    lv_obj_align(o, align, x, y);
    return o;
}

static lv_obj_t *card(lv_obj_t *parent, int x, int y, int w, int h, bool soft=false) {
    lv_obj_t *o = lv_obj_create(parent); lv_obj_add_style(o, soft ? &st_soft : &st_card, 0); lv_obj_set_pos(o,x,y); lv_obj_set_size(o,w,h); lv_obj_clear_flag(o, LV_OBJ_FLAG_SCROLLABLE); return o;
}

static void chip_apply(lv_obj_t *chip, lv_obj_t *text, const char *value, int state) {
    lv_obj_remove_style(chip, &st_ok, 0); lv_obj_remove_style(chip, &st_warn, 0); lv_obj_remove_style(chip, &st_bad, 0); lv_obj_remove_style(chip, &st_info, 0);
    if (state == 0) lv_obj_add_style(chip,&st_ok,0); else if(state==1) lv_obj_add_style(chip,&st_warn,0); else if(state==2) lv_obj_add_style(chip,&st_bad,0); else lv_obj_add_style(chip,&st_info,0);
    lv_label_set_text(text,value);
}

static lv_obj_t *make_chip(lv_obj_t *parent,const char *text,int x,int y,int w,int state,lv_obj_t **out_label=nullptr) {
    lv_obj_t *o=lv_obj_create(parent); lv_obj_set_pos(o,x,y); lv_obj_set_size(o,w,32); lv_obj_clear_flag(o,LV_OBJ_FLAG_SCROLLABLE);
    lv_obj_t *t=lv_label_create(o); lv_label_set_text(t,text); lv_obj_set_style_text_font(t,&lv_font_montserrat_14,0); lv_obj_set_width(t,w-8); lv_obj_set_style_text_align(t,LV_TEXT_ALIGN_CENTER,0); lv_obj_center(t); chip_apply(o,t,text,state); if(out_label)*out_label=t; return o;
}

static void action_cb(lv_event_t *e) {
    int action=(int)(intptr_t)lv_event_get_user_data(e);
    if(action==W3V03_ACTION_NONE)return;
    pending_action=action;
    W3_LOG.printf("[W3 HMI] TOUCH action=%d ms=%lu\n",
                  action, (unsigned long)millis());
}

static lv_obj_t *make_button(
    lv_obj_t *parent,
    const char *text,
    int x,
    int y,
    int w,
    int action,
    bool primary=true,
    lv_obj_t **out_label=nullptr,
    int click_pad=4
) {
    lv_obj_t *b = lv_button_create(parent);
lv_obj_add_style(b, primary ? &st_btn : &st_btn_secondary, 0);
lv_obj_set_pos(b, x, y);
lv_obj_set_size(b, w, 36);

if (click_pad > 0) {
    lv_obj_set_ext_click_area(b, click_pad);
}

lv_obj_add_event_cb(
    b,
    action_cb,
    LV_EVENT_CLICKED,
    (void *)(intptr_t)action
);
    lv_obj_t *t=lv_label_create(b); lv_label_set_text(t,text); lv_obj_set_style_text_font(t,&lv_font_montserrat_14,0); lv_obj_set_width(t,w-8); lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_DOTS); lv_obj_set_style_text_align(t,LV_TEXT_ALIGN_CENTER,0); lv_obj_center(t); if(out_label)*out_label=t; return b;
}

static int selector_max_page() { return product_selector_option_count > 0 ? (product_selector_option_count - 1) / PRODUCT_SELECTOR_PAGE_SIZE : 0; }
static void selector_render() {
    if (!product_selector_list) return;
    lv_obj_clean(product_selector_list);
    const int maxp = selector_max_page();
    product_selector_page = max(0, min(product_selector_page, maxp));
    const int first = product_selector_page * PRODUCT_SELECTOR_PAGE_SIZE;
    const int end = min(first + PRODUCT_SELECTOR_PAGE_SIZE, product_selector_option_count);
    for (int i = first; i < end; ++i) {
        char row[144];
        snprintf(row, sizeof(row), "%s%s", i == product_selector_selected_index ? "> " : "", product_selector_options[i]);
        const int row_y = (i - first) * 38;
        const int value_w = product_selector_allow_favorites ? 400 : 456;
        make_button(
            product_selector_list,
            row,
            0,
            row_y,
            value_w,
            W3V03_ACTION_PRODUCT_CHOICE_BASE + i,
            i == product_selector_selected_index,
            nullptr,
            0
        );
        if (product_selector_allow_favorites) {
            make_button(
                product_selector_list,
                product_selector_favorite_flags[i] ? "*" : "+",
                406,
                row_y,
                50,
                W3V03_ACTION_PRODUCT_FAVORITE_BASE + i,
                product_selector_favorite_flags[i],
                nullptr,
                0
            );
        }
    }
    char count[40];
    snprintf(count, sizeof(count), "%d/%d (%d)", product_selector_page + 1, maxp + 1, product_selector_option_count);
    lv_label_set_text(product_selector_count_label, count);
    if (maxp <= 0) {
        lv_obj_add_state(product_selector_prev_button, LV_STATE_DISABLED);
        lv_obj_add_state(product_selector_next_button, LV_STATE_DISABLED);
    } else {
        lv_obj_clear_state(product_selector_prev_button, LV_STATE_DISABLED);
        lv_obj_clear_state(product_selector_next_button, LV_STATE_DISABLED);
    }
}
static void selector_prev_cb(lv_event_t*) {
    const int maxp = selector_max_page();
    if (maxp <= 0) return;

    if (product_selector_page <= 0)
        product_selector_page = maxp;
    else
        --product_selector_page;

    selector_render();
}

static void selector_next_cb(lv_event_t*) {
    const int maxp = selector_max_page();
    if (maxp <= 0) return;

    if (product_selector_page >= maxp)
        product_selector_page = 0;
    else
        ++product_selector_page;

    selector_render();
}

static void draw_header(){
    lv_obj_t*top=lv_obj_create(scr);lv_obj_add_style(top,&st_header,0);lv_obj_set_size(top,UI_W,HEADER_H);lv_obj_set_pos(top,0,0);lv_obj_set_style_pad_all(top,0,0);lv_obj_clear_flag(top,LV_OBJ_FLAG_SCROLLABLE);
    lbl(top,"Wylyn3D",LV_ALIGN_LEFT_MID,10,0,&lv_font_montserrat_14);
    wifi_chip=make_chip(top,"Wi-Fi ...",258,5,96,1,&wifi_label); bridge_chip=make_chip(top,"Bridge ...",360,5,110,1,&bridge_label);
}

static void clear_content(){
    // Le clavier Wi-Fi est volontairement attache directement a scr afin
    // d'eviter tout clipping par le conteneur content (278 px).
    if(wifi_ui_keyboard){
        lv_obj_del(wifi_ui_keyboard);
        wifi_ui_keyboard=nullptr;
    }

    ui_keyboard_target_ta = nullptr;
    bridge_ui_address_ta = nullptr;
    bridge_ui_status_label = nullptr;

    if(!content)return;lv_obj_clean(content); nfc_notice = nullptr; w3_p21e_prepared_weight_label = nullptr; w3_p21e_prepared_weight_open = false; nfc_pending_popup = nullptr; weight_sync_label = nullptr;
    weight_value=weight_chip=weight_chip_label=nullptr;scale_home_chip=scale_home_chip_label=nullptr;scale_value=scale_state_chip=scale_state_label=nullptr;scale_title=scale_gross_label=scale_info_title=nullptr;scale_known_layout=false;home_next_spool_label=scale_next_spool_label=nullptr;scale_link_chip=scale_link_label=nullptr;scale_instant_label=scale_range_label=scale_raw_label=scale_config_label=scale_message_label=nullptr;scale_tare_button=nullptr;scale_nfc_override_label=nullptr;advanced_u177_label=nullptr;nfc_home_chip=nfc_home_chip_label=nullptr;left_chip=left_chip_label=right_chip=right_chip_label=nullptr;encoding_instruction_label=encoding_progress_chip=encoding_progress_label=nullptr;bridge_session_chip=bridge_session_label=offline_chip=offline_chip_label=nullptr;
    product_selector=nullptr;product_selector_count_label=product_selector_list=nullptr;product_selector_prev_button=product_selector_next_button=nullptr;product_weight_editor=product_weight_editor_value_label=product_weight_editor_catalog_label=nullptr;
    product_nominal_editor=product_nominal_editor_value_label=product_nominal_button=product_nominal_button_label=nullptr;
    product_brand_button=product_brand_button_label=product_material_button=product_material_button_label=product_subtype_button=product_subtype_button_label=product_color_button=product_color_button_label=product_core_button=product_core_button_label=product_core_weight_button=product_core_weight_button_label=nullptr;product_summary_label=product_color_info_label=product_message_label=nullptr;product_confirm_button=product_confirm_button_label=nullptr;product_favorites_filter_button=product_favorites_filter_label=product_favorite_toggle_button=product_favorite_toggle_label=nullptr;
    nfc_sync_count_chip=nfc_sync_count_label=nfc_sync_prev_button=nfc_sync_next_button=nullptr;
}

static void draw_home(){
    clear_content();
    lbl(content,"Wylyn3D Station",LV_ALIGN_TOP_LEFT,12,8,&lv_font_montserrat_30);

    scale_home_chip=make_chip(content,home_scale_badge_text,12,52,136,home_scale_badge_state,&scale_home_chip_label);
    // Le statut de la balance est aussi un raccourci tactile, sans
    // modifier son apparence ni le bouton Balance deja existant.
    lv_obj_add_flag(scale_home_chip, LV_OBJ_FLAG_CLICKABLE);
    lv_obj_set_ext_click_area(scale_home_chip, 6);
    lv_obj_add_event_cb(scale_home_chip, action_cb, LV_EVENT_CLICKED,
                        (void *)(intptr_t)W3V03_ACTION_SHOW_SCALE);
    nfc_home_chip=make_chip(
        content,
        nfc_ui_active?(nfc_ui_manual?"NFC : manuel":"NFC : actif"):"NFC : veille",
        156,52,108,nfc_ui_active?0:3,&nfc_home_chip_label
    );
    bridge_session_chip=make_chip(content,home_encoding_badge_text,272,52,196,home_encoding_badge_state,&bridge_session_label);

    weight_sync_label = lbl(content, weight_sync_message, LV_ALIGN_TOP_LEFT, 12, 84);
    lv_obj_set_width(weight_sync_label, 456);
    lv_label_set_long_mode(weight_sync_label, LV_LABEL_LONG_MODE_DOTS);

    lv_obj_t*c=card(content,12,102,456,78,true);
    home_next_spool_label=lbl(c,"Posez votre bobine",LV_ALIGN_TOP_LEFT,12,4,&lv_font_montserrat_14);
    // L'etat actif sera reapplique a chaque reconstruction de l'accueil.
    lv_obj_set_style_text_color(home_next_spool_label,
        C(next_spool_indicator==1?0x9AF0C1:
          next_spool_indicator==3?0xFFD66C:0xC1CAD8),0);
    lv_label_set_text(home_next_spool_label,
        next_spool_indicator==1?"PRETE POUR LA PROCHAINE BOBINE":
        next_spool_indicator==2?"Mesure et NFC en cours...":
        next_spool_indicator==3?"Pesee terminee : retirez la bobine":
        "Posez votre bobine");
    lbl(c,"Balance automatique - poids et tags NFC",LV_ALIGN_TOP_LEFT,12,32);
    lbl(c,"Retrait sans choix : retour au STOCK",LV_ALIGN_TOP_LEFT,12,54);

    if(nfc_dirty_count>0 || offline_queue_pending_ui+offline_queue_review_ui>0) {
        char sync_text[72];
        snprintf(sync_text,sizeof(sync_text),"NFC a synchroniser : %d",nfc_dirty_count);
        make_button(content,sync_text,12,186,266,W3V03_ACTION_SHOW_NFC_SYNC,nfc_dirty_count>0,nullptr,2);
        char offline_text[48];
        snprintf(offline_text,sizeof(offline_text),"Hors ligne : %d / 8",
                 min(8,offline_queue_pending_ui+offline_queue_review_ui));
        lv_obj_t* offline_btn=make_button(content,offline_text,288,186,180,
                    W3V03_ACTION_SHOW_OFFLINE_QUEUE,
                    offline_queue_pending_ui+offline_queue_review_ui>0,nullptr,2);
        if (offline_queue_pending_ui+offline_queue_review_ui==0)
            lv_obj_add_state(offline_btn,LV_STATE_DISABLED);
    } else {
        lbl(content,"NFC et file hors ligne : aucune action en attente",LV_ALIGN_TOP_LEFT,16,191);
    }

    make_button(content,"Reglages",12,226,142,W3V03_ACTION_SHOW_HEALTH,false, nullptr, 8);
    make_button(content,"Balance",164,226,142,W3V03_ACTION_SHOW_SCALE,true, nullptr, 8);
    make_button(content,"Nouvelle bobine",316,226,152,W3V03_ACTION_START_DEMO,false, nullptr, 8);

    // Affiche une alerte seulement pour une nouvelle attente. La page Balance
    // reste prioritaire lors d'une pose : le changement de stage la ferme.
    if(nfc_dirty_count > 0 && nfc_dirty_count > nfc_pending_popup_ack_count) {
        nfc_pending_popup=card(content,12,40,456,195);
        lv_obj_move_foreground(nfc_pending_popup);
        lbl(nfc_pending_popup,"NFC en attente",LV_ALIGN_TOP_LEFT,12,9,&lv_font_montserrat_30);
        char message[104];
        snprintf(message,sizeof(message),"%d bobine(s) a synchroniser.\nLes tags pourront etre mis a jour depuis cette page.",nfc_dirty_count);
        lv_obj_t *notice=lbl(nfc_pending_popup,message,LV_ALIGN_TOP_LEFT,12,56);
        lv_obj_set_width(notice,425);
        lv_label_set_long_mode(notice,LV_LABEL_LONG_MODE_WRAP);
        make_button(nfc_pending_popup,"Voir les NFC",12,137,201,W3V03_ACTION_SHOW_NFC_SYNC,true,nullptr,6);
        make_button(nfc_pending_popup,"Plus tard",225,137,207,W3V03_ACTION_NFC_PENDING_LATER,false,nullptr,6);
    }
}

static void draw_weight(){
    clear_content();
    lv_obj_t*l=card(content,10,8,224,248),*r=card(content,242,8,228,248);
    lbl(l,"1/4  Pesee",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);weight_value=lbl(l,"0 g",LV_ALIGN_CENTER,0,-12,&lv_font_montserrat_30);weight_chip=make_chip(l,"Mesure...",24,198,176,1,&weight_chip_label);
    lbl(r,"Bobine",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);lbl(r,"Mesure reelle\nAttente d'un poids stable...",LV_ALIGN_TOP_LEFT,0,46);make_chip(r,"BALANCE REELLE",18,148,188,0);make_button(r,"Annuler",48,198,130,W3V03_ACTION_CANCEL,false);
}

static void draw_scale(){
    clear_content();
    lv_obj_t*l=card(content,10,8,224,248),*r=card(content,242,8,228,248);

    scale_title=lbl(l,"Balance",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);
    scale_value=lbl(l,"---.- g",LV_ALIGN_CENTER,0,-46,&lv_font_montserrat_30);
    lv_obj_set_width(scale_value,208);
    lv_obj_set_style_text_align(scale_value,LV_TEXT_ALIGN_CENTER,0);
    lv_obj_align(scale_value,LV_ALIGN_CENTER,0,-46);
    lv_label_set_long_mode(scale_value,LV_LABEL_LONG_MODE_DOTS);
    scale_gross_label=lbl(l,"",LV_ALIGN_TOP_LEFT,18,90);
    // Un vrai libelle (non cliquable), distinct du bouton TARE situe dessous.
    scale_state_chip=nullptr;
    scale_state_label=lbl(l,"Initialisation...",LV_ALIGN_TOP_LEFT,18,111);
    lv_obj_set_width(scale_state_label,188);
    lv_label_set_long_mode(scale_state_label,LV_LABEL_LONG_MODE_DOTS);
    make_button(l,scale_auto_zero_enabled ? "ZERO AUTO : ON" : "ZERO AUTO : OFF",
                18,129,188,W3V03_ACTION_ZERO_AUTO_TOGGLE,false,&scale_auto_zero_label,0);
    scale_tare_button=make_button(l,"TARE",18,168,188,W3V03_ACTION_TARE_SCALE,true);
    lv_obj_add_state(scale_tare_button,LV_STATE_DISABLED);
    make_button(l,"Outils / diag.",18,207,188,W3V03_ACTION_SHOW_TOOLS,false,nullptr,2);

#if W3_DEBUG_SCALE_SIM_UI
    scale_sim_minus_button=make_button(l,"-10 g",18,158,90,W3V03_ACTION_SCALE_SIM_MINUS_10,false,nullptr,8);
    scale_sim_plus_button=make_button(l,"+10 g",116,158,90,W3V03_ACTION_SCALE_SIM_PLUS_10,true,nullptr,8);
    lv_obj_add_flag(scale_sim_minus_button,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(scale_sim_plus_button,LV_OBJ_FLAG_HIDDEN);

    scale_sim_empty_button=make_button(l,"Vide",0,202,64,W3V03_ACTION_SCALE_SIM_EMPTY,false);
    scale_sim_spool_button=make_button(l,"842 g",70,202,64,W3V03_ACTION_SCALE_SIM_SPOOL,true);
    scale_sim_used_button=make_button(l,"731 g",140,202,64,W3V03_ACTION_SCALE_SIM_USED,false);
    lv_obj_add_flag(scale_sim_empty_button,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(scale_sim_spool_button,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(scale_sim_used_button,LV_OBJ_FLAG_HIDDEN);
#endif

    scale_info_title=lbl(r,"Mesure",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);
    lv_obj_set_width(scale_info_title,208);
    lv_label_set_long_mode(scale_info_title,LV_LABEL_LONG_MODE_DOTS);
    scale_link_chip=make_chip(r,"Source balance ...",0,38,200,1,&scale_link_label);
    // V1.8.76 : garder toutes les infos de diagnostic mais liberer une
    // ligne complete pour un acces direct au parcours Nouvelle bobine.
    scale_instant_label=lbl(r,"Confirme : --.- g",LV_ALIGN_TOP_LEFT,0,76);
    scale_range_label=lbl(r,"Variation : --.- g",LV_ALIGN_TOP_LEFT,0,101);
    scale_raw_label=lbl(r,"",LV_ALIGN_TOP_LEFT,0,108);
    scale_config_label=lbl(r,"Tare ?  Cal ?",LV_ALIGN_TOP_LEFT,0,124);
    scale_message_label=lbl(r,"",LV_ALIGN_TOP_LEFT,0,144);
    // P8 : la ligne diagnostic cachee demeure cachee; indicateur independant.
    scale_next_spool_label=lbl(r,"",LV_ALIGN_TOP_LEFT,0,144);
    lv_obj_set_width(scale_next_spool_label,208);
    lv_label_set_long_mode(scale_next_spool_label,LV_LABEL_LONG_MODE_DOTS);
    lv_obj_set_style_text_color(scale_next_spool_label,
        C(next_spool_indicator==1?0x9AF0C1:
          next_spool_indicator==3?0xFFD66C:0xC1CAD8),0);
    lv_label_set_text(scale_next_spool_label,
        next_spool_indicator==1?"PRETE : bobine suivante":
        next_spool_indicator==2?"Mesure / NFC en cours":
        next_spool_indicator==3?"BIP OK : retirez bobine":"");
    // RAW and transient diagnostics have moved to Outils.
    lv_obj_add_flag(scale_raw_label,LV_OBJ_FLAG_HIDDEN);
    lv_obj_add_flag(scale_message_label,LV_OBJ_FLAG_HIDDEN);
    // Toujours garder les 5 lignes a l'interieur de la carte droite 228 px.
    lv_obj_t* info_lines[] = {
        scale_instant_label, scale_range_label, scale_raw_label,
        scale_config_label, scale_message_label
    };
    for (lv_obj_t* line : info_lines) {
        lv_obj_set_width(line,205);
        lv_label_set_long_mode(line,LV_LABEL_LONG_MODE_DOTS);
    }
    // Le choix de destination est disponible a chaque pesee.
    // Il reste accessible tant que la bobine est sur le plateau.
    make_button(r,"Destination",0,164,101,W3V03_ACTION_DEST_OPEN,true,nullptr,0);
    make_button(r,"Nouv. bobine",108,164,100,W3V03_ACTION_START_DEMO,false,nullptr,0);
    make_button(r,nfc_ui_manual?"NFC stop":"NFC 30s",0,204,100,W3V03_ACTION_NFC_OVERRIDE,false,&scale_nfc_override_label,0);
    make_button(r,"Retour",108,204,100,W3V03_ACTION_BACK_HOME,false,nullptr,0);
}



// V1.8.89 : assistant de recuperation du zero, independant de CALIBRER.
// Les etapes executent les memes fonctions V1.8.88 que le moniteur serie.
static void draw_zero_recovery() {
    clear_content();
    zero_ui_timer_label = nullptr;
    lv_obj_t* left = card(content, 8, 8, 226, 252);
    lv_obj_t* right = card(content, 242, 8, 230, 252);
    lbl(left, "RECUPERATION DU ZERO", LV_ALIGN_TOP_LEFT, 0, 0, &lv_font_montserrat_14);
    const char* title = "1/3";
    const char* detail = "Plateau VIDE.\nRetirez bobine et objets.\nConfirmez seulement\nsi le support est vide.";
    const char* button = "CONFIRMER VIDE";
    int action = W3V03_ACTION_ZERO_PREPARE;
    if (zero_ui_step == 1) {
        title = "2/3";
        detail = "Poser une masse SANS NFC\nd'au moins 100 g.\nAttendre la stabilite.";
        button = "MASSE POSEE";
        action = W3V03_ACTION_ZERO_LOAD;
    } else if (zero_ui_step == 2) {
        title = "3/3";
        detail = "Retirer la masse.\nPlateau totalement VIDE.\nConfirmer avant tare.";
        button = "CONFIRMER LE VIDE";
        action = W3V03_ACTION_ZERO_CONFIRM;
    } else if (zero_ui_step == 3) {
        title = "TARE EN COURS";
        detail = "Patientez.\nVerification RAW et zero,\npuis sauvegarde NVS.\nNe touchez pas au plateau.";
        button = nullptr;
    } else if (zero_ui_step == 4) {
        title = "ZERO VALIDE";
        detail = "Reference sauvegardee.\nLa balance peut etre\nutilisee normalement.";
        button = nullptr;
    } else if (zero_ui_step == 5) {
        title = "ECHEC";
        detail = "Reference non validee.\nConsultez le message puis\nrecommencez si necessaire.";
        button = nullptr;
    }
    lbl(left, title, LV_ALIGN_TOP_LEFT, 0, 31, &lv_font_montserrat_30);
    lv_obj_t* steps = lbl(left, detail, LV_ALIGN_TOP_LEFT, 0, 81);
    lv_obj_set_width(steps, 205);
    lv_label_set_long_mode(steps, LV_LABEL_LONG_MODE_WRAP);
    if (button) make_button(left, button, 8, 203, 194, action, true, nullptr, 4);

    lbl(right, "SECURITE", LV_ALIGN_TOP_LEFT, 0, 0, &lv_font_montserrat_14);
    lv_obj_t* warning = lbl(right,
        "Ne jamais valider avec\nune bobine sur le plateau.\nMasse >= 100 g, sans NFC.",
        LV_ALIGN_TOP_LEFT, 0, 26);
    lv_obj_set_width(warning, 207);
    lv_label_set_long_mode(warning, LV_LABEL_LONG_MODE_WRAP);
    lv_obj_t* status = lbl(right,
        zero_ui_message[0] ? zero_ui_message : "Controle du capteur...",
        LV_ALIGN_TOP_LEFT, 0, 108);
    lv_obj_set_width(status, 207);
    lv_label_set_long_mode(status, LV_LABEL_LONG_MODE_WRAP);
    zero_ui_timer_label = lbl(right, "", LV_ALIGN_TOP_LEFT, 0, 186);
    lv_obj_set_width(zero_ui_timer_label, 205);
    if (zero_ui_seconds >= 0 && zero_ui_step < 3 && zero_ui_step > 0)
        lv_label_set_text_fmt(zero_ui_timer_label, "Temps restant : %d s", zero_ui_seconds);
    if (zero_ui_step != 3) {
        make_button(right, zero_ui_step >= 4 ? "RETOUR BALANCE" : "ANNULER",
                    8, 203, 202, W3V03_ACTION_ZERO_CANCEL, false, nullptr, 4);
    } else {
        lbl(right, "Ne pas interrompre", LV_ALIGN_TOP_LEFT, 10, 209);
    }
}

static void draw_scale_cal(){
    clear_content();
    lv_obj_t* left = card(content,8,8,226,252);
    lv_obj_t* right = card(content,242,8,230,252);
    char b[96];
    snprintf(b,sizeof(b),"Calibration %d/5",cal_step+1);
    lbl(left,b,LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_14);
    if (cal_step == 2 && cal_ui_wait_seconds >= 0) {
        // Compte a rebours en temps reel. Aucune commande I2C dans le rendu.
        lbl(left,"Bobine en place",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"Reference : %s g",cal_reference);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,80);
        lbl(left,"Ne touchez plus la bobine.\nLa mesure commencera\nautomatiquement.",LV_ALIGN_TOP_LEFT,0,118);
        lbl(right,"STABILISATION",LV_ALIGN_TOP_LEFT,0,15,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"Encore %d s",cal_ui_wait_seconds);
        lbl(right,b,LV_ALIGN_TOP_LEFT,0,65,&lv_font_montserrat_30);
        lv_obj_t*bar = lv_bar_create(right);
        lv_obj_set_size(bar,202,20);
        lv_obj_set_pos(bar,10,139);
        lv_bar_set_range(bar,0,5);
        lv_bar_set_value(bar,5-cal_ui_wait_seconds,LV_ANIM_OFF);
        lbl(right,"Acquisition a la fin\ndu compte a rebours.",LV_ALIGN_TOP_LEFT,0,174);
        return;
    }
    if (cal_ui_busy) {
        lbl(left,"Operation en cours",LV_ALIGN_TOP_LEFT,0,36,&lv_font_montserrat_14);
        lv_obj_t*desc = lbl(left,cal_message,LV_ALIGN_TOP_LEFT,0,78);
        lv_obj_set_width(desc,210);
        lv_label_set_long_mode(desc,LV_LABEL_LONG_MODE_WRAP);
        lbl(left,"Ne touchez pas la masse.\nPatientez jusqu'au resultat.",LV_ALIGN_TOP_LEFT,0,162);
        lbl(right,"ETAT DE LA MESURE",LV_ALIGN_TOP_LEFT,0,20,&lv_font_montserrat_14);
        if (cal_ui_collected > 0) {
            snprintf(b,sizeof(b),"Lectures : %d / %d",cal_ui_collected,cal_ui_total);
            lbl(right,b,LV_ALIGN_TOP_LEFT,0,68);
            snprintf(b,sizeof(b),"Valides : %d",cal_ui_valid);
            lbl(right,b,LV_ALIGN_TOP_LEFT,0,97);
        } else {
            lbl(right,"Preparation / controle...",LV_ALIGN_TOP_LEFT,0,78);
        }
        lv_obj_t*bar = lv_bar_create(right);
        lv_obj_set_size(bar,202,20);
        lv_obj_set_pos(bar,10,144);
        lv_bar_set_range(bar,0,cal_ui_total>0?cal_ui_total:18);
        lv_bar_set_value(bar,cal_ui_collected,LV_ANIM_OFF);
        lbl(right,"Les boutons reviennent\na la fin de l'operation.",LV_ALIGN_TOP_LEFT,0,185);
        return;
    }
    if (cal_step == 0) {
        lbl(left,"Plateau VIDE",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        lbl(left,"Retirez la bobine.\nLaissez le support fixe.\nAppuyez sur FAIRE LA TARE.\nLe zero sera verifie.",LV_ALIGN_TOP_LEFT,0,70);
        lbl(right,"Etape 1 : zero",LV_ALIGN_TOP_LEFT,0,12,&lv_font_montserrat_14);
        make_button(right,"FAIRE LA TARE",12,94,188,W3V03_ACTION_CAL_TARE,true,nullptr,8);
    } else if (cal_step == 1) {
        lbl(left,"Poids connu",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"%s g",cal_reference[0]?cal_reference:"----");
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,80,&lv_font_montserrat_30);
        lbl(left,"Masse REELLE connue :\n100 a 4000 g.\nTouchez Suivant.",LV_ALIGN_TOP_LEFT,0,139);
        static const char* digits[12] = {"1","2","3","4","5","6","7","8","9","Effacer","0","Suivant"};
        for (int i=0;i<12;i++) {
            int col=i%3, line=i/3;
            int action = i==9 ? W3V03_ACTION_CAL_ERASE :
                         i==11 ? W3V03_ACTION_CAL_NEXT :
                         W3V03_ACTION_CAL_DIGIT_BASE+(i==10?0:(i+1));
            make_button(right,digits[i],3+col*72,24+line*47,68,action,
                        i==11,nullptr,2);
        }
    } else if (cal_step == 2) {
        lbl(left,"Posez la masse",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"Reference : %s g",cal_reference);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,80);
        lbl(left,"Posez la bobine.\nPuis touchez le bouton\nBOBINE POSEE.\nLe suivi sera automatique.",LV_ALIGN_TOP_LEFT,0,112);
        lbl(right,"Quand la bobine est en place",LV_ALIGN_TOP_LEFT,0,32);
        make_button(right,"BOBINE POSEE",12,94,188,W3V03_ACTION_CAL_MEASURE,true,nullptr,8);
        make_button(right,"Changer poids",12,140,188,W3V03_ACTION_CAL_BACK,false);
    } else if (cal_step == 3) {
        lbl(left,"Verification",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"Mesure : %.1f g",(double)cal_measured);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,76);
        snprintf(b,sizeof(b),"Reference : %s g",cal_reference);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,105);
        snprintf(b,sizeof(b),"GAP : %.3f",(double)cal_old_gap);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,134);
        snprintf(b,sizeof(b),"Nouveau : %.3f",(double)cal_new_gap);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,163);
        lbl(right,"GAP non ecrit.\nLaissez la masse en place.\nAppuyez pour appliquer.",LV_ALIGN_TOP_LEFT,0,18);
        make_button(right,"APPLIQUER",12,106,188,W3V03_ACTION_CAL_APPLY,true,nullptr,8);
        make_button(right,"Remesurer",12,154,188,W3V03_ACTION_CAL_BACK,false);
    } else {
        lbl(left,"Calibration OK",LV_ALIGN_TOP_LEFT,0,32,&lv_font_montserrat_14);
        snprintf(b,sizeof(b),"Poids : %.2f g",(double)cal_verified);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,82);
        snprintf(b,sizeof(b),"GAP : %.3f",(double)cal_new_gap);
        lbl(left,b,LV_ALIGN_TOP_LEFT,0,113);
        lbl(right,"Retirez la masse\net verifiez le zero.\nLa tare reste\ndisponible.",LV_ALIGN_TOP_LEFT,0,35);
        make_button(right,"TERMINER",12,154,188,W3V03_ACTION_CAL_CLOSE,true,nullptr,8);
    }
    // Un message court reste visible pendant toute la procedure.
    lv_obj_t* notice = lbl(left,cal_message,LV_ALIGN_TOP_LEFT,0,195);
    lv_obj_set_width(notice,204);
    lv_label_set_long_mode(notice,LV_LABEL_LONG_MODE_WRAP);
    if (cal_step != 4)
        make_button(right,"Annuler",12,206,188,W3V03_ACTION_CAL_CLOSE,false,nullptr,8);
}

static void draw_product(){
    clear_content();
    lbl(content,"2/4  Produit",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);
    // FIX-N-RF1-UI1: point d'entree direct vers le parcours NFC existant.
    // Le bouton reste disponible meme pendant le chargement du catalogue.
    lbl(content,"* favori",LV_ALIGN_TOP_LEFT,225,13);
    make_button(content,"Bobine existante",302,3,166,
        W3V03_ACTION_PRODUCT_EXISTING_SPOOL,false,nullptr,0);

    lv_obj_t*l=card(content,10,42,225,174,true),*r=card(content,242,42,228,174,true);char b[120];
    lbl(l,"Marque",LV_ALIGN_TOP_LEFT,0,0);snprintf(b,sizeof(b),"%s",product_brand[0]?product_brand:"--");product_brand_button=make_button(l,b,70,0,145,W3V03_ACTION_PRODUCT_BRAND,false,&product_brand_button_label);
    lbl(l,"Matiere",LV_ALIGN_TOP_LEFT,0,43);snprintf(b,sizeof(b),"%s",product_material[0]?product_material:"--");product_material_button=make_button(l,b,70,43,145,W3V03_ACTION_PRODUCT_MATERIAL,false,&product_material_button_label);
    lbl(l,"Gamme",LV_ALIGN_TOP_LEFT,0,86);snprintf(b,sizeof(b),"%s",product_subtype[0]?product_subtype:"--");product_subtype_button=make_button(l,b,70,86,145,W3V03_ACTION_PRODUCT_SUBTYPE,false,&product_subtype_button_label);
    lbl(l,"Couleur",LV_ALIGN_TOP_LEFT,0,129);snprintf(b,sizeof(b),"%s",product_color[0]?product_color:"--");product_color_button=make_button(l,b,70,129,145,W3V03_ACTION_PRODUCT_COLOR,false,&product_color_button_label);
    lbl(r,"Bobine",LV_ALIGN_TOP_LEFT,0,0);snprintf(b,sizeof(b),"%s",product_core[0]?product_core:"Choisir la bobine");product_core_button=make_button(r,b,54,0,166,W3V03_ACTION_PRODUCT_CORE,false,&product_core_button_label);
    lbl(r,"Poids",LV_ALIGN_TOP_LEFT,0,43);snprintf(b,sizeof(b),product_core[0]?"%d g%s":"-- g",product_core_weight_g,product_core_weight_g!=product_core_catalog_weight_g?"*":"");product_core_weight_button=make_button(r,b,54,43,166,W3V03_ACTION_PRODUCT_CORE_WEIGHT,false,&product_core_weight_button_label);if(!product_core[0])lv_obj_add_state(product_core_weight_button,LV_STATE_DISABLED);
    if(product_preparation_mode_ui) {
        snprintf(b,sizeof(b),"Nominal : %d g",product_nominal_weight_g_ui);
        product_nominal_button=make_button(r,b,54,87,166,W3V03_ACTION_PRODUCT_NOMINAL_EDIT,false,&product_nominal_button_label);
        if(product_loading)lv_obj_add_state(product_nominal_button,LV_STATE_DISABLED);
    } else {
        if(product_gross_weight_g>20){int filament=product_gross_weight_g-product_core_weight_g;if(filament<0)filament=0;snprintf(b,sizeof(b),"Brut %d g / Filament ~%d g",product_gross_weight_g,filament);}else{snprintf(b,sizeof(b),"Poids : en attente");}
        product_summary_label=lbl(r,b,LV_ALIGN_TOP_LEFT,0,88);lv_obj_set_width(product_summary_label,210);lv_label_set_long_mode(product_summary_label,LV_LABEL_LONG_MODE_WRAP);
    }
    if(product_color_hex[0])snprintf(b,sizeof(b),"Couleur : %s",product_color_hex);else b[0]='\0';product_color_info_label=lbl(r,b,LV_ALIGN_TOP_LEFT,0,126);
    product_message_label=lbl(content,product_message,LV_ALIGN_TOP_LEFT,10,216);lv_obj_set_width(product_message_label,270);lv_label_set_long_mode(product_message_label,LV_LABEL_LONG_MODE_DOTS);
    make_button(content,"Annuler",10,238,130,W3V03_ACTION_CANCEL,false, nullptr, 8);
    make_button(content,"Reset",150,238,128,W3V03_ACTION_PRODUCT_RESET_FILTERS,false, nullptr, 6);
    product_confirm_button=make_button(content,product_preparation_mode_ui?"Creer sans peser":"Creer et encoder",290,238,180,W3V03_ACTION_CONFIRM_PRODUCT,true,&product_confirm_button_label);
    if (product_loading || strstr(product_message,"Catalogue indisponible") != nullptr) {
        lv_obj_add_state(product_brand_button,LV_STATE_DISABLED);
        lv_obj_add_state(product_material_button,LV_STATE_DISABLED);
        lv_obj_add_state(product_subtype_button,LV_STATE_DISABLED);
        lv_obj_add_state(product_color_button,LV_STATE_DISABLED);
        lv_obj_add_state(product_core_button,LV_STATE_DISABLED);
    }
    if (product_loading || !product_ready)
        lv_obj_add_state(product_confirm_button,LV_STATE_DISABLED);
}


static void refresh_product_widgets(){
    if(current_stage!=W3V03_STAGE_PRODUCT||!product_brand_button_label)return;char b[128];
    const bool selector_wait=product_loading || strstr(product_message,"Catalogue indisponible") != nullptr;
    lv_obj_t *selector_buttons[] = {product_brand_button,product_material_button,
        product_subtype_button,product_color_button,product_core_button};
    for (lv_obj_t *btn : selector_buttons) {
        if (!btn) continue;
        if (selector_wait) lv_obj_add_state(btn,LV_STATE_DISABLED);
        else lv_obj_clear_state(btn,LV_STATE_DISABLED);
    }
    snprintf(b,sizeof(b),"%s",product_brand[0]?product_brand:"--");lv_label_set_text(product_brand_button_label,b);
    snprintf(b,sizeof(b),"%s",product_material[0]?product_material:"--");lv_label_set_text(product_material_button_label,b);
    snprintf(b,sizeof(b),"%s",product_subtype[0]?product_subtype:"--");lv_label_set_text(product_subtype_button_label,b);
    snprintf(b,sizeof(b),"%s",product_color[0]?product_color:"--");lv_label_set_text(product_color_button_label,b);
    snprintf(b,sizeof(b),"%s",product_core[0]?product_core:"Choisir la bobine");lv_label_set_text(product_core_button_label,b);
    if(product_core[0]){snprintf(b,sizeof(b),"%d g%s",product_core_weight_g,product_core_weight_g!=product_core_catalog_weight_g?"*":"");lv_obj_clear_state(product_core_weight_button,LV_STATE_DISABLED);}else{snprintf(b,sizeof(b),"-- g");lv_obj_add_state(product_core_weight_button,LV_STATE_DISABLED);}lv_label_set_text(product_core_weight_button_label,b);
    if(product_preparation_mode_ui){
        if(product_nominal_button_label){snprintf(b,sizeof(b),"Nominal : %d g",product_nominal_weight_g_ui);lv_label_set_text(product_nominal_button_label,b);}
    }else{
        if(product_gross_weight_g>20){int filament=product_gross_weight_g-product_core_weight_g;if(filament<0)filament=0;snprintf(b,sizeof(b),"Brut %d g / Filament ~%d g",product_gross_weight_g,filament);}else{snprintf(b,sizeof(b),"Poids : en attente");}
        if(product_summary_label)lv_label_set_text(product_summary_label,b);
    }
    if(product_nominal_button){if(product_loading)lv_obj_add_state(product_nominal_button,LV_STATE_DISABLED);else lv_obj_clear_state(product_nominal_button,LV_STATE_DISABLED);}
    if(product_nominal_editor_value_label){snprintf(b,sizeof(b),"%d g",product_nominal_weight_g_ui);lv_label_set_text(product_nominal_editor_value_label,b);}
    snprintf(b,sizeof(b),product_color_hex[0]?"Couleur : %s":"",product_color_hex);lv_label_set_text(product_color_info_label,b);
    lv_label_set_text(product_message_label,product_message);
    lv_label_set_text(product_confirm_button_label,product_loading?"Chargement...":(product_preparation_mode_ui?"Creer sans peser":"Creer et encoder"));if(product_loading||!product_ready)lv_obj_add_state(product_confirm_button,LV_STATE_DISABLED);else lv_obj_clear_state(product_confirm_button,LV_STATE_DISABLED);
    if(product_weight_editor&&product_weight_editor_value_label){snprintf(b,sizeof(b),"%d g%s",product_core_weight_g,product_core_weight_g!=product_core_catalog_weight_g?" *":"");lv_label_set_text(product_weight_editor_value_label,b);}
}


static void draw_encoding(){
    clear_content();lbl(content,"3/4  Encodage NFC",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);char w[64];snprintf(w,sizeof(w),"Poids : %d g",product_gross_weight_g);lbl(content,w,LV_ALIGN_TOP_LEFT,300,10);
    lv_obj_t*l=card(content,10,46,225,150,true),*r=card(content,242,46,228,150,true);lbl(l,"GAUCHE",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);left_chip=make_chip(l,"Recherche...",8,48,205,3,&left_chip_label);lbl(l,"Face gauche",LV_ALIGN_BOTTOM_LEFT,0,0);lbl(r,"DROIT",LV_ALIGN_TOP_LEFT,0,0,&lv_font_montserrat_30);right_chip=make_chip(r,"Recherche...",8,48,208,3,&right_chip_label);lbl(r,"Face droite",LV_ALIGN_BOTTOM_LEFT,0,0);
    encoding_instruction_label=lbl(content,"Laissez les deux tags en place : lecture, gravure et verification.",LV_ALIGN_TOP_LEFT,10,198);
    lv_obj_set_width(encoding_instruction_label,450);
    lv_label_set_long_mode(encoding_instruction_label,LV_LABEL_LONG_MODE_WRAP);
    encoding_progress_chip=make_chip(content,"0 / 2 verifies",352,238,118,3,&encoding_progress_label);
    make_button(content,"Annuler l'encodage",10,238,228,W3V03_ACTION_NFC_CANCEL_REQUEST,false,nullptr,6);
}

static void draw_live_session(){
    clear_content();

    lbl(content,"Encodage NFC",LV_ALIGN_TOP_LEFT,10,6,&lv_font_montserrat_30);

    char b[64];
    snprintf(b,sizeof(b),live_spool_id>0?"Bobine #%d":"En attente",live_spool_id);
    make_chip(content,b,352,8,118,live_spool_id>0?3:1);

    lv_obj_t*l=card(content,10,54,225,132,true);
    lv_obj_t*r=card(content,242,54,228,132,true);

    lbl(l,"Tag gauche",LV_ALIGN_TOP_LEFT,4,2,&lv_font_montserrat_14);
    make_chip(
        l,
        !live_left_known ? "En attente" : (live_left_verified ? "Verifie" : "Detecte"),
        8,44,205,
        live_left_verified ? 0 : (live_left_known ? 3 : 1)
    );

    lbl(r,"Tag droit",LV_ALIGN_TOP_LEFT,4,2,&lv_font_montserrat_14);
    make_chip(
        r,
        !live_right_known ? "En attente" : (live_right_verified ? "Verifie" : "Detecte"),
        8,44,208,
        live_right_verified ? 0 : (live_right_known ? 3 : 1)
    );

    lbl(content,"Laissez les deux tags en place : lecture, gravure et verification.",LV_ALIGN_TOP_LEFT,10,194);
    lbl(content,"La session se termine automatiquement quand les 2 tags sont verifies.",LV_ALIGN_TOP_LEFT,10,216);

    make_button(
        content,
        "Annuler l'encodage",
        130,
        238,
        220,
        W3V03_ACTION_NFC_CANCEL_REQUEST,
        false,
        nullptr,
        8
    );
}

static void draw_health(){
    clear_content();
    lbl(content,"Reglages",LV_ALIGN_TOP_LEFT,12,4,&lv_font_montserrat_30);
    make_chip(content,health_bridge_online?"Bridge OK":"Bridge OFF",316,7,152,
              health_bridge_online?0:2);
    // P7: deux rangees de reglages visibles sur le 480x320, sans scrolling.
    lv_obj_t*stat=card(content,12,48,456,65,true);
    lbl(stat,"Station Wylyn3D",LV_ALIGN_TOP_LEFT,10,2,&lv_font_montserrat_14);
    lbl(stat,health_bridge_online?"Connexion serveur operationnelle":"Connexion serveur indisponible",
        LV_ALIGN_TOP_LEFT,10,31);

    lv_obj_t*settings=card(content,12,117,456,114,true);
    lbl(settings,"Ecran et notifications",LV_ALIGN_TOP_LEFT,9,1,&lv_font_montserrat_14);
    char b[48];
    snprintf(b,sizeof(b),"Veille : %s",sleep_enabled_ui?"ON":"OFF");
    make_button(settings,b,6,25,128,W3V03_ACTION_SLEEP_TOGGLE,false,nullptr,2);
    snprintf(b,sizeof(b),"Duree : %d min",sleep_minutes_ui);
    make_button(settings,b,142,25,140,W3V03_ACTION_SLEEP_DURATION,false,nullptr,2);
    snprintf(b,sizeof(b),health_audio_volume?"Bip general : %d %%":"Bip general : MUET",health_audio_volume);
    make_button(settings,b,290,25,156,W3V03_ACTION_AUDIO_VOLUME,false,nullptr,2);
    snprintf(b,sizeof(b),health_weigh_beep_volume?"Fin de pesee : %d %%":"Fin de pesee : MUET",
        health_weigh_beep_volume);
    make_button(settings,b,6,63,220,W3V03_ACTION_WEIGH_BEEP_VOLUME,false,nullptr,2);
    lbl(settings,"0/10/20/25 % - appui : test",LV_ALIGN_TOP_LEFT,237,73,
        &lv_font_montserrat_14);

    make_button(content,"Retour",12,237,98,W3V03_ACTION_BACK_HOME,false,nullptr,2);
    make_button(content,"Wi-Fi",118,237,100,W3V03_ACTION_WIFI_OPEN,false,nullptr,2);
    make_button(content,"Bridge",226,237,100,W3V03_ACTION_BRIDGE_OPEN,false,nullptr,2);
    make_button(content,"Outils / diag.",334,237,134,W3V03_ACTION_SHOW_TOOLS,true,nullptr,2);
}

static void draw_advanced(){
    clear_content();
    lbl(content,"Outils / diagnostics",LV_ALIGN_TOP_LEFT,12,4,&lv_font_montserrat_30);
    lv_obj_t*stat=card(content,12,50,456,96,true);
    char b[110];
    snprintf(b,sizeof(b),"Bridge : %s   Protocole : V%d",
             health_bridge_online?"OK":"OFF",health_protocol_version);
    lbl(stat,b,LV_ALIGN_TOP_LEFT,10,4);
    snprintf(b,sizeof(b),"NFC cache : %d / rev %d   Appareils : %d",
             health_uid_cache_entries,health_uid_cache_revision,health_registered_devices);
    lbl(stat,b,LV_ALIGN_TOP_LEFT,10,33);
    snprintf(b,sizeof(b),"Sync : %d   Bambuddy : %s",
             health_pending_weight_states,health_bambuddy_writes_enabled?"ecriture":"lecture seule");
    lbl(stat,b,LV_ALIGN_TOP_LEFT,10,48);
    advanced_u177_label=lbl(stat,"U177 : attente de mesure",LV_ALIGN_TOP_LEFT,10,68);

    // Actions rares regroupees : rien n'est supprime du firmware.
    make_button(content,"Calibrer",12,154,142,W3V03_ACTION_CAL_OPEN,false,nullptr,3);
    make_button(content,"Recup. zero",164,154,142,W3V03_ACTION_ZERO_OPEN,false,nullptr,3);
    make_button(content,"Attribuer NFC",316,154,152,W3V03_ACTION_SHOW_EXISTING_SPOOLS,false,nullptr,3);
    make_button(content,"Effacer tags NFC",12,194,221,W3V03_ACTION_SHOW_NFC_MAINTENANCE,false,nullptr,3);
    make_button(content,"Sync NFC",245,194,223,W3V03_ACTION_SHOW_NFC_SYNC,false,nullptr,3);
    make_button(content,"Retour",12,232,456,W3V03_ACTION_TOOLS_BACK,true,nullptr,3);
}

static int nfc_sync_max_page(){
    return nfc_sync_item_count > 0 ? (nfc_sync_item_count - 1) / NFC_SYNC_PAGE_SIZE : 0;
}

static void nfc_sync_prev_cb(lv_event_t*){
    if(nfc_sync_page>0){--nfc_sync_page;render();}
}
static void nfc_sync_next_cb(lv_event_t*){
    if(nfc_sync_page<nfc_sync_max_page()){++nfc_sync_page;render();}
}

static void draw_nfc_sync(){
    // FIX-H: keep this screen visible when there are no dirty NFC jobs.
    // Navigating back to HOME made the feature look broken, and made the
    // existing 'TOUT EST A JOUR' branch unreachable.
    clear_content();
    lbl(content,"NFC a synchroniser",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);

    char count[40];
    snprintf(count,sizeof(count),"%d en attente",nfc_sync_item_count);
    nfc_sync_count_chip=make_chip(content,count,350,7,120,nfc_sync_item_count>0?1:0,&nfc_sync_count_label);

    if(nfc_sync_selected){
        char title[140];
        if(nfc_sync_selected_label[0]=='#')
            snprintf(title,sizeof(title),"%s",nfc_sync_selected_label);
        else
            snprintf(title,sizeof(title),"#%d  %s",nfc_sync_selected_spool,nfc_sync_selected_label);
        lv_obj_t*t=lbl(content,title,LV_ALIGN_TOP_LEFT,12,52,&lv_font_montserrat_14);
        lv_obj_set_width(t,448);lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_DOTS);
        char weight[64];snprintf(weight,sizeof(weight),"Poids Bambuddy : %d g restants",nfc_sync_selected_remaining);
        lbl(content,weight,LV_ALIGN_TOP_LEFT,12,78);

        lv_obj_t*l=card(content,12,106,216,82,true);
        lv_obj_t*r=card(content,240,106,228,82,true);
        lbl(l,"GAUCHE",LV_ALIGN_TOP_LEFT,4,0);
        make_chip(l,nfc_sync_left_state>=2?"Verifie":nfc_sync_left_state==1?"Detecte":"En attente",4,32,196,nfc_sync_left_state>=2?0:nfc_sync_left_state==1?3:1);
        lbl(r,"DROIT",LV_ALIGN_TOP_LEFT,4,0);
        make_chip(r,nfc_sync_right_state>=2?"Verifie":nfc_sync_right_state==1?"Detecte":"En attente",4,32,204,nfc_sync_right_state>=2?0:nfc_sync_right_state==1?3:1);

        lv_obj_t*m=lbl(content,nfc_sync_message,LV_ALIGN_TOP_LEFT,12,196);
        lv_obj_set_width(m,456);lv_label_set_long_mode(m,LV_LABEL_LONG_MODE_WRAP);
        make_button(content,"Retour liste",12,238,142,W3V03_ACTION_SHOW_NFC_SYNC,false,nullptr,8);
        make_button(content,"Accueil",326,238,142,W3V03_ACTION_BACK_HOME,false,nullptr,8);
        return;
    }

    if(nfc_sync_item_count<=0){
        make_chip(content,nfc_sync_list_fresh?"TOUT EST A JOUR":"LISTE INDISPONIBLE",
            122,92,236,nfc_sync_list_fresh?0:2);
        lv_obj_t*m=lbl(content,
            nfc_sync_list_fresh
                ? "Aucune synchronisation NFC en attente."
                : "Etat non verifie : requete Bridge indisponible. Revenez aux outils puis reessayez.",
            LV_ALIGN_TOP_LEFT,32,140);
        lv_obj_set_width(m,420);lv_label_set_long_mode(m,LV_LABEL_LONG_MODE_WRAP);
        make_button(content,"Retour",12,238,142,W3V03_ACTION_BACK_HOME,false,nullptr,8);
        return;
    }

    const int maxp=nfc_sync_max_page();
    if(nfc_sync_page>maxp)nfc_sync_page=maxp;
    const int first=nfc_sync_page*NFC_SYNC_PAGE_SIZE;
    const int last=min(first+NFC_SYNC_PAGE_SIZE,nfc_sync_item_count);
    for(int i=first;i<last;++i){
        make_button(content,nfc_sync_labels[i],12,48+(i-first)*42,456,W3V03_ACTION_NFC_SYNC_CHOICE_BASE+i,false,nullptr,0);
    }
    char page[40];snprintf(page,sizeof(page),"Page %d/%d",nfc_sync_page+1,maxp+1);
    lbl(content,page,LV_ALIGN_TOP_LEFT,194,222);
    nfc_sync_prev_button=make_button(content,"Precedent",12,238,116,W3V03_ACTION_NONE,false,nullptr,6);
    lv_obj_add_event_cb(nfc_sync_prev_button,nfc_sync_prev_cb,LV_EVENT_CLICKED,nullptr);
    nfc_sync_next_button=make_button(content,"Suivant",136,238,116,W3V03_ACTION_NONE,false,nullptr,6);
    lv_obj_add_event_cb(nfc_sync_next_button,nfc_sync_next_cb,LV_EVENT_CLICKED,nullptr);
    make_button(content,"Accueil",326,238,142,W3V03_ACTION_BACK_HOME,false,nullptr,8);
    if(nfc_sync_page==0)lv_obj_add_state(nfc_sync_prev_button,LV_STATE_DISABLED);
    if(nfc_sync_page==maxp)lv_obj_add_state(nfc_sync_next_button,LV_STATE_DISABLED);
}

static void draw_offline_saved(){
    clear_content();
    lbl(content,"Pesee hors ligne",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);
    static constexpr int OFFLINE_QUEUE_CAPACITY_UI=8;
    const int used=min(OFFLINE_QUEUE_CAPACITY_UI,offline_saved_pending+offline_saved_review);
    const bool review=offline_saved_review>0;
    const bool full=!offline_saved_synced&&used>=OFFLINE_QUEUE_CAPACITY_UI;
    const bool near_full=!offline_saved_synced&&!full&&used>=OFFLINE_QUEUE_CAPACITY_UI-1;
    const char*state=offline_saved_synced?"BAMBUDDY OK":full?"MEMOIRE PLEINE":review?"A REPESER":near_full?"7 / 8":"MEMORISEE";
    const int state_style=offline_saved_synced?0:full?2:review?2:1;
    make_chip(content,state,342,7,128,state_style);

    char b[240];
    snprintf(b,sizeof(b),"Poids : %d g",offline_saved_gross);
    lbl(content,b,LV_ALIGN_TOP_LEFT,18,60,&lv_font_montserrat_30);
    make_chip(content,"NFC gauche : lu",18,104,210,0);
    make_chip(content,"NFC droite : lu",246,104,216,0);

    if(offline_saved_synced){
        snprintf(b,sizeof(b),"Bambuddy est a jour. NFC a synchroniser : %d.",offline_saved_dirty);
    }else if(full){
        snprintf(b,sizeof(b),"Memoire hors ligne pleine - %d / %d.\nPlus aucune pesee hors ligne ne peut etre gardee.\nReconnectez le Bridge et repesez chaque bobine.",used,OFFLINE_QUEUE_CAPACITY_UI);
    }else if(review){
        snprintf(b,sizeof(b),"Pesees hors ligne : %d / %d. %d a repeser. Replacer les deux tags + la bobine quand le Bridge est revenu.",used,OFFLINE_QUEUE_CAPACITY_UI,offline_saved_review);
    }else if(near_full){
        snprintf(b,sizeof(b),"Pesees hors ligne : %d / %d. 1 emplacement disponible. Repesez apres reconnexion.",used,OFFLINE_QUEUE_CAPACITY_UI);
    }else{
        const int free_slots=max(0,OFFLINE_QUEUE_CAPACITY_UI-used);
        snprintf(b,sizeof(b),"Pesees hors ligne : %d / %d. %d place(s) disponible(s). Au retour du Bridge, repesez la bobine avec ses deux tags.",used,OFFLINE_QUEUE_CAPACITY_UI,free_slots);
    }
    lv_obj_t*m=lbl(content,b,LV_ALIGN_TOP_LEFT,18,154);
    lv_obj_set_width(m,444);lv_label_set_long_mode(m,LV_LABEL_LONG_MODE_WRAP);

    if(offline_saved_synced&&offline_saved_dirty>0)
        make_button(content,"Voir NFC a synchroniser",18,226,250,W3V03_ACTION_SHOW_NFC_SYNC,true,nullptr,8);
    make_button(content,"Accueil",offline_saved_synced&&offline_saved_dirty>0?326:18,226,offline_saved_synced&&offline_saved_dirty>0?136:142,W3V03_ACTION_BACK_HOME,false,nullptr,8);
}

static void draw_done(){
    clear_content();
    if(done_external_read_only){
        lbl(content,"Bobine ajoutee",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);
        make_chip(content,"BAMBUDDY OK",10,48,128,0);
        make_chip(content,"NFC READ-ONLY",146,48,148,3);
        char chip[84];snprintf(chip,sizeof(chip),"%s",done_external_protocol[0]?done_external_protocol:"TAG EXTERNE");make_chip(content,chip,302,48,166,1);
        char b[240];snprintf(b,sizeof(b),"%s %s %s\nPoids brut : %d g\nLe tag d'origine n'a pas ete modifie.",product_brand,product_material,product_color,product_gross_weight_g);lbl(content,b,LV_ALIGN_TOP_LEFT,12,96);
        lbl(content,"La bobine est maintenant reconnue par la Station.",LV_ALIGN_TOP_LEFT,12,174);
        make_button(content,"Destination",10,226,220,W3V03_ACTION_DEST_OPEN,true);
    make_button(content,"Nouvelle bobine",242,226,226,W3V03_ACTION_NEW_SPOOL,false);
        return;
    }
    lbl(content,"4/4  Termine",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);make_chip(content,"GAUCHE OK",10,48,105,0);make_chip(content,"DROIT OK",122,48,105,0);make_chip(content,"ECRITURE OK",234,48,115,0);char b[220];snprintf(b,sizeof(b),"%s %s %s\nPoids brut : %d g\nLes deux tags ont ete ecrits et verifies.",product_brand,product_material,product_color,product_gross_weight_g);lbl(content,b,LV_ALIGN_TOP_LEFT,12,96);lbl(content,"Bobine creee dans Bambuddy.",LV_ALIGN_TOP_LEFT,12,166);make_button(content,"Destination",10,226,220,W3V03_ACTION_DEST_OPEN,true);make_button(content,"Nouvelle bobine",242,226,226,W3V03_ACTION_NEW_SPOOL,false);
}

static void draw_wifi_setup();

static void wifi_ui_back_to_list_cb(lv_event_t*) {
    wifi_ui_password_view = false;
    wifi_ui_password_visible = false;
    wifi_ui_selected_ssid[0] = '\0';
    wifi_ui_status[0] = '\0';
    draw_wifi_setup();
}

static void wifi_ui_draw_custom_keyboard();

static void wifi_ui_password_focus_cb(lv_event_t*) {
    if (!wifi_ui_keyboard)
        return;

    lv_obj_clear_flag(
        wifi_ui_keyboard,
        LV_OBJ_FLAG_HIDDEN
    );

    lv_obj_move_foreground(
        wifi_ui_keyboard
    );

    W3_LOG.println(
        "[W3 HMI] Clavier Wi-Fi custom affiche"
    );
}

static void wifi_ui_toggle_password_cb(lv_event_t*) {
    if (!wifi_ui_password_ta)
        return;

    wifi_ui_password_visible =
        !wifi_ui_password_visible;

    lv_textarea_set_password_mode(
        wifi_ui_password_ta,
        !wifi_ui_password_visible
    );
}

static void wifi_ui_key_char_cb(lv_event_t* e) {
    if (!ui_keyboard_target_ta)
        return;

    const char* value =
        (const char*)lv_event_get_user_data(e);

    if (!value || !value[0])
        return;

    lv_textarea_add_text(
        ui_keyboard_target_ta,
        value
    );
}

static void wifi_ui_key_backspace_cb(lv_event_t*) {
    if (!ui_keyboard_target_ta)
        return;

    lv_textarea_delete_char(
        ui_keyboard_target_ta
    );
}

static void wifi_ui_key_mode_cb(lv_event_t*) {
    wifi_ui_keyboard_mode++;

    if (wifi_ui_keyboard_mode > 2)
        wifi_ui_keyboard_mode = 0;

    wifi_ui_draw_custom_keyboard();
}

static lv_obj_t* wifi_ui_make_key(
    const char* label,
    int x,
    int y,
    int w,
    lv_event_cb_t callback,
    void* user_data = nullptr
) {
    lv_obj_t* b = make_button(
        wifi_ui_keyboard,
        label,
        x,
        y,
        w,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        2
    );

    lv_obj_set_size(
        b,
        w,
        31
    );

    lv_obj_add_event_cb(
        b,
        callback,
        LV_EVENT_CLICKED,
        user_data
    );

    return b;
}

static void wifi_ui_draw_custom_keyboard() {
    if (!wifi_ui_keyboard)
        return;

    lv_obj_clean(
        wifi_ui_keyboard
    );

    static const char* lower_row1[10] = {
        "1","2","3","4","5","6","7","8","9","0"
    };

    static const char* lower_row2[10] = {
        "a","z","e","r","t","y","u","i","o","p"
    };

    static const char* lower_row3[10] = {
        "q","s","d","f","g","h","j","k","l","m"
    };

    static const char* lower_row4[6] = {
        "w","x","c","v","b","n"
    };

    static const char* upper_row2[10] = {
        "A","Z","E","R","T","Y","U","I","O","P"
    };

    static const char* upper_row3[10] = {
        "Q","S","D","F","G","H","J","K","L","M"
    };

    static const char* upper_row4[6] = {
        "W","X","C","V","B","N"
    };

    static const char* symbol_row2[10] = {
        "!","@","#","$","%","^","&","*","(",")"
    };

    static const char* symbol_row3[9] = {
        "-","_","+","=","[","]","{","}","?"
    };

    static const char* symbol_row4[7] = {
        ".",
        ",",
        ":",
        ";",
        "'",
        "/",
        "\\"
    };

    const int key_w = 45;
    const int gap = 3;

    // Ligne 1 : chiffres, toujours identiques.
    for (int i=0;i<10;++i) {
        wifi_ui_make_key(
            lower_row1[i],
            3 + i*(key_w+gap),
            2,
            key_w,
            wifi_ui_key_char_cb,
            (void*)lower_row1[i]
        );
    }

    // Ligne 2.
    const char** row2 =
        wifi_ui_keyboard_mode == 0
            ? lower_row2
            : (
                wifi_ui_keyboard_mode == 1
                    ? upper_row2
                    : symbol_row2
            );

    for (int i=0;i<10;++i) {
        wifi_ui_make_key(
            row2[i],
            3 + i*(key_w+gap),
            35,
            key_w,
            wifi_ui_key_char_cb,
            (void*)row2[i]
        );
    }

    // Ligne 3 : 9 touches + retour arrière.
    const char** row3 =
        wifi_ui_keyboard_mode == 0
            ? lower_row3
            : (
                wifi_ui_keyboard_mode == 1
                    ? upper_row3
                    : symbol_row3
            );

    if (wifi_ui_keyboard_mode == 2) {
        for (int i=0;i<9;++i) {
            wifi_ui_make_key(
                row3[i],
                3 + i*(key_w+gap),
                68,
                key_w,
                wifi_ui_key_char_cb,
                (void*)row3[i]
            );
        }

        wifi_ui_make_key(
            "<-",
            435,
            68,
            42,
            wifi_ui_key_backspace_cb
        );
    }
    else {
        for (int i=0;i<10;++i) {
            wifi_ui_make_key(
                row3[i],
                3 + i*47,
                68,
                42,
                wifi_ui_key_char_cb,
                (void*)row3[i]
            );
        }
    }

    // Ligne 4 :
    // [abc/ABC/#+=] + 7 lettres/symboles + "-" + "."
    const char** row4 =
        wifi_ui_keyboard_mode == 0
            ? lower_row4
            : (
                wifi_ui_keyboard_mode == 1
                    ? upper_row4
                    : symbol_row4
            );

    const char* mode_label =
        wifi_ui_keyboard_mode == 0
            ? "abc"
            : (
                wifi_ui_keyboard_mode == 1
                    ? "ABC"
                    : "#+="
            );

    wifi_ui_make_key(
        mode_label,
        3,
        101,
        58,
        wifi_ui_key_mode_cb
    );

    if (wifi_ui_keyboard_mode == 2) {
        for (int i=0;i<7;++i) {
            wifi_ui_make_key(
                row4[i],
                64 + i*46,
                101,
                43,
                wifi_ui_key_char_cb,
                (void*)row4[i]
            );
        }
    }
    else {
        for (int i=0;i<6;++i) {
            wifi_ui_make_key(
                row4[i],
                64 + i*46,
                101,
                43,
                wifi_ui_key_char_cb,
                (void*)row4[i]
            );
        }

        static const char minus_key[] = "-";
        static const char dot_key[]   = ".";

        wifi_ui_make_key(
            minus_key,
            342,
            101,
            42,
            wifi_ui_key_char_cb,
            (void*)minus_key
        );

        wifi_ui_make_key(
            dot_key,
            389,
            101,
            42,
            wifi_ui_key_char_cb,
            (void*)dot_key
        );

        wifi_ui_make_key(
            "<-",
            435,
            101,
            42,
            wifi_ui_key_backspace_cb
        );
    }

    lv_obj_move_foreground(
        wifi_ui_keyboard
    );
}
static int wifi_ui_max_page() {
    return wifi_ui_count > 0
        ? (wifi_ui_count - 1) / WIFI_UI_PAGE_SIZE
        : 0;
}

static void wifi_ui_prev_cb(lv_event_t*) {
    if (wifi_ui_page > 0) {
        --wifi_ui_page;
        draw_wifi_setup();
    }
}

static void wifi_ui_next_cb(lv_event_t*) {
    if (wifi_ui_page < wifi_ui_max_page()) {
        ++wifi_ui_page;
        draw_wifi_setup();
    }
}

static void draw_wifi_setup(){
    clear_content();

    wifi_ui_password_ta = nullptr;
    wifi_ui_keyboard = nullptr;
    wifi_ui_status_label = nullptr;

    lbl(
        content,
        "Configuration Wi-Fi",
        LV_ALIGN_TOP_LEFT,
        12,
        6,
        &lv_font_montserrat_30
    );

    if (wifi_ui_password_view) {
        char selected[96];

        snprintf(
            selected,
            sizeof(selected),
            "Reseau : %s",
            wifi_ui_selected_ssid
        );

        lv_obj_t* s = lbl(
            content,
            selected,
            LV_ALIGN_TOP_LEFT,
            12,
            40
        );

        lv_obj_set_width(s,456);
        lv_label_set_long_mode(
            s,
            LV_LABEL_LONG_MODE_DOTS
        );

        if (!wifi_ui_selected_open) {
            wifi_ui_password_ta =
                lv_textarea_create(content);

            lv_obj_set_pos(
                wifi_ui_password_ta,
                12,
                62
            );

            lv_obj_set_size(
                wifi_ui_password_ta,
                456,
                38
            );

            lv_textarea_set_one_line(
                wifi_ui_password_ta,
                true
            );

            lv_textarea_set_max_length(
                wifi_ui_password_ta,
                63
            );

            lv_textarea_set_password_mode(
                wifi_ui_password_ta,
                true
            );

            lv_textarea_set_placeholder_text(
                wifi_ui_password_ta,
                "Mot de passe Wi-Fi"
            );

            lv_obj_t* show = make_button(
                content,
                "Afficher",
                12,
                104,
                104,
                W3V03_ACTION_NONE,
                false,
                nullptr,
                2
            );

            lv_obj_add_event_cb(
                show,
                wifi_ui_toggle_password_cb,
                LV_EVENT_CLICKED,
                nullptr
            );

            make_button(
                content,
                "Connexion",
                124,
                104,
                160,
                W3V03_ACTION_WIFI_CONNECT,
                true,
                nullptr,
                3
            );

            lv_obj_t* back = make_button(
                content,
                "Retour liste",
                292,
                104,
                176,
                W3V03_ACTION_NONE,
                false,
                nullptr,
                3
            );

            lv_obj_add_event_cb(
                back,
                wifi_ui_back_to_list_cb,
                LV_EVENT_CLICKED,
                nullptr
            );

            wifi_ui_status_label = lbl(
                content,
                wifi_ui_status,
                LV_ALIGN_TOP_LEFT,
                12,
                143
            );

            lv_obj_set_width(
                wifi_ui_status_label,
                456
            );

            lv_label_set_long_mode(
                wifi_ui_status_label,
                LV_LABEL_LONG_MODE_DOTS
            );

            // IMPORTANT :
            // le clavier est place directement sur l'ecran 480x320.
            // Il ne peut donc plus etre clippe par content.
            // Clavier Wi-Fi custom.
            // On utilise uniquement les widgets qui sont deja valides
            // sur l'ecran Waveshare/LVGL de la Station.
            ui_keyboard_target_ta =
                wifi_ui_password_ta;

            wifi_ui_keyboard =
                lv_obj_create(scr);

            lv_obj_set_pos(
                wifi_ui_keyboard,
                0,
                184
            );

            lv_obj_set_size(
                wifi_ui_keyboard,
                480,
                136
            );

            lv_obj_set_style_pad_all(
                wifi_ui_keyboard,
                0,
                0
            );

            lv_obj_set_style_border_width(
                wifi_ui_keyboard,
                0,
                0
            );

            lv_obj_set_style_bg_opa(
                wifi_ui_keyboard,
                LV_OPA_COVER,
                0
            );

            lv_obj_set_style_bg_color(
                wifi_ui_keyboard,
                C(0x111827),
                0
            );

            lv_obj_clear_flag(
                wifi_ui_keyboard,
                LV_OBJ_FLAG_SCROLLABLE
            );

            wifi_ui_keyboard_mode = 0;

            wifi_ui_draw_custom_keyboard();

            lv_obj_add_event_cb(
                wifi_ui_password_ta,
                wifi_ui_password_focus_cb,
                LV_EVENT_FOCUSED,
                nullptr
            );

            lv_obj_add_event_cb(
                wifi_ui_password_ta,
                wifi_ui_password_focus_cb,
                LV_EVENT_CLICKED,
                nullptr
            );
        }
        else {
            lbl(
                content,
                "Reseau ouvert : aucun mot de passe.",
                LV_ALIGN_TOP_LEFT,
                12,
                78
            );

            make_button(
                content,
                "Connexion",
                12,
                120,
                220,
                W3V03_ACTION_WIFI_CONNECT,
                true,
                nullptr,
                6
            );

            lv_obj_t* back = make_button(
                content,
                "Retour liste",
                248,
                120,
                220,
                W3V03_ACTION_NONE,
                false,
                nullptr,
                6
            );

            lv_obj_add_event_cb(
                back,
                wifi_ui_back_to_list_cb,
                LV_EVENT_CLICKED,
                nullptr
            );

            wifi_ui_status_label = lbl(
                content,
                wifi_ui_status,
                LV_ALIGN_TOP_LEFT,
                12,
                170
            );
        }

        return;
    }

    if (wifi_ui_scanning) {
        lbl(
            content,
            "Recherche des reseaux...",
            LV_ALIGN_TOP_LEFT,
            12,
            42
        );
    }
    else {
        lbl(
            content,
            wifi_ui_count > 0
                ? "Touchez votre reseau."
                : "Aucun reseau trouve.",
            LV_ALIGN_TOP_LEFT,
            12,
            42
        );
    }

    const int first = wifi_ui_page * WIFI_UI_PAGE_SIZE;
    const int last = min(
        first + WIFI_UI_PAGE_SIZE,
        wifi_ui_count
    );

    for (int i = first; i < last; ++i) {
        make_button(
            content,
            wifi_ui_labels[i],
            12,
            68 + (i-first)*40,
            456,
            W3V03_ACTION_WIFI_NETWORK_BASE + i,
            false,
            nullptr,
            2
        );
    }

    const int max_page = wifi_ui_max_page();

    lv_obj_t* prev = make_button(
        content,
        "<",
        12,
        234,
        54,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        2
    );

    lv_obj_add_event_cb(
        prev,
        wifi_ui_prev_cb,
        LV_EVENT_CLICKED,
        nullptr
    );

    lv_obj_t* next = make_button(
        content,
        ">",
        72,
        234,
        54,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        2
    );

    lv_obj_add_event_cb(
        next,
        wifi_ui_next_cb,
        LV_EVENT_CLICKED,
        nullptr
    );

    if (wifi_ui_page == 0)
        lv_obj_add_state(prev,LV_STATE_DISABLED);

    if (wifi_ui_page >= max_page)
        lv_obj_add_state(next,LV_STATE_DISABLED);

    make_button(
        content,
        "Scanner",
        136,
        234,
        100,
        W3V03_ACTION_WIFI_RESCAN,
        false,
        nullptr,
        3
    );

    make_button(
        content,
        "Oublier",
        242,
        234,
        112,
        W3V03_ACTION_WIFI_FORGET,
        false,
        nullptr,
        3
    );

    make_button(
        content,
        "Retour",
        360,
        234,
        108,
        W3V03_ACTION_WIFI_CLOSE,
        true,
        nullptr,
        4
    );
}

static void bridge_ui_draw_keyboard();

static lv_obj_t* bridge_ui_make_key(
    const char* label,
    int x,
    int y,
    int w,
    int h,
    lv_event_cb_t callback,
    void* user_data = nullptr
) {
    lv_obj_t* b = make_button(
        wifi_ui_keyboard,
        label,
        x,
        y,
        w,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        2
    );

    lv_obj_set_size(
        b,
        w,
        h
    );

    lv_obj_add_event_cb(
        b,
        callback,
        LV_EVENT_CLICKED,
        user_data
    );

    return b;
}

static void bridge_ui_keyboard_toggle_cb(
    lv_event_t*
) {
    bridge_ui_keyboard_alpha =
        !bridge_ui_keyboard_alpha;

    bridge_ui_draw_keyboard();
}

static void bridge_ui_keyboard_clear_cb(
    lv_event_t*
) {
    if (!ui_keyboard_target_ta)
        return;

    lv_textarea_set_text(
        ui_keyboard_target_ta,
        ""
    );
}

// P20: choix explicite du protocole avant TESTER/ENREGISTRER.
// La conversion ne sauvegarde jamais directement en NVS.
static void bridge_ui_keyboard_scheme(const char* scheme) {
    if (!ui_keyboard_target_ta)
        return;

    String value = lv_textarea_get_text(ui_keyboard_target_ta);
    value.trim();
    if (value.startsWith("https://")) {
        value.remove(0, 8);
    } else if (value.startsWith("http://")) {
        value.remove(0, 7);
    }
    // Supprime uniquement les slashs parasites au debut de l'hote.
    while (value.startsWith("/"))
        value.remove(0, 1);

    value = String(scheme) + value;
    lv_textarea_set_text(ui_keyboard_target_ta, value.c_str());
    lv_textarea_set_cursor_pos(ui_keyboard_target_ta, LV_TEXTAREA_CURSOR_LAST);
}
static void bridge_ui_keyboard_https_cb(lv_event_t*) {
    bridge_ui_keyboard_scheme("https://");
}
static void bridge_ui_keyboard_http_cb(lv_event_t*) {
    bridge_ui_keyboard_scheme("http://");
}

static void bridge_ui_draw_keyboard() {
    if (!wifi_ui_keyboard)
        return;

    lv_obj_clean(
        wifi_ui_keyboard
    );

    // --------------------------------------------------------
    // Mode IP / port :
    //
    //  1  2  3  4  5
    //  6  7  8  9  0
    //  .  : abc Vider <-
    // --------------------------------------------------------

    if (!bridge_ui_keyboard_alpha) {
        static const char* row1[5] = {
            "1","2","3","4","5"
        };

        static const char* row2[5] = {
            "6","7","8","9","0"
        };

        const int key_w = 90;
        const int gap = 6;

        for (int i=0; i<5; ++i) {
            bridge_ui_make_key(
                row1[i],
                3 + i*(key_w+gap),
                4,
                key_w,
                40,
                wifi_ui_key_char_cb,
                (void*)row1[i]
            );

            bridge_ui_make_key(
                row2[i],
                3 + i*(key_w+gap),
                48,
                key_w,
                40,
                wifi_ui_key_char_cb,
                (void*)row2[i]
            );
        }

        // P20 : les prefixes generent deja leurs slashs. Choix HTTP/HTTPS.
        static const char dot_key[] = ".";
        static const char colon_key[] = ":";
        bridge_ui_make_key(
            dot_key, 4, 92, 50, 40,
            wifi_ui_key_char_cb, (void*)dot_key
        );
        bridge_ui_make_key(
            colon_key, 58, 92, 50, 40,
            wifi_ui_key_char_cb, (void*)colon_key
        );
        bridge_ui_make_key(
            "HTTP", 112, 92, 69, 40,
            bridge_ui_keyboard_http_cb
        );
        bridge_ui_make_key(
            "HTTPS", 185, 92, 81, 40,
            bridge_ui_keyboard_https_cb
        );
        bridge_ui_make_key(
            "abc", 270, 92, 52, 40,
            bridge_ui_keyboard_toggle_cb
        );
        bridge_ui_make_key(
            "Vider", 326, 92, 84, 40,
            bridge_ui_keyboard_clear_cb
        );
        bridge_ui_make_key(
            "<-", 414, 92, 62, 40,
            wifi_ui_key_backspace_cb
        );
    }

    // --------------------------------------------------------
    // Mode alphabet :
    // AZERTY simplifie pour hostname / mDNS.
    // La touche 123 revient directement au pavé IP.
    // --------------------------------------------------------

    else {
        static const char* row1[10] = {
            "1","2","3","4","5",
            "6","7","8","9","0"
        };

        static const char* row2[10] = {
            "a","z","e","r","t",
            "y","u","i","o","p"
        };

        static const char* row3[10] = {
            "q","s","d","f","g",
            "h","j","k","l","m"
        };

        static const char* row4[6] = {
            "w","x","c","v","b","n"
        };

        for (int i=0; i<10; ++i) {
            bridge_ui_make_key(
                row1[i],
                3 + i*47,
                2,
                42,
                31,
                wifi_ui_key_char_cb,
                (void*)row1[i]
            );

            bridge_ui_make_key(
                row2[i],
                3 + i*47,
                35,
                42,
                31,
                wifi_ui_key_char_cb,
                (void*)row2[i]
            );

            bridge_ui_make_key(
                row3[i],
                3 + i*47,
                68,
                42,
                31,
                wifi_ui_key_char_cb,
                (void*)row3[i]
            );
        }

        bridge_ui_make_key(
            "123",
            3,
            101,
            58,
            31,
            bridge_ui_keyboard_toggle_cb
        );

        for (int i=0; i<6; ++i) {
            bridge_ui_make_key(
                row4[i],
                64 + i*46,
                101,
                43,
                31,
                wifi_ui_key_char_cb,
                (void*)row4[i]
            );
        }

        static const char minus_key[] = "-";

        bridge_ui_make_key(
            minus_key,
            342,
            101,
            42,
            31,
            wifi_ui_key_char_cb,
            (void*)minus_key
        );

        bridge_ui_make_key(
            "<-",
            389,
            101,
            88,
            31,
            wifi_ui_key_backspace_cb
        );
    }

    lv_obj_move_foreground(
        wifi_ui_keyboard
    );
}
static void draw_bridge_setup(){
    clear_content();

    bridge_ui_address_ta = nullptr;
    bridge_ui_status_label = nullptr;

    lbl(
        content,
        "Configuration Bridge",
        LV_ALIGN_TOP_LEFT,
        12,
        6,
        &lv_font_montserrat_30
    );

    lbl(
        content,
        "Adresse ou nom d'hote + port",
        LV_ALIGN_TOP_LEFT,
        12,
        43
    );

    bridge_ui_address_ta =
        lv_textarea_create(content);

    lv_obj_set_pos(
        bridge_ui_address_ta,
        12,
        65
    );

    lv_obj_set_size(
        bridge_ui_address_ta,
        456,
        38
    );

    lv_textarea_set_one_line(
        bridge_ui_address_ta,
        true
    );

    lv_textarea_set_max_length(
        bridge_ui_address_ta,
        119
    );

    lv_textarea_set_placeholder_text(
        bridge_ui_address_ta,
        "http://IP_DU_SERVEUR:18110"
    );

    lv_textarea_set_text(
        bridge_ui_address_ta,
        bridge_ui_base
    );

    // Les cinq actions doivent rester AU-DESSUS du clavier de saisie.
    // HEADER_H=42; la ligne y=104..140 -> ecran 146..182.
    // Le clavier commence a y=184 sur scr : aucun chevauchement.
    // Largeurs 66+106+74+114+72, ecarts 6 : x=12..468.
    make_button(content,"Tester",       12,104, 66,W3V03_ACTION_BRIDGE_TEST,  false,nullptr,1);
    make_button(content,"Enregistrer",  84,104,106,W3V03_ACTION_BRIDGE_SAVE,  true, nullptr,1);
    make_button(content,"Oublier",     196,104, 74,W3V03_ACTION_BRIDGE_FORGET, true, nullptr,1);
    make_button(content,"Associer",    276,104,114,W3V03_ACTION_PAIR_OPEN,     true, nullptr,1);
    make_button(content,"Retour",      396,104, 72,W3V03_ACTION_BRIDGE_CLOSE,  false,nullptr,1);

    bridge_ui_status_label = lbl(
        content,
        bridge_ui_status,
        LV_ALIGN_TOP_LEFT,
        320,
        46
    );

    lv_obj_set_width(
        bridge_ui_status_label,
        148
    );

    lv_label_set_long_mode(
        bridge_ui_status_label,
        LV_LABEL_LONG_MODE_DOTS
    );

    // Clavier dedie Bridge : pavé IP/port par defaut.
    ui_keyboard_target_ta =
        bridge_ui_address_ta;

    wifi_ui_keyboard =
        lv_obj_create(scr);

    lv_obj_set_pos(
        wifi_ui_keyboard,
        0,
        184
    );

    lv_obj_set_size(
        wifi_ui_keyboard,
        480,
        136
    );

    lv_obj_set_style_pad_all(
        wifi_ui_keyboard,
        0,
        0
    );

    lv_obj_set_style_border_width(
        wifi_ui_keyboard,
        0,
        0
    );

    lv_obj_set_style_bg_opa(
        wifi_ui_keyboard,
        LV_OPA_COVER,
        0
    );

    lv_obj_set_style_bg_color(
        wifi_ui_keyboard,
        C(0x111827),
        0
    );

    lv_obj_clear_flag(
        wifi_ui_keyboard,
        LV_OBJ_FLAG_SCROLLABLE
    );

    bridge_ui_keyboard_alpha = false;
    bridge_ui_draw_keyboard();
}

static void draw_pair_station() {
    clear_content();
    lbl(content,"Associer la station",LV_ALIGN_TOP_LEFT,10,4,&lv_font_montserrat_30);
    make_chip(content,pair_ui_has_token ? "JETON PRESENT" : "NOUVELLE STATION",
              298,7,172,pair_ui_has_token ? 0 : 1);
    lv_obj_t *expl = lbl(content,
      "1. Generer un code ici.  2. Dans le Web HTTPS, Reglages > Stations associees : saisir les 8 chiffres.  3. Patienter.",
      LV_ALIGN_TOP_LEFT,12,45);
    lv_obj_set_width(expl,456);
    lv_label_set_long_mode(expl,LV_LABEL_LONG_MODE_WRAP);
    if (pair_ui_state == 1 && pair_ui_code[0]) {
        lv_obj_t *code_label = lbl(content,pair_ui_code,LV_ALIGN_TOP_LEFT,142,106,&lv_font_montserrat_30);
        lv_obj_set_style_text_color(code_label,C(0x9AF0C1),0);
        make_chip(content,"VALABLE 5 MIN",308,112,146,1);
    } else {
        lbl(content,pair_ui_state == 2 ? "Association terminee" : "Aucun code actif",
            LV_ALIGN_TOP_LEFT,12,112,&lv_font_montserrat_14);
    }
    lv_obj_t *msg = lbl(content,pair_ui_info,LV_ALIGN_TOP_LEFT,12,163);
    lv_obj_set_width(msg,456);
    lv_label_set_long_mode(msg,LV_LABEL_LONG_MODE_WRAP);
    make_button(content,"NOUVEAU CODE",12,226,190,W3V03_ACTION_PAIR_START,true,nullptr,2);
    make_button(content,"VERIFIER",208,226,118,W3V03_ACTION_PAIR_CHECK,false,nullptr,2);
    make_button(content,"RETOUR",334,226,134,W3V03_ACTION_PAIR_CANCEL,false,nullptr,2);
}
static void dest_style_active(lv_obj_t* button) {
    // Ne change que le bouton correspondant a la destination EFFECTIVEMENT
    // enregistree (pas le slot simplement parcouru).
    lv_obj_set_style_bg_color(button,C(0x206C43),0);
    lv_obj_set_style_border_width(button,2,0);
    lv_obj_set_style_border_color(button,C(0x41D887),0);
    lv_obj_set_style_text_color(button,C(0xFFFFFF),0);
}
static void draw_destination() {
    clear_content();
    lbl(content,"Destination bobine",LV_ALIGN_TOP_LEFT,12,4,&lv_font_montserrat_30);
    char heading[70];
    snprintf(heading,sizeof(heading),"Bobine #%d",destination_ui_spool);
    make_chip(content,heading,326,8,140,0);

    lv_obj_t* stock=make_button(content,"STOCK",12,48,144,W3V03_ACTION_DEST_STOCK,true,nullptr,3);
    lv_obj_t* external=make_button(content,"SUPPORT EXT.",166,48,144,W3V03_ACTION_DEST_EXTERNAL,true,nullptr,3);
    make_button(content,"RETOUR",320,48,148,W3V03_ACTION_DEST_BACK,false,nullptr,3);
    if(destination_ui_confirm_state==2 && destination_ui_confirm_mode==1) dest_style_active(stock);
    if(destination_ui_confirm_state==2 && destination_ui_confirm_mode==2) dest_style_active(external);

    lbl(content,"AMS : selection inventaire (sans chargement physique)",LV_ALIGN_TOP_LEFT,14,91);
    if(destination_ui_printer_switchable) {
        char printer_btn[100];
        snprintf(printer_btn,sizeof(printer_btn),"Impr. : %s",destination_ui_printer[0]?destination_ui_printer:"choisir");
        make_button(content,printer_btn,12,115,222,W3V03_ACTION_DEST_PRINTER_NEXT,false,nullptr,3);
    } else {
        // Une seule imprimante: afficher une info, PAS un faux bouton.
        lv_obj_t* p=card(content,12,115,222,36,true);
        char printer_txt[100];
        snprintf(printer_txt,sizeof(printer_txt),"Impr. : %s",destination_ui_printer[0]?destination_ui_printer:"indisponible");
        lv_obj_t* t=lbl(p,printer_txt,LV_ALIGN_CENTER,0,0);
        lv_obj_set_width(t,205);
        lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(t,LV_TEXT_ALIGN_CENTER,0);
    }
    char slot_btn[100];
    if (destination_ui_slot_count>1) {
        snprintf(slot_btn,sizeof(slot_btn),"Choisir : %s",destination_ui_slot[0]?destination_ui_slot:"Slot");
        make_button(content,slot_btn,244,115,224,W3V03_ACTION_DEST_SLOT_NEXT,true,nullptr,3);
    } else {
        lv_obj_t* p=card(content,244,115,224,36,true);
        snprintf(slot_btn,sizeof(slot_btn),"%s",destination_ui_slot_count==1?
            (destination_ui_slot[0]?destination_ui_slot:"1 slot libre"):
            "Aucun slot libre");
        lv_obj_t* t=lbl(p,slot_btn,LV_ALIGN_CENTER,0,0);
        lv_obj_set_width(t,208);
        lv_label_set_long_mode(t,LV_LABEL_LONG_MODE_DOTS);
        lv_obj_set_style_text_align(t,LV_TEXT_ALIGN_CENTER,0);
        if(destination_ui_slot_count==1) lv_obj_set_style_text_color(t,C(0x9AF0C1),0);
    }
    lv_obj_t* apply=make_button(content,"AFFECTER AU SLOT AMS",12,157,456,W3V03_ACTION_DEST_AMS_APPLY,
                                 destination_ui_slot_count>0,nullptr,3);
    if(destination_ui_slot_count==0) {
        lv_obj_add_state(apply,LV_STATE_DISABLED);
    } else if(destination_ui_confirm_state==2 && destination_ui_confirm_mode==3 && destination_ui_ams_choice_matches) {
        dest_style_active(apply);
    }

    // Carte de confirmation visible; le message seul de P23A ne permettait
    // pas de differencier le dernier choix valide du slot survole.
    lv_obj_t* panel=card(content,12,201,456,68,true);
    lv_color_t color=C(0x9CCAFF);
    const char* title="CHOIX DE DESTINATION";
    const char* subtitle=destination_ui_status[0]?destination_ui_status:
                         "Sans choix, retrait = Stock automatique.";
    if(destination_ui_confirm_state==2) {
        title="DESTINATION ENREGISTREE";
        subtitle="Retirez la bobine ET les deux tags NFC.";
        color=C(0x9AF0C1);
        lv_obj_set_style_border_color(panel,C(0x41D887),0);
        lv_obj_set_style_bg_color(panel,C(0x173C2B),0);
    } else if(destination_ui_confirm_state==1) {
        title="CHOIX SAUVE EN MEMOIRE";
        subtitle="Attente Bambuddy ; reprise automatique.";
        color=C(0xFFD66C);
        lv_obj_set_style_border_color(panel,C(0xF0B633),0);
    } else if(destination_ui_confirm_state==3) {
        title="ERREUR : CHOIX NON SAUVE";
        color=C(0xFF9DA8);
        lv_obj_set_style_border_color(panel,C(0xE95F70),0);
    }
    lv_obj_t* state=lbl(panel,title,LV_ALIGN_TOP_LEFT,5,2);
    lv_obj_set_style_text_color(state,color,0);
    lv_obj_t* detail=lbl(panel,(destination_ui_confirm_state==1 || destination_ui_confirm_state==2)
                         ? destination_ui_confirmed : subtitle,LV_ALIGN_TOP_LEFT,5,20);
    lv_obj_set_width(detail,432);
    lv_label_set_long_mode(detail,LV_LABEL_LONG_MODE_DOTS);
    if(destination_ui_confirm_state==1 || destination_ui_confirm_state==2) {
        lv_obj_t* hint=lbl(panel,subtitle,LV_ALIGN_TOP_LEFT,5,39);
        lv_obj_set_style_text_color(hint,color,0);
    }
}

static void render(){
    if(!content)return;

    switch(current_stage){
        case W3V03_STAGE_HOME:draw_home();break;
        case W3V03_STAGE_WEIGHT:draw_weight();break;
        case W3V03_STAGE_PRODUCT:draw_product();break;
        case W3V03_STAGE_ENCODING:draw_encoding();break;
        case W3V03_STAGE_DONE:draw_done();break;
        case W3V03_STAGE_LIVE_SESSION:draw_live_session();break;
        case W3V03_STAGE_HEALTH:draw_health();break;
        case W3V03_STAGE_SCALE:draw_scale();break;
        case W3V03_STAGE_SCALE_CAL:draw_scale_cal();break;
        case W3V03_STAGE_ZERO_RECOVERY:draw_zero_recovery();break;
        case W3V03_STAGE_PAIR_STATION:draw_pair_station();break;
        case W3V03_STAGE_DESTINATION:draw_destination();break;
        case W3V03_STAGE_ADVANCED:draw_advanced();break;
        case W3V03_STAGE_NFC_SYNC:draw_nfc_sync();break;
        case W3V03_STAGE_OFFLINE_SAVED:draw_offline_saved();break;
        case W3V03_STAGE_WIFI_SETUP:draw_wifi_setup();break;
        case W3V03_STAGE_BRIDGE_SETUP:draw_bridge_setup();break;
    }
}

} // namespace

void w3v03_ui_pair_show(int state, const char* code, const char* message, bool has_token) {
    pair_ui_state=state;
    pair_ui_has_token=has_token;
    snprintf(pair_ui_code,sizeof(pair_ui_code),"%s",code?code:"");
    snprintf(pair_ui_info,sizeof(pair_ui_info),"%s",message?message:"");
    if(current_stage==W3V03_STAGE_PAIR_STATION)render();
}

void w3v03_ui_create(){
    // Allocation unique au demarrage, uniquement en PSRAM (pas d'usage DMA).
    // Si la PSRAM est indisponible, les deux listes refusent de s'ouvrir
    // plutot que de corrompre la RAM interne ou de planter.
    if (!product_selector_options) {
        product_selector_options = static_cast<char (*)[PRODUCT_SELECTOR_OPTION_TEXT]>(
            heap_caps_calloc(PRODUCT_SELECTOR_MAX_OPTIONS, PRODUCT_SELECTOR_OPTION_TEXT,
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    if (!existing_spool_labels) {
        existing_spool_labels = static_cast<char (*)[112]>(
            heap_caps_calloc(EXISTING_SPOOL_MAX, 112,
                             MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT));
    }
    W3_LOG.printf("[W3 MEM] UI PSRAM selectors=%s existing=%s internal_free=%u internal_largest=%u\n",
                  product_selector_options ? "OK" : "ERREUR",
                  existing_spool_labels ? "OK" : "ERREUR",
                  (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
                  (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    init_styles();scr=lv_screen_active();lv_obj_clean(scr);lv_obj_add_style(scr,&st_root,0);lv_obj_clear_flag(scr,LV_OBJ_FLAG_SCROLLABLE);draw_header();content=lv_obj_create(scr);lv_obj_set_size(content,UI_W,CONTENT_H);lv_obj_set_pos(content,0,HEADER_H);lv_obj_set_style_bg_opa(content,LV_OPA_TRANSP,0);lv_obj_set_style_border_width(content,0,0);lv_obj_set_style_pad_all(content,0,0);lv_obj_clear_flag(content,LV_OBJ_FLAG_SCROLLABLE);current_stage=W3V03_STAGE_HOME;render();
}


void w3v03_ui_cal_show(int step, const char* reference_text,
                      float measured_g, float old_gap, float proposed_gap,
                      float verified_g, const char* message,
                      bool busy, int collected, int total, int valid,
                      int wait_seconds){
    cal_ui_wait_seconds=wait_seconds;
    cal_ui_busy=busy;
    cal_ui_collected=collected;
    cal_ui_total=total;
    cal_ui_valid=valid;
    cal_step=step;
    snprintf(cal_reference,sizeof(cal_reference),"%s",reference_text?reference_text:"");
    snprintf(cal_message,sizeof(cal_message),"%s",message?message:"");
    cal_measured=measured_g;
    cal_old_gap=old_gap;
    cal_new_gap=proposed_gap;
    cal_verified=verified_g;
    if (current_stage==W3V03_STAGE_SCALE_CAL) render();
}

// Tare U177 : overlay visible pendant les 18+18 acquisitions et la pause.
void w3v03_ui_tare_progress(const char* title, const char* status,
                             bool busy, bool success, int collected, int total) {
    if (!scr) return;
    if (!tare_modal) {
        tare_modal = lv_obj_create(scr);
        lv_obj_set_size(tare_modal, 420, 178);
        lv_obj_align(tare_modal, LV_ALIGN_CENTER, 0, 12);
        lv_obj_set_style_bg_color(tare_modal, lv_color_hex(0x101D30), 0);
        lv_obj_set_style_bg_opa(tare_modal, LV_OPA_COVER, 0);
        lv_obj_set_style_border_color(tare_modal, lv_color_hex(0x38BDF8), 0);
        lv_obj_set_style_border_width(tare_modal, 2, 0);
        lv_obj_set_style_radius(tare_modal, 12, 0);
        lv_obj_set_style_pad_all(tare_modal, 12, 0);
        lv_obj_add_flag(tare_modal, LV_OBJ_FLAG_CLICKABLE);
        lv_obj_clear_flag(tare_modal, LV_OBJ_FLAG_SCROLLABLE);
        tare_title_label = lv_label_create(tare_modal);
        lv_obj_align(tare_title_label, LV_ALIGN_TOP_MID, 0, 0);
        lv_obj_set_style_text_font(tare_title_label, &lv_font_montserrat_14, 0);
        lv_obj_set_style_text_color(tare_title_label, lv_color_hex(0xFFFFFF), 0);
        tare_status_label = lv_label_create(tare_modal);
        lv_obj_set_width(tare_status_label, 380);
        lv_obj_align(tare_status_label, LV_ALIGN_TOP_MID, 0, 44);
        lv_label_set_long_mode(tare_status_label, LV_LABEL_LONG_MODE_WRAP);
        lv_obj_set_style_text_color(tare_status_label, lv_color_hex(0xE2E8F0), 0);
        tare_bar = lv_bar_create(tare_modal);
        lv_obj_set_size(tare_bar, 380, 20);
        lv_obj_align(tare_bar, LV_ALIGN_TOP_MID, 0, 104);
        lv_bar_set_range(tare_bar, 0, 100);
        tare_count_label = lv_label_create(tare_modal);
        lv_obj_align(tare_count_label, LV_ALIGN_TOP_MID, 0, 136);
    }
    lv_label_set_text(tare_title_label, title ? title : "Tare");
    lv_label_set_text(tare_status_label, status ? status : "");
    int pct = 0;
    if (!busy) pct = success ? 100 : 0;
    else if (status && strncmp(status,"1/3",3)==0)
        pct = total > 0 ? 40*collected/total : 0;
    else if (status && strncmp(status,"2/3",3)==0) pct = 50;
    else if (status && strncmp(status,"3/3",3)==0)
        pct = total > 0 ? 55 + 45*collected/total : 55;
    lv_bar_set_value(tare_bar, pct, LV_ANIM_OFF);
    if (busy) lv_label_set_text_fmt(tare_count_label,"Progression : %d %%", pct);
    else lv_label_set_text(tare_count_label, success ? "Zero confirme" : "Tare non appliquee");
    lv_obj_move_foreground(tare_modal);
}

void w3v03_ui_zero_recovery_show(int step, const char* message, int seconds) {
    const char* safe = message ? message : "";
    const bool redraw = zero_ui_step != step ||
        strncmp(zero_ui_message, safe, sizeof(zero_ui_message)-1) != 0;
    zero_ui_step = step;
    zero_ui_seconds = seconds;
    snprintf(zero_ui_message, sizeof(zero_ui_message), "%s", safe);
    if (current_stage != W3V03_STAGE_ZERO_RECOVERY) return;
    if (redraw || !zero_ui_timer_label) {
        render();
    } else if (zero_ui_timer_label) {
        if (seconds >= 0 && step >= 1 && step <= 2)
            lv_label_set_text_fmt(zero_ui_timer_label, "Temps restant : %d s", seconds);
        else lv_label_set_text(zero_ui_timer_label, "");
    }
}

void w3v03_ui_tare_hide() {
    if (tare_modal) lv_obj_del(tare_modal);
    tare_modal=tare_title_label=tare_status_label=tare_bar=tare_count_label=nullptr;
}

void w3v03_ui_set_network(bool wifi_ok,bool bridge_ok){if(!wifi_chip||!bridge_chip)return;chip_apply(wifi_chip,wifi_label,wifi_ok?"Wi-Fi OK":"Wi-Fi OFF",wifi_ok?0:2);chip_apply(bridge_chip,bridge_label,bridge_ok?"Bridge OK":"Bridge OFF",bridge_ok?0:2);}

void w3v03_ui_set_audio_volume(int volume){
    health_audio_volume = max(0,min(volume,100));

    // L'action est traitee hors callback LVGL :
    // on peut donc reconstruire proprement Etat station.
    if(current_stage == W3V03_STAGE_HEALTH)
        render();
}

void w3v03_ui_set_weigh_beep_volume(int volume) {
    health_weigh_beep_volume = max(0, min(volume, 25));
    if (current_stage == W3V03_STAGE_HEALTH) render();
}

void w3v03_ui_wifi_scan_started() {
    wifi_ui_scanning = true;
    wifi_ui_selected_ssid[0] = '\0';

    if (current_stage == W3V03_STAGE_WIFI_SETUP)
        render();
}

void w3v03_ui_wifi_set_networks(
    const char* const* labels,
    int count
) {
    wifi_ui_count = max(
        0,
        min(count,WIFI_UI_MAX_NETWORKS)
    );

    wifi_ui_page = 0;
    wifi_ui_scanning = false;

    for (int i=0;i<wifi_ui_count;++i) {
        snprintf(
            wifi_ui_labels[i],
            WIFI_UI_LABEL_LEN,
            "%s",
            labels && labels[i]
                ? labels[i]
                : "?"
        );
    }

    if (current_stage == W3V03_STAGE_WIFI_SETUP)
        render();
}

void w3v03_ui_wifi_network_selected(
    const char* ssid,
    bool open_network
) {
    snprintf(
        wifi_ui_selected_ssid,
        sizeof(wifi_ui_selected_ssid),
        "%s",
        ssid ? ssid : ""
    );

    wifi_ui_selected_open = open_network;
    wifi_ui_password_view = true;
    wifi_ui_password_visible = false;
    wifi_ui_keyboard_mode = 0;

    snprintf(
        wifi_ui_status,
        sizeof(wifi_ui_status),
        "%s",
        open_network
            ? "Pret a se connecter."
            : "Entrez le mot de passe."
    );

    if (current_stage == W3V03_STAGE_WIFI_SETUP)
        render();
}

bool w3v03_ui_wifi_copy_password(
    char* out,
    size_t out_size
) {
    if (!out || out_size == 0)
        return false;

    out[0] = '\0';

    if (wifi_ui_selected_open)
        return true;

    if (!wifi_ui_password_ta)
        return false;

    snprintf(
        out,
        out_size,
        "%s",
        lv_textarea_get_text(
            wifi_ui_password_ta
        )
    );

    return true;
}

void w3v03_ui_wifi_status(
    const char* message
) {
    snprintf(
        wifi_ui_status,
        sizeof(wifi_ui_status),
        "%s",
        message ? message : ""
    );

    if (
        current_stage ==
            W3V03_STAGE_WIFI_SETUP &&
        wifi_ui_status_label
    ) {
        lv_label_set_text(
            wifi_ui_status_label,
            wifi_ui_status
        );
    }
}
void w3v03_ui_bridge_set_base_url(
    const char* base_url
) {
    // P20: ne plus masquer le schema, sinon un TEST/ENREGISTRER
    // pouvait changer silencieusement HTTPS en HTTP.
    const char* shown = base_url ? base_url : "";

    snprintf(
        bridge_ui_base,
        sizeof(bridge_ui_base),
        "%s",
        shown
    );

    bridge_ui_status[0] = '\0';
}

bool w3v03_ui_bridge_copy_base_url(
    char* out,
    size_t out_size
) {
    if (!out || out_size == 0)
        return false;

    out[0] = '\0';

    if (!bridge_ui_address_ta)
        return false;

    snprintf(
        out,
        out_size,
        "%s",
        lv_textarea_get_text(
            bridge_ui_address_ta
        )
    );

    return true;
}

void w3v03_ui_bridge_status(
    const char* message
) {
    snprintf(
        bridge_ui_status,
        sizeof(bridge_ui_status),
        "%s",
        message ? message : ""
    );

    if (
        current_stage ==
            W3V03_STAGE_BRIDGE_SETUP &&
        bridge_ui_status_label
    ) {
        lv_label_set_text(
            bridge_ui_status_label,
            bridge_ui_status
        );
    }
}
bool w3v03_ui_is_home_unobstructed(){
    return current_stage==W3V03_STAGE_HOME && nfc_notice==nullptr;
}
bool w3v03_ui_is_scale_unobstructed(){
    return current_stage==W3V03_STAGE_SCALE && nfc_notice==nullptr && tare_modal==nullptr;
}

void w3v03_ui_destination_show(int spool_id, const char* printer_name,
                               const char* slot_name, const char* status,
                               int confirmed_mode, int confirmed_state,
                               const char* confirmed_label, bool switchable_printer,
                               bool ams_choice_matches, int slot_count) {
    destination_ui_spool = spool_id;
    snprintf(destination_ui_printer,sizeof(destination_ui_printer),"%s",printer_name?printer_name:"");
    snprintf(destination_ui_slot,sizeof(destination_ui_slot),"%s",slot_name?slot_name:"");
    snprintf(destination_ui_status,sizeof(destination_ui_status),"%s",status?status:"");
    snprintf(destination_ui_confirmed,sizeof(destination_ui_confirmed),"%s",confirmed_label?confirmed_label:"");
    destination_ui_confirm_mode=confirmed_mode;
    destination_ui_confirm_state=confirmed_state;
    destination_ui_printer_switchable=switchable_printer;
    destination_ui_ams_choice_matches=ams_choice_matches;
    destination_ui_slot_count=slot_count;
    if (current_stage==W3V03_STAGE_DESTINATION) render();
}
void w3v03_ui_set_sleep(bool enabled, int minutes) {
    sleep_enabled_ui=enabled;
    sleep_minutes_ui=minutes;
    if (current_stage==W3V03_STAGE_HEALTH) render();
}
void w3v03_ui_set_stage(W3V03Stage stage){
    // Un popup NFC appartient au stage courant.
    // Ne pas reconstruire inutilement le meme stage, sinon LVGL
    // detruit le popup avec les enfants de content.
    if(stage==current_stage && nfc_notice){
        return;
    }

    // Lors d'un vrai changement de stage, le prochain render()
    // detruira les enfants du contenu. Le pointeur du popup ne doit
    // donc surtout pas rester comme pointeur pendant.
    if(stage!=current_stage && nfc_notice){
        W3_LOG.printf("[W3 P25] modal NFC: navigation stage=%d -> %d\n",
                      (int)current_stage,(int)stage);
        nfc_notice=nullptr;
        w3_p21e_prepared_weight_label=nullptr;
        w3_p21e_prepared_weight_open=false;
    }

    current_stage=stage;
    render();
}
void w3v03_ui_set_bridge_session(bool known,bool pending,int spool_id){
    char b[80];
    if(!known) snprintf(b,sizeof(b),"Encodage : lecture...");
    else if(!pending) snprintf(b,sizeof(b),"Encodage : inactif");
    else if(spool_id>0) snprintf(b,sizeof(b),"Encodage : bobine #%d",spool_id);
    else snprintf(b,sizeof(b),"Encodage : actif");
    home_encoding_badge_state = !known ? 1 : (!pending ? 0 : 1);
    snprintf(home_encoding_badge_text,sizeof(home_encoding_badge_text),"%s",b);
    if(bridge_session_chip&&bridge_session_label)
        chip_apply(bridge_session_chip,bridge_session_label,b,home_encoding_badge_state);
}
void w3v03_ui_set_health(bool bridge_online,bool known,int protocol_version,int pending_weight_states,int registered_devices,int uid_cache_entries,int uid_cache_revision,bool bambuddy_writes_enabled){
    health_bridge_online=bridge_online;
    health_known=known;
    health_protocol_version=protocol_version;
    health_pending_weight_states=pending_weight_states;
    health_registered_devices=registered_devices;
    health_uid_cache_entries=uid_cache_entries;
    health_uid_cache_revision=uid_cache_revision;
    health_bambuddy_writes_enabled=bambuddy_writes_enabled;
// Un popup NFC de maintenance/recyclage appartient au contenu courant.
    // Ne pas le detruire lors du rafraichissement periodique de l'etat station.
    if((current_stage==W3V03_STAGE_HEALTH || current_stage==W3V03_STAGE_ADVANCED) && !nfc_notice)render();
}
void w3v03_ui_set_weight(int weight_g,bool stable){if(current_stage!=W3V03_STAGE_WEIGHT||!weight_value||!weight_chip)return;lv_label_set_text_fmt(weight_value,"%d g",weight_g);chip_apply(weight_chip,weight_chip_label,stable?"Poids stable":"Mesure...",stable?0:1);}
void w3v03_ui_set_next_spool_state(int state) {
    if (state < 0 || state > 3) state = 0;
    next_spool_indicator = state;
    if (home_next_spool_label) {
        lv_label_set_text(home_next_spool_label,
            state==1?"PRETE POUR LA PROCHAINE BOBINE":
            state==2?"Mesure et NFC en cours...":
            state==3?"Pesee terminee : retirez la bobine":
            "Posez votre bobine");
        lv_obj_set_style_text_color(home_next_spool_label,
            C(state==1?0x9AF0C1:state==3?0xFFD66C:0xC1CAD8),0);
    }
    if (scale_next_spool_label) {
        lv_label_set_text(scale_next_spool_label,
            state==1?"PRETE : bobine suivante":
            state==2?"Mesure / NFC en cours":
            state==3?"BIP OK : retirez bobine":" ");
        lv_obj_set_style_text_color(scale_next_spool_label,
            C(state==1?0x9AF0C1:state==3?0xFFD66C:0xC1CAD8),0);
    }
}
void w3v03_ui_set_scale(bool link_online,bool valid,bool tare_ok,bool cal_ok,bool stable,bool fault,int raw,int fault_count,float weight_g,float instant_g,float range_g,const char*message){
    const bool simulated=message&&strncmp(message,"SIMULATION",10)==0;
    const bool local_loaded_tare=message&&strncmp(message,"U177 : tare en charge",21)==0;
    const char* badge_text = simulated ? "Balance : SIMU" :
        local_loaded_tare ? "Balance : TARE LOCALE" :
        !link_online ? "Balance : OFF" : fault ? "Balance : ERREUR" :
        !valid ? "Balance : ..." : (!tare_ok||!cal_ok) ? "Balance : A REGLER" :
        "Balance : OK";
    const int badge_state = simulated ? 3 :
        (!link_online||fault) ? 2 : (!valid||!tare_ok||!cal_ok) ? 1 : 0;
    snprintf(home_scale_badge_text,sizeof(home_scale_badge_text),"%s",badge_text);
    home_scale_badge_state=badge_state;
    if(current_stage==W3V03_STAGE_ADVANCED && advanced_u177_label) {
        if(link_online && valid && !fault)
            lv_label_set_text_fmt(advanced_u177_label,"U177 : %.1f g   RAW : %d",(double)weight_g,raw);
        else lv_label_set_text(advanced_u177_label,"U177 : indisponible / mesure invalide");
        return;
    }
    if(current_stage==W3V03_STAGE_HOME&&scale_home_chip&&scale_home_chip_label){
        chip_apply(scale_home_chip,scale_home_chip_label,
                   home_scale_badge_text,home_scale_badge_state);
        return;
    }
    if(current_stage!=W3V03_STAGE_SCALE||!scale_value||!scale_state_label)return;
    // V1.8.85 : lorsqu'une paire NFC a ete identifiee par le Bridge,
    // la grande valeur est le FILAMENT restant, jamais la bobine + filament.
    // La tare provient de la reponse Bambuddy deja validee par le flux NFC.
    // Sans paire identifiee, la tare est inconnue : montrer le poids brut,
    // plutot qu'inventer un poids de filament.
    const bool identified_spool = scale_known_spool_id > 0 &&
        scale_known_core_g > 0 && !simulated && link_online && valid &&
        tare_ok && cal_ok && !fault &&
        instant_g >= (float)scale_known_core_g - 2.0f;
    if(link_online && valid && cal_ok && !fault) {
        if(identified_spool) {
            float filament_g = instant_g - (float)scale_known_core_g;
            if(filament_g < 0.0f) filament_g = 0.0f;
            char line[40];
            snprintf(line,sizeof(line),"%.0f g",(double)filament_g);
            lv_label_set_text(scale_value,line);
            snprintf(line,sizeof(line),"Brut : %.1f g",(double)instant_g);
            lv_label_set_text(scale_gross_label,line);
        } else {
            char line[40];
            snprintf(line,sizeof(line),"%.1f g",(double)instant_g);
            lv_label_set_text(scale_value,line);
            lv_label_set_text(scale_gross_label,"");
        }
    } else {
        lv_label_set_text(scale_value,"---.- g");
        lv_label_set_text(scale_gross_label,"");
    }
    chip_apply(scale_link_chip,scale_link_label,simulated?"Source SIMU":link_online?"Source OK":"Source OFF",simulated?3:(link_online?0:2));
    const char*state=!link_online?"Hors ligne":fault?"Erreur balance":
        local_loaded_tare?"Tare avec charge : local uniquement":
        !valid?"Initialisation...":!tare_ok?"Zero non defini":!cal_ok?"Calibration necessaire":stable?"Poids stable":"Mesure en cours";
    const bool warning = !link_online || fault || !valid || !tare_ok || !cal_ok;
    lv_label_set_text(scale_state_label,state);
    lv_obj_set_style_text_color(scale_state_label,
        warning ? C(0xFFD66C) : C(0x9AF0C1), 0);
    char b[80];
    // Changer la mise en page seulement en entree / sortie de l'identification.
    // Les polices 14 et 30 sont deja activees sur ce firmware LVGL.
    if (scale_known_layout != identified_spool) {
        scale_known_layout=identified_spool;
        lv_label_set_text(scale_title,identified_spool?"Filament":"Balance");
    }
    // Petite typographie et alignements fixes : les infos bobine ne
    // chevauchent jamais les boutons Destination / Nouvelle bobine.
    lv_obj_align(scale_instant_label,LV_ALIGN_TOP_LEFT,0,76);
    lv_obj_align(scale_range_label,LV_ALIGN_TOP_LEFT,0,101);
    lv_obj_align(scale_config_label,LV_ALIGN_TOP_LEFT,0,124);

    if (identified_spool) {
        lv_label_set_text_fmt(scale_info_title,"Bobine #%d",scale_known_spool_id);
        lv_label_set_text(scale_instant_label,scale_known_brand);
        lv_label_set_text(scale_range_label,scale_known_material);
        lv_label_set_text(scale_config_label,scale_known_color);
    } else {
        lv_label_set_text(scale_info_title,"Mesure");
        snprintf(b,sizeof(b),link_online&&valid&&cal_ok?"Confirme : %.1f g":"Confirme : --.- g",(double)weight_g);lv_label_set_text(scale_instant_label,b);
        snprintf(b,sizeof(b),link_online&&valid&&cal_ok?"Variation : %.1f g":"Variation : --.- g",(double)range_g);lv_label_set_text(scale_range_label,b);
        if(link_online&&valid)lv_label_set_text_fmt(scale_raw_label,"RAW : %d",raw);else lv_label_set_text(scale_raw_label,"RAW : --------");
        if(simulated)lv_label_set_text(scale_config_label,"Mode simulation");else lv_label_set_text_fmt(scale_config_label,"Tare %s  Cal %s",tare_ok?"OK":"NON",cal_ok?"OK":"NON");
        if(message&&message[0])lv_label_set_text(scale_message_label,message);else if(fault)lv_label_set_text_fmt(scale_message_label,"Defauts balance : %d",fault_count);else lv_label_set_text(scale_message_label," ");
    }
    if(simulated){
        lv_obj_add_flag(scale_tare_button,LV_OBJ_FLAG_HIDDEN);
#if W3_DEBUG_SCALE_SIM_UI
        if(scale_sim_minus_button) lv_obj_clear_flag(scale_sim_minus_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_plus_button) lv_obj_clear_flag(scale_sim_plus_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_empty_button) lv_obj_clear_flag(scale_sim_empty_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_spool_button) lv_obj_clear_flag(scale_sim_spool_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_used_button) lv_obj_clear_flag(scale_sim_used_button,LV_OBJ_FLAG_HIDDEN);
#endif
    }else{
        lv_obj_clear_flag(scale_tare_button,LV_OBJ_FLAG_HIDDEN);
#if W3_DEBUG_SCALE_SIM_UI
        if(scale_sim_minus_button) lv_obj_add_flag(scale_sim_minus_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_plus_button) lv_obj_add_flag(scale_sim_plus_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_empty_button) lv_obj_add_flag(scale_sim_empty_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_spool_button) lv_obj_add_flag(scale_sim_spool_button,LV_OBJ_FLAG_HIDDEN);
        if(scale_sim_used_button) lv_obj_add_flag(scale_sim_used_button,LV_OBJ_FLAG_HIDDEN);
#endif
    }
    if(link_online&&valid&&!fault)lv_obj_clear_state(scale_tare_button,LV_STATE_DISABLED);else lv_obj_add_state(scale_tare_button,LV_STATE_DISABLED);
}
void w3v03_ui_set_known_spool(int spool_id, const char* brand,
                               const char* material, const char* color,
                               int remaining_g, int core_g) {
    // Toutes les invocations sont faites sous le verrou LVGL par l'application.
    scale_known_spool_id = spool_id > 0 ? spool_id : 0;
    scale_known_remaining_g = remaining_g > 0 ? remaining_g : 0;
    scale_known_core_g = core_g > 0 ? core_g : 0;
    snprintf(scale_known_brand,sizeof(scale_known_brand),"%s",brand&&brand[0]?brand:"--");
    snprintf(scale_known_material,sizeof(scale_known_material),"%s",material&&material[0]?material:"--");
    snprintf(scale_known_color,sizeof(scale_known_color),"%s",color&&color[0]?color:"--");
}

void w3v03_ui_clear_known_spool() {
    scale_known_spool_id = 0;
    scale_known_remaining_g = 0;
    scale_known_core_g = 0;
    scale_known_brand[0] = 0;
    scale_known_material[0] = 0;
    scale_known_color[0] = 0;
}

void w3v03_ui_set_encoding(int left_state,int right_state){if(current_stage!=W3V03_STAGE_ENCODING)return;chip_apply(left_chip,left_chip_label,left_state==0?"En attente":left_state==1?"Recherche...":"Ecrit + verifie",left_state>=2?0:left_state==1?3:1);chip_apply(right_chip,right_chip_label,right_state==0?"En attente":right_state==1?"Recherche...":"Ecrit + verifie",right_state>=2?0:right_state==1?3:1);int n=(left_state>=2)+(right_state>=2);if(n==2)lv_label_set_text(encoding_instruction_label,"Deux tags ecrits et verifies. Finalisation...");else if(left_state>=2)lv_label_set_text(encoding_instruction_label,"Tag gauche valide. Recherche du tag droit.");else if(right_state>=2)lv_label_set_text(encoding_instruction_label,"Tag droit valide. Recherche du tag gauche.");else lv_label_set_text(encoding_instruction_label,"Laissez la bobine immobile : les deux lecteurs recherchent leurs tags.");char b[24];snprintf(b,sizeof(b),"%d / 2 verifies",n);chip_apply(encoding_progress_chip,encoding_progress_label,b,n==2?0:3);}

void w3v03_ui_set_nfc_mode(bool active,bool manual_override){
    nfc_ui_active=active;
    nfc_ui_manual=manual_override;
    if(nfc_home_chip&&nfc_home_chip_label){
        chip_apply(nfc_home_chip,nfc_home_chip_label,
            active?(manual_override?"NFC : manuel":"NFC : actif"):"NFC : veille",
            active?0:3);
    }
    if(scale_nfc_override_label){
        lv_label_set_text(scale_nfc_override_label,manual_override?"NFC stop":"NFC 30s");
    }
}
void w3v03_ui_set_live_session(int spool_id,bool left_known,bool left_verified,bool right_known,bool right_verified){
    live_spool_id=spool_id;
    live_left_known=left_known;live_left_verified=left_verified;
    live_right_known=right_known;live_right_verified=right_verified;
    current_stage=W3V03_STAGE_LIVE_SESSION;
    // Ne jamais reconstruire un stage derriere une confirmation NFC.
    if(!nfc_notice) render();
}
void w3v03_ui_set_product(const char*brand,const char*material,const char*subtype,const char*color,const char*color_hex,const char*core,int core_weight_g,int core_catalog_weight_g,int gross_weight_g,bool loading,bool ready,bool favorites_only,bool current_favorite,int favorites_count,bool preparation_mode,int nominal_weight_g,const char*message){const bool changed_mode=(product_preparation_mode_ui!=preparation_mode);product_preparation_mode_ui=preparation_mode;product_nominal_weight_g_ui=nominal_weight_g;snprintf(product_brand,sizeof(product_brand),"%s",brand?brand:"");snprintf(product_material,sizeof(product_material),"%s",material?material:"");snprintf(product_subtype,sizeof(product_subtype),"%s",subtype?subtype:"");snprintf(product_color,sizeof(product_color),"%s",color?color:"");snprintf(product_color_hex,sizeof(product_color_hex),"%s",color_hex?color_hex:"");snprintf(product_core,sizeof(product_core),"%s",core?core:"");snprintf(product_message,sizeof(product_message),"%s",message?message:"");product_core_weight_g=core_weight_g;product_core_catalog_weight_g=core_catalog_weight_g;product_gross_weight_g=gross_weight_g;product_loading=loading;product_ready=ready;product_favorites_only=favorites_only;product_current_favorite=current_favorite;product_favorites_count=favorites_count;if(current_stage==W3V03_STAGE_PRODUCT){if(changed_mode)render();else refresh_product_widgets();}}

void w3v03_ui_set_done_external(bool external_read_only,const char*protocol){done_external_read_only=external_read_only;snprintf(done_external_protocol,sizeof(done_external_protocol),"%s",protocol?protocol:"");}

void w3v03_ui_close_product_selector(){if(product_selector){lv_obj_del(product_selector);product_selector=nullptr;}product_selector_option_count=0;product_selector_selected_index=-1;product_selector_count_label=product_selector_list=nullptr;product_selector_prev_button=product_selector_next_button=nullptr;product_selector_page=0;product_selector_match_count=0;product_selector_allow_favorites=false;}

void w3v03_ui_show_product_selector(
    const char* title,
    const char*const* options,
    const bool* favorite_flags,
    bool allow_favorites,
    int count,
    int selected_index
) {
    if (current_stage != W3V03_STAGE_PRODUCT || !content) return;
    if (!product_selector_options) {
        W3_LOG.println("[W3 MEM] Selecteur indisponible : allocation PSRAM echouee");
        return;
    }
    w3v03_ui_close_product_selector();
    product_selector_option_count = max(0, min(count, PRODUCT_SELECTOR_MAX_OPTIONS));
    product_selector_selected_index = selected_index;
    product_selector_page = selected_index >= 0 ? selected_index / PRODUCT_SELECTOR_PAGE_SIZE : 0;
    product_selector_allow_favorites = allow_favorites;
    for (int i = 0; i < product_selector_option_count; ++i) {
        snprintf(product_selector_options[i], PRODUCT_SELECTOR_OPTION_TEXT, "%s", options[i] ? options[i] : "?");
        product_selector_favorite_flags[i] = allow_favorites && favorite_flags && favorite_flags[i];
    }
    product_selector = card(content, 0, 0, 480, 278);
    lv_obj_set_style_pad_all(product_selector, 0, 0);
    lv_obj_set_style_border_width(product_selector, 0, 0);
    lv_obj_move_foreground(product_selector);
    lbl(product_selector, title ? title : "Choisir", LV_ALIGN_TOP_LEFT, 12, 12);
    if (allow_favorites) lbl(product_selector, "+ / * : favori", LV_ALIGN_TOP_LEFT, 180, 12);
    make_chip(product_selector, "", 336, 6, 132, 3, &product_selector_count_label);
    product_selector_list = lv_obj_create(product_selector);
    lv_obj_set_pos(product_selector_list, 12, 44);
    lv_obj_set_size(product_selector_list, 456, 190);
    lv_obj_set_style_pad_all(product_selector_list, 0, 0);
    lv_obj_set_style_border_width(product_selector_list, 0, 0);
    lv_obj_clear_flag(product_selector_list, LV_OBJ_FLAG_SCROLLABLE);
    product_selector_prev_button = make_button(product_selector, "Precedent", 12, 240, 140, W3V03_ACTION_NONE, false);
    lv_obj_add_event_cb(product_selector_prev_button, selector_prev_cb, LV_EVENT_CLICKED, nullptr);
    product_selector_next_button = make_button(product_selector, "Suivant", 164, 240, 140, W3V03_ACTION_NONE, false);
    lv_obj_add_event_cb(product_selector_next_button, selector_next_cb, LV_EVENT_CLICKED, nullptr);
    make_button(product_selector, "Fermer", 328, 240, 140, W3V03_ACTION_PRODUCT_SELECTOR_CANCEL, false);
    selector_render();
}



void w3v03_ui_set_product_selector_favorite(
    int index,
    bool favorite
) {
    if (
        !product_selector ||
        index < 0 ||
        index >= product_selector_option_count
    ) {
        return;
    }

    product_selector_favorite_flags[index] =
        favorite;

    // selector_render() conserve product_selector_page.
    // Donc aucun retour page 1.
    selector_render();
}

void w3v03_ui_show_product_nominal_editor(){
    if(current_stage!=W3V03_STAGE_PRODUCT||!content||!product_preparation_mode_ui)return;
    w3v03_ui_close_product_nominal_editor();
    product_nominal_editor=card(content,70,50,340,220);
    lv_obj_move_foreground(product_nominal_editor);
    lbl(product_nominal_editor,"Poids nominal",LV_ALIGN_TOP_LEFT,8,0,&lv_font_montserrat_30);
    char b[48];snprintf(b,sizeof(b),"%d g",product_nominal_weight_g_ui);
    product_nominal_editor_value_label=lbl(product_nominal_editor,b,LV_ALIGN_TOP_LEFT,8,42,&lv_font_montserrat_30);
    lbl(product_nominal_editor,"Sans mesure reelle / sans NFC",LV_ALIGN_TOP_LEFT,8,78);
    make_button(product_nominal_editor,"-500",8,108,72,W3V03_ACTION_PRODUCT_NOMINAL_MINUS_500,false);
    make_button(product_nominal_editor,"-100",86,108,72,W3V03_ACTION_PRODUCT_NOMINAL_MINUS_100,false);
    make_button(product_nominal_editor,"+100",164,108,72,W3V03_ACTION_PRODUCT_NOMINAL_PLUS_100,false);
    make_button(product_nominal_editor,"+500",242,108,72,W3V03_ACTION_PRODUCT_NOMINAL_PLUS_500,false);
    make_button(product_nominal_editor,"1000 g",8,154,140,W3V03_ACTION_PRODUCT_NOMINAL_RESET,false);
    make_button(product_nominal_editor,"Fermer",174,154,140,W3V03_ACTION_PRODUCT_NOMINAL_CLOSE,true);
}
void w3v03_ui_close_product_nominal_editor(){
    if(product_nominal_editor){lv_obj_del(product_nominal_editor);product_nominal_editor=nullptr;product_nominal_editor_value_label=nullptr;}
}

void w3v03_ui_show_product_weight_editor(){if(current_stage!=W3V03_STAGE_PRODUCT||!content||!product_core[0])return;w3v03_ui_close_product_weight_editor();product_weight_editor=card(content,70,50,340,220);lv_obj_move_foreground(product_weight_editor);lbl(product_weight_editor,"Poids de la bobine",LV_ALIGN_TOP_LEFT,8,0,&lv_font_montserrat_30);char b[48];snprintf(b,sizeof(b),"%d g%s",product_core_weight_g,product_core_weight_g!=product_core_catalog_weight_g?" *":"");product_weight_editor_value_label=lbl(product_weight_editor,b,LV_ALIGN_TOP_LEFT,8,42,&lv_font_montserrat_30);snprintf(b,sizeof(b),"Catalogue : %d g",product_core_catalog_weight_g);product_weight_editor_catalog_label=lbl(product_weight_editor,b,LV_ALIGN_TOP_LEFT,8,78);make_button(product_weight_editor,"-10",8,108,72,W3V03_ACTION_PRODUCT_WEIGHT_MINUS_10,false);make_button(product_weight_editor,"-1",86,108,72,W3V03_ACTION_PRODUCT_WEIGHT_MINUS_1,false);make_button(product_weight_editor,"+1",164,108,72,W3V03_ACTION_PRODUCT_WEIGHT_PLUS_1,false);make_button(product_weight_editor,"+10",242,108,72,W3V03_ACTION_PRODUCT_WEIGHT_PLUS_10,false);make_button(product_weight_editor,"Catalogue",8,154,140,W3V03_ACTION_PRODUCT_WEIGHT_RESET,false);make_button(product_weight_editor,"Fermer",174,154,140,W3V03_ACTION_PRODUCT_WEIGHT_CLOSE,true);}
void w3v03_ui_close_product_weight_editor(){if(product_weight_editor){lv_obj_del(product_weight_editor);product_weight_editor=nullptr;product_weight_editor_value_label=product_weight_editor_catalog_label=nullptr;}}
W3V03Action w3v03_ui_take_action(){int a=pending_action;pending_action=W3V03_ACTION_NONE;return(W3V03Action)a;}
void w3v03_ui_clear_action(){pending_action=W3V03_ACTION_NONE;}

void w3v03_ui_close_nfc_notice() {
    if (nfc_notice) lv_obj_del(nfc_notice);
    nfc_notice = nullptr;
    w3_p21e_prepared_weight_label = nullptr;
    w3_p21e_prepared_weight_open = false;
}

// Appeler depuis app_task sous lvgl_port_lock; ne reconstruit aucun widget.
bool w3v03_ui_update_prepared_spool_weight(int gross_g, bool valid, bool stable) {
    if (!w3_p21e_prepared_weight_open || !nfc_notice ||
        !w3_p21e_prepared_weight_label) return false;
    char label[80];
    if (!valid) snprintf(label, sizeof(label), "U177 brut : indisponible");
    else snprintf(label, sizeof(label), "U177 brut : %d g (%s)", gross_g,
                  stable ? "stable" : "mesure...");
    if (strcmp(lv_label_get_text(w3_p21e_prepared_weight_label), label) != 0)
        lv_label_set_text(w3_p21e_prepared_weight_label, label);
    return true;
}


// W3_P21D_WEIGHT_UI
void w3v03_ui_show_prepared_spool_weigh(int spool_id, int gross_g, const char* message) {
    if (!content) return;
    w3v03_ui_close_nfc_notice();
    nfc_notice = card(content,0,0,480,278);
    lv_obj_set_style_pad_all(nfc_notice,0,0);
    lv_obj_set_style_border_width(nfc_notice,0,0);
    lv_obj_move_foreground(nfc_notice);
    char title[64]; snprintf(title,sizeof(title),"Bobine #%d - A PESER", spool_id);
    lbl(nfc_notice,title,LV_ALIGN_TOP_LEFT,12,14,&lv_font_montserrat_30);
    char summary[64];snprintf(summary,sizeof(summary),"U177 brut : %d g",gross_g);
    w3_p21e_prepared_weight_label =
        lbl(nfc_notice,summary,LV_ALIGN_TOP_LEFT,16,62,&lv_font_montserrat_14);
    w3_p21e_prepared_weight_open = true;
    lv_obj_t* note=lbl(nfc_notice,
        message && *message ? message :
        "Posez la bobine sur le plateau.\n"
        "Poids stable requis avant les deux tags.",
        LV_ALIGN_TOP_LEFT,16,102);
    lv_obj_set_width(note,445);
    lv_label_set_long_mode(note,LV_LABEL_LONG_MODE_WRAP);
    make_button(nfc_notice,"Peser puis encoder",13,205,280,
        W3V03_ACTION_PREPARED_WEIGH_CONFIRM,true,nullptr,6);
    make_button(nfc_notice,"Retour",306,205,164,
        W3V03_ACTION_EXISTING_SPOOL_TAGS_CANCEL,false,nullptr,6);
}

// WYLYN3D_EXISTING_SPOOL_TAG_COUNT_UI_V1
void w3v03_ui_show_existing_spool_tag_count(
    int spool_id
) {
    if (!content)
        return;

    w3v03_ui_close_nfc_notice();

    nfc_notice = card(
        content,
        0,
        0,
        480,
        278
    );

    lv_obj_set_style_pad_all(
        nfc_notice,
        0,
        0
    );

    lv_obj_set_style_border_width(
        nfc_notice,
        0,
        0
    );

    lv_obj_move_foreground(
        nfc_notice
    );

    char title[64];

    snprintf(
        title,
        sizeof(title),
        "Bobine #%d",
        spool_id
    );

    lbl(
        nfc_notice,
        title,
        LV_ALIGN_TOP_LEFT,
        16,
        14,
        &lv_font_montserrat_30
    );

    lv_obj_t* text = lbl(
        nfc_notice,
        "Combien de tags NFC voulez-vous associer ?\n"
        "2 tags sont recommandes, mais 1 tag est suffisant.",
        LV_ALIGN_TOP_LEFT,
        16,
        58
    );

    lv_obj_set_width(
        text,
        448
    );

    lv_label_set_long_mode(
        text,
        LV_LABEL_LONG_MODE_WRAP
    );

    make_button(
        nfc_notice,
        "1 tag",
        16,
        142,
        210,
        W3V03_ACTION_EXISTING_SPOOL_TAGS_1,
        false
    );

    make_button(
        nfc_notice,
        "2 tags",
        254,
        142,
        210,
        W3V03_ACTION_EXISTING_SPOOL_TAGS_2,
        true
    );

    make_button(
        nfc_notice,
        "Annuler",
        144,
        220,
        192,
        W3V03_ACTION_EXISTING_SPOOL_TAGS_CANCEL,
        false
    );
}

static void existing_spools_draw_page();

static void existing_spools_prev_cb(lv_event_t*) {
    if (existing_spool_page > 0) {
        --existing_spool_page;
        existing_spools_draw_page();
    }
}

static void existing_spools_next_cb(lv_event_t*) {
    const int max_page =
        existing_spool_count > 0
            ? (existing_spool_count - 1) / EXISTING_SPOOL_PAGE_SIZE
            : 0;

    if (existing_spool_page < max_page) {
        ++existing_spool_page;
        existing_spools_draw_page();
    }
}

static void existing_spools_draw_page() {
    if (!existing_spool_labels) return;
    if (!content) return;

    w3v03_ui_close_nfc_notice();

    nfc_notice = card(content, 0, 0, 480, 278);
    lv_obj_set_style_pad_all(nfc_notice, 0, 0);
    lv_obj_set_style_border_width(nfc_notice, 0, 0);
    lv_obj_move_foreground(nfc_notice);

    lbl(
        nfc_notice,
        "Bobines Bambuddy",
        LV_ALIGN_TOP_LEFT,
        16,
        12,
        &lv_font_montserrat_30
    );

    if (existing_spool_count <= 0) {
        lv_obj_t* msg = lbl(
            nfc_notice,
            "Aucune bobine Bambuddy sans tags NFC.",
            LV_ALIGN_TOP_LEFT,
            16,
            76
        );
        lv_obj_set_width(msg, 448);
        lv_label_set_long_mode(msg, LV_LABEL_LONG_MODE_WRAP);

        make_button(
            nfc_notice,
            "Fermer",
            326,
            228,
            138,
            W3V03_ACTION_EXISTING_SPOOLS_CLOSE,
            false,
            nullptr,
            8
        );
        return;
    }

    const int max_page =
        (existing_spool_count - 1) / EXISTING_SPOOL_PAGE_SIZE;

    if (existing_spool_page > max_page)
        existing_spool_page = max_page;

    const int first =
        existing_spool_page * EXISTING_SPOOL_PAGE_SIZE;

    const int last =
        min(
            first + EXISTING_SPOOL_PAGE_SIZE,
            existing_spool_count
        );

    for (int i = first; i < last; ++i) {
        make_button(
            nfc_notice,
            existing_spool_labels[i],
            16,
            52 + (i - first) * 42,
            448,
            W3V03_ACTION_EXISTING_SPOOL_CHOICE_BASE + i,
            false,
            nullptr,
            0
        );
    }

    char page_text[32];
    snprintf(
        page_text,
        sizeof(page_text),
        "%d/%d",
        existing_spool_page + 1,
        max_page + 1
    );

    lbl(
        nfc_notice,
        page_text,
        LV_ALIGN_TOP_RIGHT,
        -18,
        20
    );

    lv_obj_t* prev = make_button(
        nfc_notice,
        "Precedent",
        16,
        228,
        106,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        6
    );

    lv_obj_add_event_cb(
        prev,
        existing_spools_prev_cb,
        LV_EVENT_CLICKED,
        nullptr
    );

    lv_obj_t* next = make_button(
        nfc_notice,
        "Suivant",
        130,
        228,
        106,
        W3V03_ACTION_NONE,
        false,
        nullptr,
        6
    );

    lv_obj_add_event_cb(
        next,
        existing_spools_next_cb,
        LV_EVENT_CLICKED,
        nullptr
    );

    make_button(
        nfc_notice,
        "Fermer",
        326,
        228,
        138,
        W3V03_ACTION_EXISTING_SPOOLS_CLOSE,
        false,
        nullptr,
        8
    );

    if (existing_spool_page == 0)
        lv_obj_add_state(prev, LV_STATE_DISABLED);

    if (existing_spool_page == max_page)
        lv_obj_add_state(next, LV_STATE_DISABLED);
}

void w3v03_ui_show_existing_spools(
    const char* const* labels,
    int count
) {
    if (!existing_spool_labels) {
        W3_LOG.println("[W3 MEM] Liste bobines indisponible : allocation PSRAM echouee");
        return;
    }
    existing_spool_count =
        max(0, min(count, EXISTING_SPOOL_MAX));

    existing_spool_page = 0;

    for (int i = 0; i < existing_spool_count; ++i) {
        snprintf(
            existing_spool_labels[i],
            sizeof(existing_spool_labels[i]),
            "%s",
            labels && labels[i] ? labels[i] : "?"
        );
    }

    existing_spools_draw_page();
}

void w3v03_ui_close_existing_spools() {
    w3v03_ui_close_nfc_notice();
    existing_spool_count = 0;
    existing_spool_page = 0;
}

// V1.8.77 : confirmation explicite d'annulation de la session serveur.
// Aucun acquittement n'est effectue dans l'interface elle-meme.
void w3v03_ui_show_nfc_cancel_confirm(int spool_id, bool partial) {
    if (!content) return;
    w3v03_ui_close_nfc_notice();
    nfc_notice=card(content,0,0,480,278);
    lv_obj_set_style_pad_all(nfc_notice,0,0);
    lv_obj_set_style_border_width(nfc_notice,0,0);
    lv_obj_move_foreground(nfc_notice);
    lbl(nfc_notice,"Annuler l'encodage NFC ?",LV_ALIGN_TOP_LEFT,16,14,&lv_font_montserrat_30);
    char b[64];
    snprintf(b,sizeof(b),"Bobine #%d",spool_id);
    make_chip(nfc_notice,b,16,66,152,1);
    lv_obj_t *msg=lbl(nfc_notice,
        partial ? "Un tag est peut-etre deja ecrit.\n"
                  "Annuler ne l'efface pas.\n"
                  "La bobine reste dans Bambuddy."
                : "Annulation de la session d'ecriture.\n"
                  "La bobine reste dans Bambuddy.\n"
                  "Aucun tag ne sera efface.",
        LV_ALIGN_TOP_LEFT,16,111);
    lv_obj_set_width(msg,448);
    lv_label_set_long_mode(msg,LV_LABEL_LONG_MODE_WRAP);
    make_button(nfc_notice,"Continuer",16,226,198,W3V03_ACTION_NFC_CANCEL_KEEP,false,nullptr,6);
    make_button(nfc_notice,"Confirmer l'annulation",224,226,240,W3V03_ACTION_NFC_CANCEL_CONFIRM,true,nullptr,6);
}

// Erreur d'annulation : seul un accusé confirme par le Bridge peut sortir
// de la session. Le bouton permet de revenir aux tags pour reessayer.
void w3v03_ui_show_nfc_cancel_error(const char* message) {
    if (!content) return;
    w3v03_ui_close_nfc_notice();
    nfc_notice=card(content,0,0,480,278);
    lv_obj_set_style_pad_all(nfc_notice,0,0);
    lv_obj_set_style_border_width(nfc_notice,0,0);
    lv_obj_move_foreground(nfc_notice);
    lbl(nfc_notice,"Annulation non confirmee",LV_ALIGN_TOP_LEFT,16,14,&lv_font_montserrat_30);
    lv_obj_t *msg=lbl(nfc_notice,message ? message : "Bridge indisponible",
                      LV_ALIGN_TOP_LEFT,16,76);
    lv_obj_set_width(msg,448);
    lv_label_set_long_mode(msg,LV_LABEL_LONG_MODE_WRAP);
    make_button(nfc_notice,"Retour a l'encodage",124,226,232,
                W3V03_ACTION_NFC_CANCEL_KEEP,false,nullptr,6);
}

void w3v03_ui_show_nfc_notice(const char* message, bool recyclable) {
    if (!content) return;
    w3v03_ui_close_nfc_notice();
    nfc_notice = card(content, 0, 0, 480, 278);
    lv_obj_set_style_pad_all(nfc_notice, 0, 0);
    lv_obj_set_style_border_width(nfc_notice, 0, 0);
    lv_obj_move_foreground(nfc_notice);
    lbl(nfc_notice, recyclable ? "Recycler les tags ?" : "Encodage suspendu", LV_ALIGN_TOP_LEFT, 16, 14);
    lv_obj_t* text = lbl(nfc_notice, message, LV_ALIGN_TOP_LEFT, 16, 54);
    lv_obj_set_width(text, 448);
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_WRAP);
    make_button(nfc_notice, "Annuler", 16, 228, 140, W3V03_ACTION_NFC_DISMISS, false);
    if (recyclable) make_button(nfc_notice, "Recycler ces 2 tags", 188, 228, 276, W3V03_ACTION_RECYCLE_TAGS, true);
}


void w3v03_ui_show_nfc_maintenance(
    const char* title,
    const char* message,
    bool allow_erase
) {
    if (!content) return;

    w3v03_ui_close_nfc_notice();

    nfc_notice = card(content, 0, 0, 480, 278);
    lv_obj_set_style_pad_all(nfc_notice, 0, 0);
    lv_obj_set_style_border_width(nfc_notice, 0, 0);
    lv_obj_move_foreground(nfc_notice);

    lbl(
        nfc_notice,
        title ? title : "Effacement NFC",
        LV_ALIGN_TOP_LEFT,
        16,
        14,
        &lv_font_montserrat_30
    );

    lv_obj_t* text = lbl(
        nfc_notice,
        message ? message : "",
        LV_ALIGN_TOP_LEFT,
        16,
        58
    );

    lv_obj_set_width(text, 448);
    lv_label_set_long_mode(text, LV_LABEL_LONG_MODE_WRAP);

    make_button(
        nfc_notice,
        allow_erase ? "Annuler" : "Fermer",
        16,
        228,
        140,
        W3V03_ACTION_NFC_MAINTENANCE_CLOSE,
        false
    );

    if (allow_erase) {
        make_button(
            nfc_notice,
            "EFFACER",
            230,
            228,
            238,
            W3V03_ACTION_NFC_MAINTENANCE_ERASE,
            true
        );
    }
}
void w3v03_ui_set_offline_count(int pending, int review) {
    const int p=max(0,pending), r=max(0,review);
    if (p==offline_queue_pending_ui && r==offline_queue_review_ui) return;
    offline_queue_pending_ui=p;
    offline_queue_review_ui=r;
    // Bouton du bandeau central construit dans draw_home. Rafraichissement
    // seulement si l'accueil est libre (pas de popup NFC en cours).
    if (current_stage==W3V03_STAGE_HOME && !nfc_notice) render();
}
void w3v03_ui_set_weight_sync_message(const char* message) {
    snprintf(weight_sync_message, sizeof(weight_sync_message), "%s", message ? message : "");
    if (weight_sync_label) lv_label_set_text(weight_sync_label, weight_sync_message);
}

void w3v03_ui_set_nfc_dirty_count(int count){
    const int next_count=max(0,count);
    if(nfc_dirty_count==next_count)return;
    // Nouveau lot : reactiver l'alerte. Diminution : ne pas reafficher.
    if(next_count==0) nfc_pending_popup_ack_count=0;
    else if(next_count<nfc_dirty_count && nfc_pending_popup_ack_count>next_count)
        nfc_pending_popup_ack_count=next_count;
    nfc_dirty_count=next_count;
    if(current_stage==W3V03_STAGE_NFC_SYNC&&nfc_sync_selected)nfc_sync_item_count=next_count;
    if(current_stage==W3V03_STAGE_HOME||
       (current_stage==W3V03_STAGE_NFC_SYNC&&nfc_sync_selected))render();
}

void w3v03_ui_ack_nfc_pending_popup(){
    nfc_pending_popup_ack_count=nfc_dirty_count;
    if(nfc_pending_popup){
        lv_obj_del(nfc_pending_popup);
        nfc_pending_popup=nullptr;
    }
}

void w3v03_ui_show_nfc_sync_list(const char*const*labels,int count,bool fresh){
    nfc_sync_list_fresh=fresh;
    nfc_sync_item_count=max(0,min(fresh?count:0,NFC_SYNC_MAX_ITEMS));
    for(int i=0;i<nfc_sync_item_count;++i)
        snprintf(nfc_sync_labels[i],NFC_SYNC_LABEL_LEN,"%s",labels&&labels[i]?labels[i]:"Bobine");
    nfc_sync_page=0;nfc_sync_selected=false;nfc_sync_selected_spool=0;
    current_stage=W3V03_STAGE_NFC_SYNC;render();
}

void w3v03_ui_show_nfc_sync_selected(int spool_id,const char*label,int remaining_g,int left_state,int right_state,const char*message){
    nfc_sync_selected=true;nfc_sync_selected_spool=spool_id;nfc_sync_selected_remaining=remaining_g;
    nfc_sync_left_state=left_state;nfc_sync_right_state=right_state;
    snprintf(nfc_sync_selected_label,sizeof(nfc_sync_selected_label),"%s",label?label:"");
    snprintf(nfc_sync_message,sizeof(nfc_sync_message),"%s",message?message:"");
    current_stage=W3V03_STAGE_NFC_SYNC;render();
}

void w3v03_ui_show_offline_saved(int gross_g,int pending_count,int review_count,bool bambuddy_synced,int dirty_count){
    offline_saved_gross=gross_g;offline_saved_pending=max(0,pending_count);offline_saved_review=max(0,review_count);
    offline_saved_synced=bambuddy_synced;offline_saved_dirty=max(0,dirty_count);
    current_stage=W3V03_STAGE_OFFLINE_SAVED;render();
}

void w3v03_ui_set_zero_auto(bool enabled) {
    scale_auto_zero_enabled = enabled;
    if (scale_auto_zero_label && current_stage == W3V03_STAGE_SCALE)
        lv_label_set_text(scale_auto_zero_label, enabled ? "ZERO AUTO : ON" : "ZERO AUTO : OFF");
}
