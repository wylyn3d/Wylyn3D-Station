#include "w3_tls_trust_store.h"
#include <Preferences.h>

namespace {
// Charge dans setup(), AVANT toute tache Wi-Fi/TLS : evite les courses
// sur String dans le worker catalogue, les requetes et le worker BG.
String active_ca;
bool active_loaded = false;

bool sane_certificate(const String& pem) {
    // NVS supporte au plus 4000 octets pour une string ; marge de securite.
    if (pem.length() < 100 || pem.length() > 3500) return false;
    if (!pem.startsWith("-----BEGIN CERTIFICATE-----")) return false;
    if (pem.indexOf("-----END CERTIFICATE-----") < 0) return false;
    if (pem.indexOf("PRIVATE KEY") >= 0) return false;
    // Verification de forme seulement ; verification X509 faite lors du TLS.
    for (size_t i = 0; i < pem.length(); ++i) {
        const char c = pem[i];
        if ((c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z') ||
            (c >= '0' && c <= '9') || c == '+' || c == '/' || c == '=' ||
            c == '-' || c == ' ' || c == '\r' || c == '\n') continue;
        return false;
    }
    return true;
}
} // namespace

const char* w3_tls_trust_ca_pem() {
    if (!active_loaded) {
        active_loaded = true;
        Preferences prefs;
        if (prefs.begin("w3tls", true)) {
            String candidate = prefs.getString("ca", "");
            prefs.end();
            if (sane_certificate(candidate)) active_ca = candidate;
        }
    }
    return active_ca.c_str();
}

bool w3_tls_trust_is_configured() {
    return w3_tls_trust_ca_pem()[0] != '\0';
}

bool w3_tls_trust_install_for_next_boot(const String& pem) {
    if (!sane_certificate(pem)) return false;
    Preferences prefs;
    if (!prefs.begin("w3tls", false)) return false;
    const size_t n = prefs.putString("ca", pem);
    const bool ok = (n == pem.length() && prefs.getString("ca", "") == pem);
    prefs.end();
    // NE JAMAIS muter active_ca : un worker TLS peut utiliser c_str().
    // Le nouveau certificat ne sera utilise qu'APRES redemarrage.
    return ok;
}
