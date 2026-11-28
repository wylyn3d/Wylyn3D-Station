#include "w3_station_pair_client.h"
#include "w3_bridge_runtime.h"
#include <WiFi.h>
#include <HTTPClient.h>
#include "w3_serial_http_client.h"
#include <esp_random.h>
#include <mbedtls/sha256.h>

namespace W3Pair {
namespace {
State st = IDLE;
String pending_secret;
String pending_digest;
String pending_code;
String info = "Pret a associer la station.";
unsigned long began = 0;
unsigned long last_poll = 0;
static constexpr unsigned long TTL_MS = 300000UL;
static constexpr unsigned long POLL_MS = 5000UL;

String hexify(const uint8_t* raw, size_t n) {
    static const char* hex = "0123456789abcdef";
    String out; out.reserve(n * 2);
    for (size_t i = 0; i < n; ++i) {
        out += hex[raw[i] >> 4];
        out += hex[raw[i] & 0x0f];
    }
    return out;
}

void discard_pending() {
    // La cle provisoire disparait de RAM sans modifier la NVS existante.
    pending_secret = "";
    pending_digest = "";
    pending_code = "";
    began = 0;
    last_poll = 0;
}

String payload() {
    return String("{\"code\":\"") + pending_code +
           "\",\"token_sha256\":\"" + pending_digest +
           "\",\"name\":\"Waveshare 3.5B\"}";
}

int post(const char* route, String& body) {
    if (WiFi.status() != WL_CONNECTED || !w3_bridge_configured()) return -1001;
    W3SerialHTTPClient http;
    http.setConnectTimeout(1000);
    http.setTimeout(2500);
    if (!w3_bridge_http_begin(http, w3_bridge_url(route))) return -1002;
    http.addHeader("Content-Type", "application/json");
    http.addHeader("Accept", "application/json");
    // Intentionnellement aucun Authorization: l'offre et le statut ne
    // transmettent que le code court et l'empreinte, jamais le bearer.
    const int status = http.POST(payload());
    if (status > 0) body = http.getString();
    http.end();
    return status;
}
}

bool start() {
    if (WiFi.status() != WL_CONNECTED || !w3_bridge_configured()) {
        info = "Wi-Fi et Bridge requis.";
        st = ERROR;
        return false;
    }
    discard_pending();
    uint8_t bytes[32];
    esp_fill_random(bytes, sizeof(bytes));
    pending_secret = hexify(bytes, sizeof(bytes));
    uint8_t digest[32];
    const int sha_rc = mbedtls_sha256(
        reinterpret_cast<const unsigned char*>(pending_secret.c_str()),
        pending_secret.length(), digest, 0);
    memset(bytes, 0, sizeof(bytes));
    if (sha_rc != 0) {
        discard_pending(); info="SHA256 indisponible."; st=ERROR; return false;
    }
    pending_digest = hexify(digest, sizeof(digest));
    memset(digest, 0, sizeof(digest));
    char code_buf[9] = {};
    const unsigned long number = static_cast<unsigned long>(esp_random() % 100000000UL);
    snprintf(code_buf, sizeof(code_buf), "%08lu", number);
    pending_code = code_buf;

    String body;
    const int http_status = post("/api/auth/station/pair/offer", body);
    if (http_status != 200) {
        info = http_status == -1001 ? "Bridge non disponible." :
               String("Offre refusee (HTTP ") + http_status + ").";
        discard_pending();
        st = ERROR;
        return false;
    }
    began = millis();
    last_poll = began;
    st = WAITING;
    info = "Code envoye. Confirmer dans le Web HTTPS.";
    return true;
}

bool service() {
    if (st != WAITING) return false;
    if (static_cast<unsigned long>(millis() - began) >= TTL_MS) {
        discard_pending(); st = EXPIRED; info = "Code expire. Generer un nouveau code."; return true;
    }
    if (static_cast<unsigned long>(millis() - last_poll) < POLL_MS) return false;
    last_poll = millis();
    String body;
    const int http_status = post("/api/auth/station/pair/status", body);
    if (http_status != 200) {
        // Coupure transitoire : attendre le prochain poll sans toucher au bearer.
        return false;
    }
    // Pas d'autorisation sur la simple emission du code. La reponse du Bridge
    // doit explicitement confirmer l'approbation de CETTE empreinte.
    if (body.indexOf("\"paired\":true") < 0 &&
        body.indexOf("\"paired\": true") < 0) return false;
    // Conserver l'ancien jeton NVS tant que le nouveau n'est pas verifie.
    // w3_bridge_auth_set_token() assure deja l'ecriture et la relecture.
    if (!w3_bridge_auth_set_token(pending_secret)) {
        info = "NVS non sauvegardee. Ancien jeton conserve.";
        discard_pending(); st = ERROR; return true;
    }
    // A Bridge approval alone does not authorize Backup. Optional owner-issued
    // challenge is redeemed against the independent, pinned Backup service.
    process_backup_pair_status(body.c_str());
    discard_pending();
    st = SUCCESS;
    info = "Station associee. Jeton enregistre en NVS.";
    return true;
}

void cancel() {
    discard_pending();
    st = IDLE;
    info = "Association annulee. Jeton existant conserve.";
}
State state() { return st; }
const char* code() { return pending_code.c_str(); }
const char* message() { return info.c_str(); }
bool has_existing_token() { return w3_bridge_auth_configured(); }
}
