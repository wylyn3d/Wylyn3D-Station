#pragma once
// V1.8.73 : preflight pur, utilisable depuis un test C++ sans ESP32.
// Les UID sont des representations hexadecimales compactes MAJUSCULES.
// Seules les bobines connues, actives, non externes, dont la paire ET le
// poids sont confirmes par le Bridge peuvent declencher une mise a jour.
#include <string.h>
#include <stdint.h>

// Appel repete ; la periode d'absence doit etre CONTINUE.
// Le premier timestamp non-zero est conserve jusqu'a ce que tags/poids
// ne soient plus tous deux absents ou jusqu'au rearmement.
static inline bool w3_u177_online_unload_confirmed(
    bool no_tags, bool empty, uint32_t now, uint32_t wait_ms,
    uint32_t* empty_since_ms
) {
    if (!empty_since_ms) return false;
    if (!no_tags || !empty) { *empty_since_ms = 0; return false; }
    if (*empty_since_ms == 0) { *empty_since_ms = now ? now : 1; return false; }
    return (uint32_t)(now - *empty_since_ms) >= wait_ms;
}

static inline bool w3_u177_online_valid_uid(const char* uid) {
    if (!uid || strlen(uid) != 14) return false;
    for (int i = 0; i < 14; ++i) {
        char c = uid[i];
        if (!((c >= '0' && c <= '9') || (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

static inline bool w3_u177_online_response_allowed(
    const char* action, int spool_id,
    const char* observed_left_uid, const char* observed_right_uid,
    const char* response_left_uid, const char* response_right_uid,
    int requested_g, int returned_g, int core_g, int remaining_g,
    bool active_stock, bool external_read_only, bool bool_fields_present
) {
    if (!action || spool_id <= 0 || !bool_fields_present ||
        !w3_u177_online_valid_uid(observed_left_uid) ||
        !w3_u177_online_valid_uid(observed_right_uid) ||
        !w3_u177_online_valid_uid(response_left_uid) ||
        !w3_u177_online_valid_uid(response_right_uid)) return false;
    if (strcmp(observed_left_uid, observed_right_uid) == 0 ||
        strcmp(observed_left_uid, response_left_uid) != 0 ||
        strcmp(observed_right_uid, response_right_uid) != 0 ||
        strcmp(action, "update") != 0 ||
        !active_stock || external_read_only ||
        requested_g < 30 || requested_g > 5000 ||
        returned_g < 30 || returned_g > 5000 ||
        core_g < 0 || core_g > returned_g ||
        remaining_g != returned_g - core_g) return false;
    const int diff = requested_g - returned_g;
    return diff >= -1 && diff <= 1;
}

// V1.8.74 : aiguillage explicite vers les parcours historiques.
// "create_new" ne signifie JAMAIS "ecrire des tags" : le probe READ-ONLY,
// le contrôle NTAG215 et la confirmation produit historiques restent obligatoires.
static inline bool w3_u177_online_historical_route_allowed(
    const char* action, const char* status, int spool_id,
    const char* observed_left_uid, const char* observed_right_uid,
    const char* response_left_uid, const char* response_right_uid,
    int requested_g, int returned_g,
    bool active_stock, bool external_read_only, bool bool_fields_present
) {
    if (!action || !status ||
        !w3_u177_online_valid_uid(observed_left_uid) ||
        !w3_u177_online_valid_uid(observed_right_uid) ||
        !w3_u177_online_valid_uid(response_left_uid) ||
        !w3_u177_online_valid_uid(response_right_uid) ||
        !strcmp(observed_left_uid, observed_right_uid) ||
        strcmp(observed_left_uid, response_left_uid) ||
        strcmp(observed_right_uid, response_right_uid) ||
        requested_g < 30 || requested_g > 5000 ||
        returned_g < 30 || returned_g > 5000 ||
        requested_g - returned_g > 1 || returned_g - requested_g > 1
    ) return false;
    if (!strcmp(action, "new_spool_probable_refill")) {
        return !strcmp(status, "known") && spool_id > 0 &&
               bool_fields_present && active_stock && !external_read_only;
    }
    if (!strcmp(action, "create_new")) {
        return !strcmp(status, "unknown") && spool_id <= 0;
    }
    return false;
}
