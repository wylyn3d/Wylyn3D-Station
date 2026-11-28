#include "w3_tls_serial_commands.h"
#include "w3_tls_trust_store.h"
#include <Arduino.h>
#include <mbedtls/base64.h>
#include <new>
#include <string.h>

namespace {
String encoded;
bool receiving = false;
unsigned long session_start = 0;
constexpr size_t MAX_ENCODED = 4800;
constexpr unsigned long SESSION_TIMEOUT_MS = 90000;

void reset_session() {
    encoded = "";
    receiving = false;
}
}

void w3_tls_serial_handle_command(const char* command) {
    if (!strcmp(command, "tls status")) {
        Serial.printf("[W3 TLS] CA active au demarrage : %s (jamais affichee)\n",
                      w3_tls_trust_is_configured() ? "OUI" : "NON");
        return;
    }
    if (!strcmp(command, "tls begin")) {
        reset_session();
        receiving = true;
        session_start = millis();
        Serial.println("[W3 TLS] ACK BEGIN");
        return;
    }
    if (!strcmp(command, "tls cancel")) {
        reset_session();
        Serial.println("[W3 TLS] ACK CANCEL");
        return;
    }
    if (!strncmp(command, "tls data ", 9)) {
        if (!receiving || (uint32_t)(millis() - session_start) > SESSION_TIMEOUT_MS) {
            reset_session();
            Serial.println("[W3 TLS] ERR SESSION");
            return;
        }
        const char* part = command + 9;
        const size_t amount = strlen(part);
        if (!amount || amount > 76 || encoded.length() + amount > MAX_ENCODED) {
            reset_session();
            Serial.println("[W3 TLS] ERR LONGUEUR");
            return;
        }
        for (size_t i = 0; i < amount; ++i) {
            const char c = part[i];
            if (!((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
                  (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=')) {
                reset_session();
                Serial.println("[W3 TLS] ERR ENCODAGE");
                return;
            }
        }
        encoded += part;
        Serial.println("[W3 TLS] ACK DATA");
        return;
    }
    if (!strcmp(command, "tls commit")) {
        if (!receiving || encoded.isEmpty() ||
            (uint32_t)(millis() - session_start) > SESSION_TIMEOUT_MS) {
            reset_session();
            Serial.println("[W3 TLS] ERR SESSION");
            return;
        }
        // Le decodage s'effectue uniquement en RAM, puis commit atomique NVS.
        // Pas de dump PEM ni de mot de passe sur la console.
        const size_t max_out = ((encoded.length() + 3) / 4) * 3 + 1;
        if (max_out > 3601) {
            reset_session();
            Serial.println("[W3 TLS] ERR TAILLE PEM");
            return;
        }
        char* buffer = new (std::nothrow) char[max_out];
        if (!buffer) {
            reset_session();
            Serial.println("[W3 TLS] ERR MEMOIRE");
            return;
        }
        size_t out_len = 0;
        const int error = mbedtls_base64_decode(
            reinterpret_cast<unsigned char*>(buffer), max_out - 1, &out_len,
            reinterpret_cast<const unsigned char*>(encoded.c_str()), encoded.length());
        bool ok = false;
        if (error == 0 && out_len < max_out) {
            buffer[out_len] = '\0';
            if (strlen(buffer) == out_len) {
                ok = w3_tls_trust_install_for_next_boot(String(buffer));
            }
        }
        memset(buffer, 0, max_out);
        delete[] buffer;
        reset_session();
        Serial.println(ok ? "[W3 TLS] ACK COMMIT - REDEMARRAGE REQUIS"
                          : "[W3 TLS] ERR CERTIFICAT REFUSE");
        return;
    }
    Serial.println("[W3 TLS] ERR COMMANDE");
}
