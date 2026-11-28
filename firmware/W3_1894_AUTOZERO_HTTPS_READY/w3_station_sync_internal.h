// Inclus dans le namespace applicatif: aucun transport PN532/I2C modifie ici.
static bool due_ms(uint32_t deadline) { return !deadline || (int32_t)(millis() - deadline) >= 0; }
static String station_pair_key() {
    const auto& left = nfc.left().tag(); const auto& right = nfc.right().tag();
    if (!left.present || !right.present || left.uidLength != 7 || right.uidLength != 7) return "";
    return nfc_uid_string(left.uid, left.uidLength) + "/" + nfc_uid_string(right.uid, right.uidLength);
}
static String station_pair_payload(int spool_id = 0) {
    String payload = "{\"left_uid\":\"" + nfc_uid_string(nfc.left().tag().uid, nfc.left().tag().uidLength);
    payload += "\",\"right_uid\":\"" + nfc_uid_string(nfc.right().tag().uid, nfc.right().tag().uidLength) + "\"";
    if (spool_id > 0) payload += ",\"spool_id\":" + String(spool_id);
    return payload;
}
static int station_request(const char* route, const String& payload, String& response,
                           bool get = false, uint32_t timeout_ms = 2500) {
    int reused_code=-1;
    if (w3_p24_nfc_station_request(route,payload,response,get,timeout_ms,reused_code))
        return reused_code;
    W3SerialHTTPClient http;
    http.setConnectTimeout(350); http.setTimeout(timeout_ms);
    if (!w3_bridge_http_begin(http, w3_bridge_url(route))) {
        W3_LOG.printf("[W3 TLS-DIAG] foreground begin refuse route=%s wifi=%d epoch=%lld int_free=%u int_largest=%u\n",
            route, (int)WiFi.status(), (long long)time(nullptr),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
        return -1;
    }
    http.addHeader("Accept", "application/json");
    int code;
    if (get) code = W3_AUTH_GET(http);
    else { http.addHeader("Content-Type", "application/json"); code = W3_AUTH_POST(http, payload); }
    if (code < 0) {
        W3_LOG.printf("[W3 TLS-DIAG] foreground route=%s http=%d err=%s wifi=%d int_free=%u int_largest=%u\n",
            route, code, http.errorToString(code).c_str(), (int)WiFi.status(),
            (unsigned)heap_caps_get_free_size(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT),
            (unsigned)heap_caps_get_largest_free_block(MALLOC_CAP_INTERNAL | MALLOC_CAP_8BIT));
    }
    response = http.getString(); http.end(); return code;
}
static bool station_capabilities() {
    if (bridge_1831_capable) return true;
    if (!due_ms(capabilities_retry_ms)) return false;
    capabilities_retry_ms = millis() + 10000;
    String response;
    if (station_request("/api/station/nfc/capabilities", "", response, true) == 200 &&
        extract_json_int(response, "protocol_version") == 1831) {
        bool found = false;
        bridge_1831_capable = extract_json_bool(response, "uid_prevalidation", &found) && found;
    }
    if (!bridge_1831_capable && dual_pending) {
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_notice("Le correctif Bridge 1.8.31 est requis avant l'encodage.", false);
        lvgl_port_unlock();
    }
    return bridge_1831_capable;
}
static bool nfc_pair_preflight() {
    if (!station_capabilities()) return false;
    const String pair = station_pair_key();
    const String key = pair + "/" + String(dual_spool_id);
    if (pair.length() == 0) {
        nfc_preflight_pair = ""; nfc_preflight_allowed = false;
        nfc_preflight_cancelled = false; nfc_recycle_plan = "";
        return false;
    }
    if (key != nfc_preflight_pair) {
        nfc_preflight_pair = key; nfc_preflight_allowed = false;
        nfc_preflight_cancelled = false; nfc_preflight_retry_ms = 0;
        nfc_recycle_plan = "";
        lvgl_port_lock(-1); w3v03_ui_close_nfc_notice(); lvgl_port_unlock();
    }
    if (nfc_preflight_allowed) return true;
    if (nfc_preflight_cancelled || nfc_recycle_plan.length() || !due_ms(nfc_preflight_retry_ms)) return false;
    nfc_preflight_retry_ms = millis() + 5000;
    String response;
    int code = station_request("/api/station/nfc/pair-check", station_pair_payload(dual_spool_id) + "}", response);
    bool found = false;
    if (code == 200 && extract_json_bool(response, "allowed", &found) && found) {
        nfc_preflight_allowed = true; return true;
    }
    bool recyclable_found = false;
    const bool recyclable = code == 409 && extract_json_bool(response, "needs_recycle", &recyclable_found) && recyclable_found;
    if (recyclable) {
        // Le consentement porte exactement sur la paire presente et la session.
        String plan_body;
        if (station_request("/api/station/nfc/recycle-plan", station_pair_payload(dual_spool_id) + "}", plan_body) == 200) {
            nfc_recycle_plan = extract_json_string(plan_body, "plan_token");
            nfc_recycle_pair = pair;
            if (nfc_recycle_plan.length() == 32) {
                String message = extract_json_string(plan_body, "message");
                lvgl_port_lock(-1); w3v03_ui_show_nfc_notice(message.c_str(), true); lvgl_port_unlock();
                return false;
            }
        }
    }
    if (code >= 400 && code < 500 && code != 408 && code != 429) {
        nfc_preflight_cancelled = true;
        lvgl_port_lock(-1);
        w3v03_ui_show_nfc_notice("Tags refuses ou session modifiee. Retirez-les et verifiez la bobine dans le Bridge.", false);
        lvgl_port_unlock();
    }
    return false;
}
static bool nfc_handle_recycle_action(W3V03Action action) {
    if (action != W3V03_ACTION_RECYCLE_TAGS && action != W3V03_ACTION_NFC_DISMISS) return false;
    if (action == W3V03_ACTION_NFC_DISMISS) {
        nfc_preflight_cancelled = true; nfc_recycle_plan = "";
        lvgl_port_lock(-1); w3v03_ui_close_nfc_notice(); lvgl_port_unlock();
        return true;
    }
    String message = "Confirmation impossible. Replacer les deux tags.";
    if (nfc_recycle_plan.length() == 32 && station_pair_key() == nfc_recycle_pair) {
        String response;
        const String payload = "{\"plan_token\":\"" + nfc_recycle_plan + "\"}";
        const int code = station_request("/api/station/nfc/recycle-confirm", payload, response);
        bool found = false;
        if (code == 200 && extract_json_bool(response, "confirmed", &found) && found) {
            nfc_recycle_plan = ""; nfc_preflight_retry_ms = 0;
            nfc_preflight_cancelled = false; nfc_preflight_allowed = false;
            nfc_bridge_left.failed_this_presence = nfc_bridge_right.failed_this_presence = false;
            lvgl_port_lock(-1); w3v03_ui_close_nfc_notice(); lvgl_port_unlock();
            return true;
        }
        if (code >= 500 || code < 0) {
            // Conserver le token: une reponse perdue peut etre retentee.
            return true;
        }
        message = "Confirmation refusee ou expiree. Retirez les tags avant un nouvel essai.";
    }
    nfc_recycle_plan = ""; nfc_preflight_cancelled = true;
    lvgl_port_lock(-1); w3v03_ui_show_nfc_notice(message.c_str(), false); lvgl_port_unlock();
    return true;
}
static String bytes_hex(const uint8_t* data, size_t length) {
    static const char* digits = "0123456789abcdef";
    String out; out.reserve(length * 2);
    for (size_t i = 0; i < length; ++i) { out += digits[data[i] >> 4]; out += digits[data[i] & 15]; }
    return out;
}
static void weight_notice(const char* message) {
    static String previous;
    if (previous == message) return;
    previous = message;
    lvgl_port_lock(-1); w3v03_ui_set_weight_sync_message(message); lvgl_port_unlock();
}

// FIX-H: only a successful foreground dirty GET authorizes 'all up to date'.
static bool nfc_dirty_foreground_fresh = false;
static void nfc_dirty_show_list() {
    const char* labels[W3_NFC_DIRTY_MAX] = {};
    for (int i = 0; i < nfc_dirty_count; ++i) labels[i] = nfc_dirty_items[i].label.c_str();
    lvgl_port_lock(-1);
    w3v03_ui_show_nfc_sync_list(labels, nfc_dirty_count, nfc_dirty_foreground_fresh);
    lvgl_port_unlock();
}

static void nfc_dirty_render_selected(const char* message) {
    if (nfc_dirty_selected_index < 0 || nfc_dirty_selected_index >= nfc_dirty_count) return;
    const auto& item = nfc_dirty_items[nfc_dirty_selected_index];
    lvgl_port_lock(-1);
    w3v03_ui_show_nfc_sync_selected(
        item.spool_id,
        item.label.c_str(),
        item.remaining_g,
        nfc_dirty_left_done ? 2 : (nfc.left().tag().present ? 1 : 0),
        nfc_dirty_right_done ? 2 : (nfc.right().tag().present ? 1 : 0),
        message
    );
    lvgl_port_unlock();
}

// Reponses appliquees uniquement depuis app_task; jamais depuis la tache HTTPS.
static void w3_p_apply_nfc_dirty(int code, const String& response, bool force) {
    if (force) nfc_dirty_foreground_fresh=(code==200);
    if (code != 200) {
        if (force) W3_LOG.printf("[W3 NFC-DIRTY] liste HTTP=%d\n", code);
        return;
    }
    nfc_dirty_total = max(0, extract_json_int(response, "count"));
    nfc_dirty_count = 0;

    int begin = 0, end = 0;
    if (json_array_bounds(response, "items", begin, end)) {
        int cursor = begin;
        String obj;
        while (
            nfc_dirty_count < W3_NFC_DIRTY_MAX &&
            next_object_in_array(response, end, cursor, obj)
        ) {
            W3NfcDirtyItem item;
            item.spool_id = json_object_int(obj, "spool_id", 0);
            item.revision = json_object_int(obj, "revision", 0);
            item.remaining_g = json_object_int(obj, "remaining_g", 0);
            json_object_string(obj, "left_uid", item.left_uid);
            json_object_string(obj, "right_uid", item.right_uid);
            String raw_label;
            json_object_string(obj, "label", raw_label);
            bool found_left = false, found_right = false;
            item.left_verified = extract_json_bool(obj, "left_verified", &found_left) && found_left;
            item.right_verified = extract_json_bool(obj, "right_verified", &found_right) && found_right;
            if (item.spool_id <= 0 || item.left_uid.length() != 14 || item.right_uid.length() != 14) continue;
            item.label = "#" + String(item.spool_id) + "  " + (raw_label.length() ? raw_label : String("Bobine"));
            item.label += "  -  " + String(item.remaining_g) + " g";
            nfc_dirty_items[nfc_dirty_count++] = item;
        }
    }

    lvgl_port_lock(-1);
    w3v03_ui_set_nfc_dirty_count(nfc_dirty_total);
    lvgl_port_unlock();

    if (nfc_dirty_screen && nfc_dirty_selected_index < 0) nfc_dirty_show_list();

    static int last_logged = -1;
    if (last_logged != nfc_dirty_total) {
        last_logged = nfc_dirty_total;
        W3_LOG.printf("[W3 NFC-DIRTY] pending=%d cache=%d\n", nfc_dirty_total, nfc_dirty_count);
    }
}

static void nfc_dirty_refresh(bool force) {
    if (force) nfc_dirty_foreground_fresh=false;
    const uint32_t now = millis();
    if (!wifi_ok || !bridge_ok) return;
    if (nfc_dirty_selected_index >= 0 && !force) return;
    if (!force && nfc_dirty_last_check_ms && now - nfc_dirty_last_check_ms < 5000) return;
    nfc_dirty_last_check_ms = now;
    String response;
    const int code = station_request("/api/station/nfc/weight-dirty", "", response, true);
    w3_p_apply_nfc_dirty(code, response, force);
}

static uint32_t nfc_dirty_success_until_ms = 0;
static bool nfc_dirty_wait_pair_removal = false;
static uint32_t nfc_dirty_pair_absent_since_ms = 0;

static void nfc_dirty_select(int index) {
    if (index < 0 || index >= nfc_dirty_count) return;
    nfc_dirty_selected_index = index;
    nfc_dirty_left_done = nfc_dirty_items[index].left_verified;
    nfc_dirty_right_done = nfc_dirty_items[index].right_verified;
    nfc_dirty_refused = false;
    nfc_dirty_retry_ms = 0;
    nfc_dirty_success_until_ms = 0;
    nfc_manual_until_ms = millis() + W3_NFC_MANUAL_MS;
    nfc_ui_state_known = false;
    nfc_dirty_render_selected("Presentez les deux tags de cette bobine.");
    W3_LOG.printf(
        "[W3 NFC-DIRTY] selection spool=%d rev=%d\n",
        nfc_dirty_items[index].spool_id,
        nfc_dirty_items[index].revision
    );
}

static bool weight_tag_prefix_raw(
    w3::NfcHsuReader& reader,
    uint8_t data[w3::OFFLINE_WEIGHT_PREFIX_BYTES]
) {
    // 432 octets de NDEF maximum. Les 64 octets du poids sont a part.
    return reader.identifyNtag21x() == w3::Ntag21xKind::NTAG215 &&
           reader.readUserPages(4, data, w3::OFFLINE_WEIGHT_PREFIX_BYTES);
}
static bool weight_tag_prefix(w3::NfcHsuReader& reader, String& prefix) {
    uint8_t data[w3::OFFLINE_WEIGHT_PREFIX_BYTES];
    if (!weight_tag_prefix_raw(reader, data)) return false;
    prefix = bytes_hex(data, sizeof(data));
    return true;
}
static bool offline_weight_enqueue_current(int gross) {
    const auto& left = nfc.left().tag();
    const auto& right = nfc.right().tag();
    if (!left.present || !right.present || left.uidLength != 7 || right.uidLength != 7) return false;

    uint8_t left_prefix[w3::OFFLINE_WEIGHT_PREFIX_BYTES];
    uint8_t right_prefix[w3::OFFLINE_WEIGHT_PREFIX_BYTES];
    if (!weight_tag_prefix_raw(nfc.left(), left_prefix) ||
        !weight_tag_prefix_raw(nfc.right(), right_prefix)) return false;

    uint32_t seq = 0;
    const bool ok = offline_weight_queue.enqueue(
        left.uid, right.uid, gross, left_prefix, right_prefix, &seq
    );
    if (ok) {
        W3_LOG.printf(
            "[W3 OFFLINE] pesee memorisee seq=%lu gross=%dg pending=%u review=%u\n",
            (unsigned long)seq, gross,
            (unsigned)offline_weight_queue.pendingCount(),
            (unsigned)offline_weight_queue.reviewCount()
        );
        offline_saved_screen = true;
        offline_alert_screen = false;
        offline_saved_gross_g = gross;
        lvgl_port_lock(-1);
        w3v03_ui_set_offline_count((int)offline_weight_queue.pendingCount(),
                                   (int)offline_weight_queue.reviewCount());
        w3v03_ui_show_offline_saved(
            gross,
            (int)offline_weight_queue.pendingCount(),
            (int)offline_weight_queue.reviewCount(),
            false,
            nfc_dirty_total
        );
        lvgl_port_unlock();
    }
    return ok;
}
// Pas de replay HTTP a partir du cache NVS : la file est consultative.
// Retour du Bridge -> nouvelle pesee physique + confirmation Bambuddy
// puis verification des deux tags, seulement ensuite purge de la trace.
struct W3WeightSyncState {
    String pair, event_id, measure_payload;
    int candidate_g = 0, sent_g = -10000;
    uint32_t stable_since_ms = 0, retry_ms = 0, last_sent_ms = 0;
    bool measured = false, left_done = false, right_done = false;
    bool refused = false, queued_offline = false;
    // Reponses "pending=false" bornees par tag : jamais de succes invente.
    uint8_t no_job_left = 0, no_job_right = 0;
};
static W3WeightSyncState weight_sync;
// P4: snapshot de securite: un retour reseau ne s'applique qu'au meme
// evenement et a la meme paire NFC encore physiquement presente.
static bool w3_weight_batch_supported = false; // P20R : retour parcours M sequentiel, ACK individuels
static uint32_t w3_weight_ack_retry_after = 0;
static uint32_t weight_boot_nonce = 0, weight_event_seq = 0;
// WYLYN3D_NDEF_WEIGHT_HMI_V1
//
// Applique, lorsqu'il est fourni par le Bridge, le petit patch NDEF
// contenant le poids restant lisible par un telephone.
//
// Compatibilite :
// - ancien Bridge sans champs ndef_* => aucune action ;
// - nouveau Bridge => ecriture + verification avant le bloc W3W1.
static bool weight_apply_optional_ndef_patch(
    const String& response,
    w3::NfcHsuReader& reader
) {
    const int writeBytes =
        extract_json_int(
            response,
            "ndef_write_bytes"
        );

    // Champ absent ou aucune modification necessaire.
    if (writeBytes <= 0) {
        return true;
    }

    const int startPage =
        extract_json_int(
            response,
            "ndef_write_start_page"
        );

    const int endPage =
        extract_json_int(
            response,
            "ndef_write_end_page"
        );

    const String writeHex =
        extract_json_string(
            response,
            "ndef_write_user_data_hex"
        );

    if (
        startPage < 4 ||
        endPage < startPage ||
        endPage > 111 ||
        writeBytes > 432 ||
        (writeBytes % 4) != 0 ||
        endPage !=
            startPage
            + (writeBytes / 4)
            - 1 ||
        writeHex.length() !=
            static_cast<size_t>(
                writeBytes
            ) * 2
    ) {
        W3_LOG.printf(
            "[W3 NFC-WEIGHT] patch NDEF invalide pages=%d..%d bytes=%d hex=%u\n",
            startPage,
            endPage,
            writeBytes,
            static_cast<unsigned>(
                writeHex.length()
            )
        );

        return false;
    }

    uint8_t* target =
        static_cast<uint8_t*>(
            malloc(
                static_cast<size_t>(
                    writeBytes
                )
            )
        );

    uint8_t* current =
        static_cast<uint8_t*>(
            malloc(
                static_cast<size_t>(
                    writeBytes
                )
            )
        );

    if (!target || !current) {
        if (target) free(target);
        if (current) free(current);

        W3_LOG.println(
            "[W3 NFC-WEIGHT] allocation patch NDEF impossible"
        );

        return false;
    }

    if (
        !nfc_hex_decode(
            writeHex,
            target,
            static_cast<size_t>(
                writeBytes
            )
        )
    ) {
        free(target);
        free(current);

        W3_LOG.println(
            "[W3 NFC-WEIGHT] hex patch NDEF invalide"
        );

        return false;
    }

    bool ok =
        reader.readUserPages(
            static_cast<uint8_t>(
                startPage
            ),
            current,
            static_cast<size_t>(
                writeBytes
            )
        );

    if (
        ok &&
        memcmp(
            current,
            target,
            static_cast<size_t>(
                writeBytes
            )
        ) != 0
    ) {
        ok =
            reader.writeUserPages(
                static_cast<uint8_t>(
                    startPage
                ),
                target,
                static_cast<size_t>(
                    writeBytes
                )
            );

        if (ok) {
            ok =
                reader.verifyUserPages(
                    static_cast<uint8_t>(
                        startPage
                    ),
                    target,
                    static_cast<size_t>(
                        writeBytes
                    )
                );
        }
    }

    free(target);
    free(current);

    W3_LOG.printf(
        "[W3 NFC-WEIGHT] NDEF pages=%d..%d bytes=%d %s\n",
        startPage,
        endPage,
        writeBytes,
        ok ? "OK" : "FAIL"
    );

    return ok;
}

static bool weight_write_one(const char* side, w3::NfcHsuReader& reader, bool& done) {
    if (done) return true;
    const uint32_t t_total = millis();
    const auto& tag = reader.tag();
    String prefix;
    if (!weight_tag_prefix(reader, prefix)) return false;
    String payload = "{\"side\":\"" + String(side) + "\",\"uid\":\"" + nfc_uid_string(tag.uid, tag.uidLength);
    payload += "\",\"tag_user_data_hex\":\"" + prefix + "\"}";
    String response;
    const uint32_t t_job = millis();
    int code = station_request("/api/station/nfc/weight-job", payload, response);
    const uint32_t job_ms = millis() - t_job;
    if (code >= 400 && code < 500 && code != 408 && code != 429) { weight_sync.refused = true; weight_notice("Poids a resynchroniser : verifiez les tags et le Bridge."); return false; }
    bool found = false;
    const bool pending = code == 200 &&
        extract_json_bool(response, "pending", &found);
    if (!pending || !found) {
        W3_LOG.printf("[W3 REAL-SYNC] TAG %s weight-job HTTP=%d pending=%s champ_present=%s body=%.180s\n",
                      side, code, pending ? "oui" : "non",
                      found ? "oui" : "non", response.c_str());
        if (code == 200) {
            // "Aucun job" ne signifie pas "les deux tags sont verifies".
            // Le Bridge peut etre encore en train de preparer la revision.
            // Reessayer brièvement, puis s'arreter proprement et montrer
            // le blocage plutot que boucler indefiniment toutes les 5 s.
            uint8_t& misses = strcmp(side, "left") == 0
                ? weight_sync.no_job_left : weight_sync.no_job_right;
            if (++misses >= 3) {
                weight_sync.refused = true;
                W3_LOG.printf("[W3 AUTO] STOP NFC job absent side=%s apres %u essais, aucune verification pretendue\n",
                              side, (unsigned)misses);
                weight_notice("Bridge sans travail NFC confirme : retirer et reposer la bobine.");
            } else {
                weight_sync.retry_ms = millis() + 650UL;
            }
        }
        return false;
    }
    W3_LOG.printf("[W3 REAL-SYNC] TAG %s weight-job pending=oui\n", side);
    const int page = extract_json_int(response, "write_start_page");
    const int revision = extract_json_int(response, "revision");
    uint8_t target[32], current[32];
    if ((page != 112 && page != 120) || revision <= 0 || extract_json_int(response, "write_bytes") != 32 ||
        extract_json_int(response, "write_end_page") != page + 7 ||
        !nfc_hex_decode(extract_json_string(response, "write_user_data_hex"), target, sizeof(target))) return false;
    // Le texte NDEF lisible par telephone doit etre physiquement
    // ecrit et verifie AVANT de valider le bloc technique W3W1.
    const uint32_t t_ndef = millis();
    if (!weight_apply_optional_ndef_patch(response, reader)) return false;
    const uint32_t ndef_ms = millis() - t_ndef;

    const uint32_t t_physical = millis();
    if (!reader.readUserPages(page, current, sizeof(current))) return false;
    if (memcmp(current, target, sizeof(target)) != 0) {
        if (!reader.writeUserPages(page, target, sizeof(target)) || !reader.verifyUserPages(page, target, sizeof(target))) return false;
    }
    const uint32_t physical_ms = millis() - t_physical;
    // Une page deja identique est une preuve de relecture, sans re-ecriture.
    payload = "{\"side\":\"" + String(side) + "\",\"uid\":\"" + nfc_uid_string(tag.uid, tag.uidLength);
    payload += "\",\"revision\":" + String(revision) + ",\"success\":true}";
    const uint32_t t_ack = millis();
    code = station_request("/api/station/nfc/weight-result", payload, response);
    const uint32_t ack_ms = millis() - t_ack;
    if (code >= 400 && code < 500 && code != 408 && code != 429) { weight_sync.refused = true; weight_notice("Poids a resynchroniser : verifiez les tags et le Bridge."); return false; }
    bool ack_found = false;
    done = code == 200 && extract_json_bool(response, "ack", &ack_found) && ack_found;
    W3_LOG.printf("[W3 REAL-SYNC] TAG %s weight-result HTTP=%d ack=%s rev=%d\n",
        side, code, done ? "true" : "false", revision);
    W3_LOG.printf("[W3 PERF] TAG %s job=%lums ndef=%lums physical=%lums ack=%lums total=%lums\n",
        side, (unsigned long)job_ms, (unsigned long)ndef_ms,
        (unsigned long)physical_ms, (unsigned long)ack_ms,
        (unsigned long)(millis() - t_total));
    // P20R1 : restauration du bip fin de pesee sur le parcours M sequentiel.
    // L'ACK LEFT a deja ete confirme et l'ACK RIGHT vient d'etre recu.
    // La creation/refill garde son propre bip de finalisation (pas de doublon).
    if (done && strcmp(side, "right") == 0 && weight_sync.left_done &&
        w3_u177_auto_authorized && w3_u177_auto_spool_id > 0 &&
        !w3_u177_manual_weight_finalizing()) {
        w3_audio_weigh_success_signal(w3_u177_auto_spool_id, (uint32_t)revision, false);
    }
    return done;
}

// P10: un seul HTTPS pour l'accord Bambuddy et la preparation des deux jobs.
// Le plan retourne par le Bridge est consomme uniquement si la paire physique
// ET l'event_id immuable concordent. Jamais de plan hors session.
static bool w3_p10_combined_available = false; // P20R : bypass route combinee P10, retour /weight
static String w3_p10_cached_plan;
static String w3_p10_cached_event;
static String w3_p10_cached_pair;
static void w3_p10_clear_plan() {
    w3_p10_cached_plan = "";
    w3_p10_cached_event = "";
    w3_p10_cached_pair = "";
}

// ---- FIX-N-RF1: authoritative jobs first, physical NFC read/write SEQUENTIAL,
// THEN enqueue an immutable server ACK. No speculative offline tag creation.
// P9: seules les verifications PHYSIQUES incompletes peuvent etre retentees
// plus vite. Les erreurs HTTP/Bridge/revisions/NVS gardent leur attente 2s.
enum class W3WeightBatchOutcome : uint8_t {Success,Retry,Unsupported,PhysicalRetry};
struct W3WeightPhysicalJob {
    w3::NfcHsuReader* reader = nullptr;
    String json;
    uint8_t expected_uid[7] = {};
    bool success = false;
    uint8_t stage = 0; // P9: 1 UID, 2 job, 3 NDEF, 4 read, 5 write, 6 verify, 7 read-back, 8 OK
    uint32_t duration_ms = 0;
};
static String w3_weight_object(const String& json, const char* key) {
    const String needle=String("\"")+key+"\"";
    int p=json.indexOf(needle);
    if(p<0 || (p=json.indexOf(':',p))<0) return "";
    do {++p;} while(p<(int)json.length() && (json[p]==' ' || json[p]=='\t'));
    if(p>=(int)json.length() || json[p]!='{')return "";
    const int start=p;
    int depth=0;bool quoted=false,esc=false;
    for(;p<(int)json.length();++p){
        const char ch=json[p];
        if(quoted){if(!esc && ch=='"')quoted=false;
            if(!esc && ch=='\\')esc=true; else esc=false;
            continue;}
        if(ch=='"'){quoted=true;continue;}
        if(ch=='{')++depth;
        if(ch=='}' && --depth==0)return json.substring(start,p+1);
    }
    return "";
}
static void w3_weight_physical_execute(W3WeightPhysicalJob &job) {
    const uint32_t started=millis();
    job.success=false;
    job.stage=1;
    if(!job.reader)return;
    auto& reader=*job.reader;
    const auto& tag=reader.tag();
    if(!tag.present || tag.uidLength!=7 || memcmp(tag.uid,job.expected_uid,7)!=0)return;
    job.stage=2;
    const int page=extract_json_int(job.json,"write_start_page");
    const int rev=extract_json_int(job.json,"revision");
    uint8_t target[32]={},current[32]={};
    if((page!=112 && page!=120) || rev<=0 ||
       extract_json_int(job.json,"write_bytes")!=32 ||
       extract_json_int(job.json,"write_end_page")!=page+7 ||
       !nfc_hex_decode(extract_json_string(job.json,"write_user_data_hex"),target,sizeof(target)))return;
    // Les controles physiques sont IDENTIQUES a P8C. Stage est un diagnostic seulement.
    job.stage=3;
    if(!weight_apply_optional_ndef_patch(job.json,reader))return;
    job.stage=4;
    if(!reader.readUserPages((uint8_t)page,current,sizeof(current)))return;
    if(memcmp(current,target,sizeof(current))!=0){
        job.stage=5;
        if(!reader.writeUserPages((uint8_t)page,target,sizeof(target)))return;
        job.stage=6;
        if(!reader.verifyUserPages((uint8_t)page,target,sizeof(target)))return;
    }
    job.stage=7;
    if(!reader.readUserPages((uint8_t)page,current,sizeof(current)) ||
       memcmp(current,target,sizeof(current))!=0)return;
    job.success=true;
    job.stage=8;
    job.duration_ms=millis()-started;
}
static W3WeightBatchOutcome weight_write_pair_batched() {
    const auto& lt=nfc.left().tag();const auto& rt=nfc.right().tag();
    if(!lt.present || !rt.present || lt.uidLength!=7 || rt.uidLength!=7)
        return W3WeightBatchOutcome::Retry;
    String left_prefix,right_prefix;
    if(!weight_tag_prefix(nfc.left(),left_prefix)||!weight_tag_prefix(nfc.right(),right_prefix))
        return W3WeightBatchOutcome::Retry;
    String payload="{\"left\":{\"uid\":\""+nfc_uid_string(lt.uid,7)+
        "\",\"tag_user_data_hex\":\""+left_prefix+"\"},\"right\":{\"uid\":\""+
        nfc_uid_string(rt.uid,7)+"\",\"tag_user_data_hex\":\""+right_prefix+"\"}}";
    String response;
    const uint32_t start=millis();
    bool cached = false;
    int status = -1;
    if (w3_p10_cached_plan.length()) {
        if (weight_sync.measured &&
            w3_p10_cached_event == weight_sync.event_id &&
            w3_p10_cached_pair == station_pair_key()) {
            // Le cache ne constitue pas une autorisation : les controles
            // spool/revision/NVS/NTAG/READBACK plus bas restent obligatoires.
            response = w3_p10_cached_plan;
            status = 200;
            cached = true;
        } else {
            W3_LOG.println("[W3 P10] cache ecarte : event/paire differents");
        }
        w3_p10_clear_plan();
    }
    if (!cached)
        status=station_request("/api/station/nfc/weight-jobs-batch",payload,response);
    const uint32_t plan_ms=millis()-start;
    W3_LOG.printf("[W3 BENCH-P10] plan source=%s HTTP=%d duration=%lums\n",
                  cached?"bridge-combine":"legacy",status,(unsigned long)plan_ms);
    W3_LOG.printf("[W3 BENCH-P9] plan HTTP=%d duration=%lums\n",status,(unsigned long)plan_ms);
    if(status==404) {
        w3_weight_batch_supported=false;
        W3_LOG.println("[W3 NFC-N] Bridge ancien : fallback LEFT/RIGHT sequentiel M");
        return W3WeightBatchOutcome::Unsupported;
    }
    if(status!=200) {
        if(status>=400 && status<500 && status!=408 && status!=429) {
            weight_sync.refused=true;
            weight_notice("Bridge refuse les jobs NFC : aucune gravure effectuee.");
        }
        W3_LOG.printf("[W3 NFC-N] plan double HTTP=%d (no write)\n",status);
        return W3WeightBatchOutcome::Retry;
    }
    const String left_json=w3_weight_object(response,"left");
    const String right_json=w3_weight_object(response,"right");
    const int spool=extract_json_int(response,"spool_id");
    const int revision=extract_json_int(response,"revision");
    bool fl=false,fr=false;
    if(!left_json.length() || !right_json.length() || spool<=0 || revision<=0 ||
       !extract_json_bool(left_json,"pending",&fl) || !fl ||
       !extract_json_bool(right_json,"pending",&fr) || !fr ||
       extract_json_int(left_json,"revision")!=revision ||
       extract_json_int(right_json,"revision")!=revision ||
       extract_json_int(left_json,"spool_id")!=spool ||
       extract_json_int(right_json,"spool_id")!=spool) {
        weight_sync.refused=true;
        weight_notice("Preparation incoherente des deux tags : aucun NFC modifie.");
        return W3WeightBatchOutcome::Retry;
    }
    const int wanted_spool = w3_u177_manual_weight_finalizing()
        ? nfc_session_spool_id : w3_u177_auto_spool_id;
    if(wanted_spool<=0 || spool!=wanted_spool) {
        weight_sync.refused=true;
        W3_LOG.printf("[W3 NFC-N] REFUS spool job=%d identifie=%d\n",spool,wanted_spool);
        return W3WeightBatchOutcome::Retry;
    }
    if(!weight_ack_queue.canAccept(spool,(uint32_t)revision,lt.uid,rt.uid)) {
        weight_sync.refused=true;
        weight_notice("File NVS ACK pleine ou indisponible : aucune gravure lancee.");
        W3_LOG.printf("[W3 NFC-N] ABORT BEFORE WRITE spool=%d rev=%d ACK NVS unavailable\n",spool,revision);
        return W3WeightBatchOutcome::Retry;
    }
    W3WeightPhysicalJob ljob,rjob;
    ljob.reader=&nfc.left();ljob.json=left_json;memcpy(ljob.expected_uid,lt.uid,7);
    rjob.reader=&nfc.right();rjob.json=right_json;memcpy(rjob.expected_uid,rt.uid,7);
    const uint32_t physical_start=millis();
    // FIX-N-RF1: the second historical concurrent NFC route must be serialized.
    // No other task may communicate with PN532 while RF ownership is active.
    if (!nfc.rfHealthy()) return W3WeightBatchOutcome::PhysicalRetry;
    w3_weight_physical_execute(ljob);
    if (!nfc.rfHealthy()) return W3WeightBatchOutcome::PhysicalRetry;
    w3_weight_physical_execute(rjob);
    W3_LOG.println("[W3 NFC-RF] WEIGHT PHYSICAL SEQUENTIAL LEFT -> RIGHT");
    const uint32_t physical_ms=millis()-physical_start;
    if(!ljob.success || !rjob.success) {
        W3_LOG.printf("[W3 NFC-N] VERIFICATION INCOMPLETE L=%d R=%d (NVS ACK NOT WRITTEN)\n",
            ljob.success,rjob.success);
        W3_LOG.printf("[W3 BENCH-P9] NFC incomplete Lstage=%u Rstage=%u physical=%lums (reessai local accelere)\n",
            (unsigned)ljob.stage,(unsigned)rjob.stage,(unsigned long)physical_ms);
        weight_notice("Ecriture NFC incomplete : garder ou reposer les deux tags.");
        // Les UID devront TOUJOURS etre presents et ceux de la paire autorisee
        // au prochain appel; un retrait empeche toute ecriture.
        return W3WeightBatchOutcome::PhysicalRetry;
    }
    // Critical durability point: do not let the user remove both verified
    // tags and lose their confirmation if a reboot/network failure occurs.
    if(!weight_ack_queue.add(spool,(uint32_t)revision,ljob.expected_uid,rjob.expected_uid)) {
        weight_sync.refused=true;
        W3_LOG.printf("[W3 NFC-N] ERREUR file ACK NVS pleine/ecriture fail spool=%d rev=%d\n",spool,revision);
        weight_notice("ACK NFC non sauvegarde. Gardez les tags et liberez la file NVS.");
        return W3WeightBatchOutcome::Retry;
    }
    W3_LOG.printf("[W3 NFC-N] PHYSICAL VERIFIED BOTH L=%lums R=%lums total=%lums plan=%lums spool=%d rev=%d\n",
        (unsigned long)ljob.duration_ms,(unsigned long)rjob.duration_ms,
        (unsigned long)physical_ms,(unsigned long)plan_ms,spool,revision);
    W3_LOG.printf("[W3 NFC-ACK] NVS persisted spool=%d rev=%d pending=%u; HTTP after unload\n",
        spool,revision,(unsigned)weight_ack_queue.pending());
    // P7: seulement pesage silencieux. Les creations/recharges restent
    // gerees par leur session NFC specifique et leur logique sonore existante.
    if (w3_u177_auto_authorized &&
        w3_u177_auto_spool_id == spool &&
        !w3_u177_manual_weight_finalizing())
        w3_audio_weigh_success_signal(spool, (uint32_t)revision, true);
    return W3WeightBatchOutcome::Success;
}
static void weight_ack_retry_service() {
    if(!wifi_ok || !bridge_ok || !due_ms(w3_weight_ack_retry_after))return;
    // Queue is drained only if the entire station is idle and the two PN532
    // show no tag, so repetitive weighing never waits for an ACK here.
    const auto &v=scale.state();
    if(!v.online || !v.valid || v.fault || !v.stable ||
       fabsf(v.weight_g)>=25.0f ||
       nfc.left().tag().present || nfc.right().tag().present ||
       w3_u177_auto_started || nfc_session_owned || nfc_maintenance_scan_active ||
       dual_pending || demo_state!=D_HOME)return;
    w3::WeightAckRecord job{};
    if(!weight_ack_queue.peek(job))return;
    w3_weight_ack_retry_after=millis()+3000UL;
    const String lu=nfc_uid_string(job.left_uid,7);
    const String ru=nfc_uid_string(job.right_uid,7);
    String payload="{\"left\":{\"side\":\"left\",\"uid\":\""+lu+
        "\",\"revision\":"+String(job.revision)+",\"success\":true},"+
        "\"right\":{\"side\":\"right\",\"uid\":\""+ru+
        "\",\"revision\":"+String(job.revision)+",\"success\":true}}";
    String reply;
    const int code=station_request("/api/station/nfc/weight-results-batch",payload,reply);
    bool known=false;
    const bool ack=code==200 && extract_json_bool(reply,"ack",&known) && known &&
        extract_json_int(reply,"revision")==static_cast<int>(job.revision) &&
        extract_json_int(reply,"spool_id")==job.spool_id;
    if(ack){
        if(weight_ack_queue.erase(job.seq)) {
            W3_LOG.printf("[W3 NFC-ACK] Bridge verified spool=%ld rev=%lu pending=%u\n",
                static_cast<long>(job.spool_id),(unsigned long)job.revision,(unsigned)weight_ack_queue.pending());
            // The old NFC-DIRTY page can have cached the very revision we
            // have just acknowledged from the NVS queue. Never leave it
            // selected, or it may try to write an already verified revision.
            const bool selected_matches = nfc_dirty_screen &&
                nfc_dirty_selected_index >= 0 &&
                nfc_dirty_selected_index < nfc_dirty_count &&
                nfc_dirty_items[nfc_dirty_selected_index].spool_id == job.spool_id &&
                nfc_dirty_items[nfc_dirty_selected_index].revision == (int)job.revision;
            if (selected_matches) {
                nfc_dirty_selected_index=-1;
                nfc_dirty_left_done=false;
                nfc_dirty_right_done=false;
                nfc_dirty_refused=false;
                nfc_dirty_success_until_ms=0;
                nfc_manual_until_ms=0;
                W3_LOG.printf("[W3 NFC-DIRTY] selection perimee soldee par ACK rev=%lu\n",
                              (unsigned long)job.revision);
            }
            // Only refresh a visible dirty selection after releasing it;
            // otherwise the returned list could reorder its selected index.
            if (selected_matches || (nfc_dirty_total>0 && nfc_dirty_selected_index<0)) {
                nfc_dirty_refresh(true);
                if (selected_matches) {
                    if (nfc_dirty_total>0) {
                        nfc_dirty_screen=true;
                        nfc_dirty_show_list();
                    } else {
                        nfc_dirty_screen=false;
                        ui_stage(W3V03_STAGE_HOME);
                        ui_bridge_session(dual_status_known, dual_pending, dual_spool_id);
                    }
                }
            }
        } else W3_LOG.println("[W3 NFC-ACK] ACK OK mais suppression NVS impossible : reessai idempotent");
    }else if(code==409 || code==400 || code==422){
        W3_LOG.printf("[W3 NFC-ACK] REVIEW spool=%ld rev=%lu HTTP=%d body=%.150s\n",
            static_cast<long>(job.spool_id),(unsigned long)job.revision,code,reply.c_str());
        if(!weight_ack_queue.review(job.seq))W3_LOG.println("[W3 NFC-ACK] ERREUR NVS review");
    }else{
        W3_LOG.printf("[W3 NFC-ACK] retry spool=%ld rev=%lu HTTP=%d\n",
            static_cast<long>(job.spool_id),(unsigned long)job.revision,code);
        w3_weight_ack_retry_after=millis()+10000UL;
    }
}

static void nfc_weight_sync_service() {
    // Apres une resynchronisation NFC explicite, ne jamais retraiter la meme
    // paire tant que les deux tags n'ont pas ete reellement retires. Un delai
    // d'absence evite qu'un simple clignotement PN532/interference rearme la pesee.
    if (nfc_dirty_wait_pair_removal) {
        const bool any_present = nfc.left().tag().present || nfc.right().tag().present;
        const uint32_t now = millis();
        if (any_present) {
            nfc_dirty_pair_absent_since_ms = 0;
            return;
        }
        if (!nfc_dirty_pair_absent_since_ms) {
            nfc_dirty_pair_absent_since_ms = now;
            return;
        }
        if (now - nfc_dirty_pair_absent_since_ms < 1200) return;
        nfc_dirty_wait_pair_removal = false;
        nfc_dirty_pair_absent_since_ms = 0;
        weight_sync = W3WeightSyncState();
        weight_notice("");
        W3_LOG.println("[W3 NFC-DIRTY] tags retires -> pesee rearmee");
        return;
    }
    if (dual_pending || nfc_session_owned || nfc_dirty_selected_index >= 0) return;
    const auto& state = scale.state();
    const String pair = station_pair_key();
    if (!state.online || !state.valid || !state.tare_ok || !state.cal_ok ||
        state.fault || !state.stable || state.weight_g < 30 || !pair.length()) {
        // Ne pas perdre un event deja accepte si un PN532 clignote.
        // La transaction sera annulee seulement apres un VRAI dechargement.
        return;
    }
    const int measured_g = (int)lroundf(state.weight_g);
    const uint32_t now = millis();
#if W3_U177_ENABLE_AUTO_WRITES != 0
    const bool manual_finalization = w3_u177_manual_weight_finalizing();
    if (!manual_finalization && !w3_u177_auto_guard()) return;
    if (weight_sync.refused) return; // refus fige jusqu'au vrai retrait, sans spam
    // If an old physically verified revision of THIS spool is still queued,
    // never create a newer server revision that would stale its ACK.
    const int active_spool = manual_finalization ? nfc_session_spool_id : w3_u177_auto_spool_id;
    if (!weight_sync.measured && active_spool>0 && weight_ack_queue.hasOpenSpool(active_spool)) {
        weight_notice("NFC confirme localement, mais ACK Bridge en attente. Retirez la bobine pour vider la file.");
        return;
    }
    // Le preflight a deja valide la paire, le poids et la reponse Bridge.
    // Figement pour UN passage : identify=313 ne doit jamais devenir POST=312.
    // La mesure courante continue a servir de garde (pas d'ecriture si charge
    // modifiee de plus de 2 g AVANT le premier POST). La creation/refill garde
    // le comportement historique : poids courant, sans figement automatique.
    const int gross = manual_finalization ? measured_g : w3_u177_auto_approved_g;
    if (!manual_finalization && !weight_sync.measured &&
        abs(measured_g - gross) > 2) {
        weight_sync.refused = true;
        W3_LOG.printf("[W3 AUTO] STOP variation poids avant POST : preflight=%d actuel=%d g; retirer et reposer\n",
                      gross, measured_g);
        weight_notice("Poids modifie depuis identification : retirer et reposer la bobine.");
        return;
    }
#else
    const int gross = measured_g;
#endif
#if W3_U177_ENABLE_AUTO_WRITES != 0
    if (!manual_finalization && w3_u177_auto_weight_event_id.length() &&
        weight_sync.measure_payload.length() &&
        weight_sync.event_id != w3_u177_auto_weight_event_id) {
        weight_sync.refused = true;
        W3_LOG.println("[W3 AUTO] REFUS : nouveau event_id apres tentative, aucun deuxieme enregistrement");
        return;
    }
#endif
    if (pair != weight_sync.pair) {
        weight_sync = W3WeightSyncState(); weight_sync.pair = pair;
        weight_sync.candidate_g = gross; weight_sync.stable_since_ms = now;
    }
    if (abs(gross - weight_sync.candidate_g) >= 2) {
        weight_sync.candidate_g = gross; weight_sync.stable_since_ms = now;
        weight_sync.queued_offline = false;
    }
    // Une creation NFC vient deja de maintenir la bobine en place pendant
    // toute l'ecriture/verification. On conserve une courte revalidation
    // apres liberation des lecteurs, sans refaire 1,5 s complets.
    const uint32_t required_stable_ms =
        nfc_session_completed ? 500UL :
#if W3_U177_ENABLE_AUTO_WRITES != 0
        (!manual_finalization && w3_u177_auto_authorized ? 0UL : 1500UL);
#else
        1500UL;
#endif
    // Pas de deuxieme attente de 1,5s en AUTO : la paire a deja passe
    // W3_U177_AUTO_PAIR_STABLE_MS, la pesée est stable et process-weigh
    // a confirmé la paire/le poids. Les controles ci-dessus restent actifs.

    if (
        weight_sync.refused ||
        now - weight_sync.stable_since_ms < required_stable_ms ||
        !due_ms(weight_sync.retry_ms)
    ) return;
    if (weight_sync.measured && weight_sync.left_done && weight_sync.right_done) {
        if (abs(gross - weight_sync.sent_g) < 2 || now - weight_sync.last_sent_ms < 10000) return;
        weight_sync.measured = false;
        weight_sync.left_done = weight_sync.right_done = false;
        weight_sync.measure_payload = "";
        weight_sync.queued_offline = false;
    }

    // Si le serveur/Bridge est indisponible, la preuve physique (UID + image
    // statique des deux tags + poids) est conservée en NVS. Elle survivra à un
    // retrait de la bobine et même à un redémarrage du S3.
    if (!wifi_ok || !bridge_ok) {
#if W3_U177_ENABLE_AUTO_WRITES != 0
        // Essai reel : NE JAMAIS enregistrer/rejouer une pesee offline.
        weight_sync.retry_ms = now + 5000;
        weight_notice("Essai reel : Bridge hors ligne, aucune mesure enregistree.");
        return;
#endif
        if (!weight_sync.queued_offline) {
            weight_sync.retry_ms = now + 5000;
            if (offline_weight_enqueue_current(gross)) {
                weight_sync.queued_offline = true;
                weight_notice("Pesee hors ligne memorisee.");
            } else if (offline_weight_queue.usedCount() >= w3::OFFLINE_WEIGHT_QUEUE_CAPACITY) {
                W3_LOG.printf("[W3 OFFLINE] memoire pleine used=%u/%u - pesee non sauvegardee\n",
                    (unsigned)offline_weight_queue.usedCount(),
                    (unsigned)w3::OFFLINE_WEIGHT_QUEUE_CAPACITY);
                weight_notice("Memoire hors ligne pleine - cette pesee n'est pas sauvegardee.");
            } else {
                weight_notice("Impossible de memoriser la pesee hors ligne.");
            }
        }
        return;
    }

    // Ne JAMAIS rejouer une ancienne pesee NVS. Une nouvelle pesee
    // revalidee physiquement se traite directement par le flux en ligne.
    // Les traces NVS du meme couple seront soldees apres Bambuddy + deux tags.
    if (!station_capabilities()) {
#if W3_U177_ENABLE_AUTO_WRITES != 0
        static uint32_t next_msg = 0;
        if (due_ms(next_msg)) {
            W3_LOG.println("[W3 AUTO] ATTENTE : Bridge capabilities 1831 indisponibles, aucun poids ecrit");
            next_msg = millis() + 10000;
        }
#endif
        return;
    }

    // P6: aucun POST asynchrone concurrent. Un event_id immuable demeure
    // dans measure_payload et sera reutilise lors des tentatives suivantes.
    weight_sync.retry_ms = now + 5000;
    if (!weight_sync.measured) {
        // Un event et un contenu immuables, y compris apres une reponse perdue.
        if (!weight_sync.measure_payload.length()) {
            String left_prefix, right_prefix;
            if (!weight_tag_prefix(nfc.left(), left_prefix) || !weight_tag_prefix(nfc.right(), right_prefix)) { weight_notice("Poids a resynchroniser : lecture des tags a reprendre."); return; }
            if (!weight_boot_nonce) weight_boot_nonce = esp_random();
            char event[80];
            snprintf(event, sizeof(event), "s3-%08lx-%08lx-%lu", (unsigned long)weight_boot_nonce,
                     (unsigned long)ESP.getEfuseMac(), (unsigned long)++weight_event_seq);
            weight_sync.event_id = event;
            weight_sync.sent_g = gross;
#if W3_U177_ENABLE_AUTO_WRITES != 0
            if (!manual_finalization) {
                W3_LOG.printf("[W3 PERF] Poids transaction fige=%d g (mesure courante=%d g)\n",
                              gross, measured_g);
            }
#endif
            weight_sync.measure_payload = station_pair_payload() + ",\"event_id\":\"" + weight_sync.event_id;
            weight_sync.measure_payload += "\",\"gross_weight_g\":" + String(gross) + ",\"stable\":true";
            weight_sync.measure_payload += ",\"left_tag_image_hex\":\"" + left_prefix + "\",\"right_tag_image_hex\":\"" + right_prefix + "\"}";
        }
#if W3_U177_ENABLE_AUTO_WRITES != 0
        if (!manual_finalization) {
            if (w3_u177_auto_weight_event_id.length() &&
                weight_sync.event_id != w3_u177_auto_weight_event_id) {
                weight_sync.refused = true;
                W3_LOG.println("[W3 AUTO] BLOQUE : event_id different, nouvel envoi interdit");
                return;
            }
            if (!w3_u177_auto_weight_event_id.length())
                w3_u177_auto_weight_event_id = weight_sync.event_id;
        }
        // P4 : le journal est emis a l'envoi asynchrone, pas a chaque
        // tour de boucle pendant l'attente HTTP (sinon saturation serie).
#endif
        // P6: transport fiable P3/P5 foreground unique. Le Bridge Debian
        // traite Bambuddy et l'autorisation ; aucun second worker TLS n'est
        // lance sur le S3, evitant un refus TLS puis un fallback superflu.
        // Un seul event_id et les deux images immuables, meme apres un retry.
        if (w3_bg_active()) return; // laisser terminer le worker de repos
        String response;
        const uint32_t start_post_ms=millis();
        // Le nouveau Bridge peut retourner directement les deux jobs NFC,
        // avec les MEMES verifications internes que les anciennes routes.
        // En 404/405 seulement, retour immediat a l'API P9A.
        // Autres erreurs: ne pas risquer deux mutations paralleles Bambuddy.
        bool combined_used = w3_p10_combined_available && !manual_finalization;
        int code = -1;
        if (combined_used) {
            code=station_request("/api/station/nfc/weight-commit-plan",
                                 weight_sync.measure_payload,response,false,5500);
            if (code==404 || code==405) {
                w3_p10_combined_available=false;
                combined_used=false;
                W3_LOG.println("[W3 P10] Bridge sans API combinee: fallback P9A");
            }
        }
        if (!combined_used)
            code=station_request("/api/station/nfc/weight",
                                 weight_sync.measure_payload,response);
        const uint32_t duration=millis()-start_post_ms;
        W3_LOG.printf("[W3 BENCH-P10] commit+plan HTTP=%d elapsed=%lums mode=%s\n",
                      code,(unsigned long)duration,combined_used?"combine":"P9A");
        W3_LOG.printf("[W3 BENCH-P6] Bambuddy Bridge HTTP=%d duree=%lums mode=unique\n",
                      code,(unsigned long)duration);
        bool ack_found = false, synced_found = false;
        const bool bridge_ack = code == 200 &&
            extract_json_bool(response, "bridge_ack", &ack_found) && ack_found;
        const bool bambuddy_synced = code == 200 &&
            extract_json_bool(response, "bambuddy_synced", &synced_found) && synced_found;
        weight_sync.measured = bridge_ack && bambuddy_synced;
        w3_p10_clear_plan();
        if (combined_used && weight_sync.measured) {
            const String left_job=w3_weight_object(response,"left");
            const String right_job=w3_weight_object(response,"right");
            const int returned_spool=extract_json_int(response,"spool_id");
            const int returned_rev=extract_json_int(response,"revision");
            bool left_pending_found=false,right_pending_found=false;
            const bool valid_jobs=left_job.length() && right_job.length() &&
                returned_spool>0 && returned_spool==w3_u177_auto_spool_id &&
                returned_rev>0 &&
                extract_json_int(left_job,"spool_id")==returned_spool &&
                extract_json_int(right_job,"spool_id")==returned_spool &&
                extract_json_int(left_job,"revision")==returned_rev &&
                extract_json_int(right_job,"revision")==returned_rev &&
                extract_json_bool(left_job,"pending",&left_pending_found) && left_pending_found &&
                extract_json_bool(right_job,"pending",&right_pending_found) && right_pending_found;
            if (valid_jobs) {
                w3_p10_cached_plan=response;
                w3_p10_cached_event=weight_sync.event_id;
                w3_p10_cached_pair=station_pair_key();
                W3_LOG.printf("[W3 BENCH-P10] jobs precharges spool=%d rev=%d\n",
                              returned_spool,returned_rev);
            } else {
                // Repli sûr : l'accord Bambuddy reste valable mais les jobs
                // seront recuperes via l'ancienne route avant toute gravure.
                W3_LOG.println("[W3 P10] jobs incomplets: relecture legacy requise");
            }
        }
        W3_LOG.printf("[W3 REAL-SYNC] HTTP=%d bridge_ack=%s bambuddy_synced=%s : %s\n",
            code, bridge_ack ? "true" : "false",
            bambuddy_synced ? "true" : "false",
            weight_sync.measured ? "BAMBUDDY OK -> tags autorises" : "PAS DE VALIDATION -> tags interdits");
        if (code >= 400 && code < 500 && code != 408 && code != 429) {
            weight_sync.refused = true;
            W3_LOG.printf("[W3 REAL-SYNC] REFUS Bridge HTTP=%d body=%.300s\n", code, response.c_str());
            weight_notice("Bridge refuse la pesee. Aucun NTAG modifie.");
            return;
        }
#if W3_U177_ENABLE_AUTO_WRITES != 0
        if (code == 200 && !weight_sync.measured) {
            // Etat explicite non synchronise : ne pas re-envoyer en boucle.
            weight_sync.refused = true;
            W3_LOG.printf("[W3 AUTO] STOP Bambuddy non acquitte; body=%.300s\n", response.c_str());
            weight_notice("Bambuddy NON synchronise : aucun tag modifie.");
            return;
        }
#endif
        if (weight_sync.measured) {
            weight_sync.last_sent_ms=now;
            // HTTPClient et la pile TLS sont deja detruits en sortant de
            // station_request(). Courte respiration NFC; pas de 900ms fixe.
            weight_sync.retry_ms=millis()+150UL;
        } else {
            weight_sync.retry_ms=millis()+(code<0 ? 1400UL : 5000UL);
            weight_notice("Pesee conservee si recue par le Bridge : Bambuddy en attente.");
        }
        return;
    }
    // FIX-N-RF1: 2 jobs in ONE request; physical LEFT then RIGHT with
    // exclusive RF ownership; durable NVS ACK only after both verified.
    // If the installed Bridge is older (404), use the original proven M flow.
    if (w3_weight_batch_supported && !weight_sync.left_done && !weight_sync.right_done) {
        const W3WeightBatchOutcome outcome = weight_write_pair_batched();
        if (outcome == W3WeightBatchOutcome::Success) {
            weight_sync.left_done = weight_sync.right_done = true;
            weight_sync.retry_ms = millis() + 100;
        } else if (outcome == W3WeightBatchOutcome::PhysicalRetry) {
            // P9: echec physique seulement. La paire et le Bridge seront
            // revalides par nfc_weight_sync_service() au tour suivant.
            weight_sync.retry_ms = millis() + 650UL;
            W3_LOG.println("[W3 BENCH-P9] NFC physical retry=650ms (Bridge/NVS safety unchanged)");
            return;
        } else if (outcome == W3WeightBatchOutcome::Retry) {
            weight_sync.retry_ms = millis() + 2000UL;
            return;
        }
        // Unsupported: fall back to the sequential legacy endpoints below.
    }
    // Proven fallback for pre-N Bridges; 2 individually verified ACKs.
    if (!weight_sync.left_done) {
        weight_write_one(
            "left",
            nfc.left(),
            weight_sync.left_done
        );

        if (weight_sync.left_done) {
            weight_sync.retry_ms =
                millis() + 100;
        }
    }
    else if (!weight_sync.right_done) {
        weight_write_one(
            "right",
            nfc.right(),
            weight_sync.right_done
        );

        if (weight_sync.right_done) {
            weight_sync.retry_ms =
                millis() + 100;
        }
    }

    if (
        weight_sync.left_done &&
        weight_sync.right_done
    ) {
        if (manual_finalization) {
            // Une creation/refill validee reste verouillee jusqu'au retrait.
            // L'interface D_DONE attend aussi cet acquittement NFC complet.
            w3_u177_auto_started = true;
            w3_u177_auto_pair = pair;
            w3_u177_auto_spool_id = nfc_session_spool_id;
            w3_u177_auto_approved_g = weight_sync.sent_g;
            W3_LOG.printf("[W3 FLOW] FINAL-SUCCESS spool=%d : Bambuddy + LEFT/RIGHT lus et verifies physiquement\n",
                          nfc_session_spool_id);
        } else {
            W3_LOG.printf("[W3 AUTO] SUCCESS spool=%d : Bambuddy + LEFT/RIGHT lus et verifies physiquement; attendre retrait\n",
                          w3_u177_auto_spool_id);
            if (w3_u177_auto_fast_since_ms) {
                W3_LOG.printf("[W3 PERF] AUTO complete duration=%lums depuis identification\n",
                              (unsigned long)(millis() - w3_u177_auto_fast_since_ms));
            }
            if (nfc_scan_wake_ms) {
                W3_LOG.printf("[W3 PERF] AUTO total depuis reveil NFC=%lums\n",
                              (unsigned long)(millis() - nfc_scan_wake_ms));
            }
        }
        // AUCUN replay offline : l'operation qui vient de reussir porte
        // le poids re-mesure AUJOURD'HUI et ses deux verifications physiques.
        // Les anciens enregistrements de cette meme paire ne servent plus.
        const auto& verified_l=nfc.left().tag();
        const auto& verified_r=nfc.right().tag();
        if (verified_l.present && verified_r.present &&
            verified_l.uidLength==7 && verified_r.uidLength==7) {
            const size_t obsolete = offline_weight_queue.discardVerifiedPair(
                verified_l.uid,verified_r.uid);
            if (obsolete) {
                W3_LOG.printf("[W3 OFFLINE] %u ancienne(s) pesee(s) soldee(s) apres re-pesee+2 tags OK\n",
                    (unsigned)obsolete);
                lvgl_port_lock(-1);
                w3v03_ui_set_offline_count((int)offline_weight_queue.pendingCount(),
                                           (int)offline_weight_queue.reviewCount());
                lvgl_port_unlock();
            }
        }
        w3_u177_auto_completed = true; // passage termine jusqu'au dechargement
        w3_u177_auto_authorized = false;
        if(weight_ack_queue.pending())
            weight_notice("Tags NFC verifies localement, confirmation Bridge en attente.");
        else weight_notice("");
    }
}


static bool nfc_dirty_write_one(
    const char* side,
    w3::NfcHsuReader& reader,
    bool& done
) {
    if (done) return true;
    const auto& tag = reader.tag();
    String prefix;
    if (!tag.present || tag.uidLength != 7 || !weight_tag_prefix(reader, prefix)) return false;

    String payload = "{\"side\":\"" + String(side) + "\",\"uid\":\"" + nfc_uid_string(tag.uid, tag.uidLength);
    payload += "\",\"tag_user_data_hex\":\"" + prefix + "\"}";
    String response;
    int code = station_request("/api/station/nfc/weight-job", payload, response);
    if (code >= 400 && code < 500 && code != 408 && code != 429) {
        nfc_dirty_refused = true;
        nfc_dirty_render_selected("Bridge refuse ce tag. Verifiez que la bonne bobine est presente.");
        return false;
    }
    bool found = false;
    if (code != 200 || !extract_json_bool(response, "pending", &found) || !found) return false;

    const int page = extract_json_int(response, "write_start_page");
    const int revision = extract_json_int(response, "revision");
    uint8_t target[32], current[32];
    if ((page != 112 && page != 120) || revision <= 0 ||
        extract_json_int(response, "write_bytes") != 32 ||
        extract_json_int(response, "write_end_page") != page + 7 ||
        !nfc_hex_decode(extract_json_string(response, "write_user_data_hex"), target, sizeof(target))) return false;

    // Le texte NDEF lisible par telephone doit etre physiquement
    // ecrit et verifie AVANT de valider le bloc technique W3W1.
    if (!weight_apply_optional_ndef_patch(response, reader)) return false;

    if (!reader.readUserPages(page, current, sizeof(current))) return false;
    if (memcmp(current, target, sizeof(target)) != 0) {
        if (!reader.writeUserPages(page, target, sizeof(target)) ||
            !reader.verifyUserPages(page, target, sizeof(target))) return false;
    }

    payload = "{\"side\":\"" + String(side) + "\",\"uid\":\"" + nfc_uid_string(tag.uid, tag.uidLength);
    payload += "\",\"revision\":" + String(revision) + ",\"success\":true}";
    code = station_request("/api/station/nfc/weight-result", payload, response);
    bool ack_found = false;
    done = code == 200 && extract_json_bool(response, "ack", &ack_found) && ack_found;
    return done;
}

static void nfc_dirty_sync_service() {
    if (!nfc_dirty_screen || nfc_dirty_selected_index < 0 ||
        nfc_dirty_selected_index >= nfc_dirty_count || nfc_dirty_refused ||
        !wifi_ok || !bridge_ok || dual_pending || nfc_session_owned) return;

    const uint32_t now = millis();
    // N2: this spool may already have two physically verified tags and an
    // ACK waiting in NVS. The legacy manual workflow must NEVER re-write
    // the tags for that same revision while waiting for the batch ACK.
    if (weight_ack_queue.hasOpenSpool(nfc_dirty_items[nfc_dirty_selected_index].spool_id)) {
        if (due_ms(nfc_dirty_retry_ms)) {
            nfc_dirty_retry_ms=now+3000UL;
            nfc_dirty_render_selected("Tags deja graves. Retirez la bobine et laissez le Bridge confirmer la file NVS.");
        }
        return;
    }
    nfc_manual_until_ms = now + 3000;

    if (nfc_dirty_left_done && nfc_dirty_right_done && nfc_dirty_success_until_ms) {
        if (!due_ms(nfc_dirty_success_until_ms)) return;
        nfc_dirty_success_until_ms = 0;
        nfc_dirty_selected_index = -1;
        nfc_dirty_left_done = false;
        nfc_dirty_right_done = false;
        nfc_dirty_refused = false;
        nfc_dirty_screen = false;
        nfc_dirty_refresh(true);
        if (nfc_dirty_total > 0) {
            nfc_dirty_screen = true;
            nfc_dirty_show_list();
            W3_LOG.printf("[W3 NFC-DIRTY] retour liste, reste=%d\n", nfc_dirty_total);
        } else {
            ui_stage(W3V03_STAGE_HOME);
            ui_bridge_session(dual_status_known, dual_pending, dual_spool_id);
            W3_LOG.println("[W3 NFC-DIRTY] tout synchronise -> accueil");
        }
        return;
    }

    if (!due_ms(nfc_dirty_retry_ms)) return;

    const auto& item = nfc_dirty_items[nfc_dirty_selected_index];
    const String current_pair = station_pair_key();
    if (!current_pair.length()) return;

    String current_pair_compact = current_pair;
    current_pair_compact.replace(" ", "");
    String expected_pair = item.left_uid + "/" + item.right_uid;
    expected_pair.replace(" ", "");
    if (current_pair_compact != expected_pair) {
        nfc_dirty_retry_ms = now + 800;
        nfc_dirty_render_selected("Mauvaise paire NFC. Retirez ces tags et presentez ceux de la bobine choisie.");
        return;
    }

    if (!nfc_dirty_left_done || !nfc_dirty_right_done) {
        nfc_dirty_render_selected("Paire correcte. Mise a jour du bloc poids et verification physique...");
    }

    nfc_dirty_retry_ms = now + 250;
    if (!nfc_dirty_left_done) {
        nfc_dirty_write_one("left", nfc.left(), nfc_dirty_left_done);
        if (nfc_dirty_left_done) nfc_dirty_render_selected("Tag gauche synchronise. Verification du tag droit...");
        return;
    }
    if (!nfc_dirty_right_done) {
        nfc_dirty_write_one("right", nfc.right(), nfc_dirty_right_done);
        if (nfc_dirty_right_done) {
            nfc_dirty_wait_pair_removal = true;
            nfc_dirty_pair_absent_since_ms = 0;
            nfc_dirty_total = max(0, nfc_dirty_total - 1);
            lvgl_port_lock(-1);
            w3v03_ui_set_nfc_dirty_count(nfc_dirty_total);
            lvgl_port_unlock();
            nfc_dirty_render_selected("Synchronisation terminee : Bambuddy et les deux tags portent le meme poids.");
            nfc_dirty_success_until_ms = now + 1200;
            W3_LOG.printf("[W3 NFC-DIRTY] spool=%d synchronise\n", item.spool_id);
        }
        return;
    }
}
