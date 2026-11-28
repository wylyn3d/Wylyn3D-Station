#include "w3_bridge_runtime.h"
#include "w3_log.h"
#include <time.h>
#include <WiFi.h>

#include <Preferences.h>
#include <HTTPClient.h>
#include "w3_tls_trust_store.h"

namespace {

static String bridge_base_url;
static bool bridge_loaded = false;

// P20 : defense en profondeur, y compris pendant le test de la configuration.
// Seule une IPv4 privee du LAN est acceptee pour le transport sans chiffrement.
static bool p20_http_private_ipv4(const String& url) {
    if (!url.startsWith("http://")) return false;
    const int start = 7;
    int end = url.indexOf('/', start);
    if (end < 0) end = (int)url.length();
    const String authority = url.substring(start, end);
    if (!authority.length() || authority.indexOf('@') >= 0 ||
        authority.indexOf('?') >= 0 || authority.indexOf('#') >= 0) return false;
    String host = authority;
    const int colon = authority.lastIndexOf(':');
    if (colon >= 0) {
        const String port_text = authority.substring(colon + 1);
        if (!port_text.length() || port_text.length() > 5) return false;
        for (size_t i=0; i<port_text.length(); ++i)
            if (port_text[i] < '0' || port_text[i] > '9') return false;
        const long port = port_text.toInt();
        if (port <= 0 || port > 65535) return false;
        host = authority.substring(0, colon);
    }
    IPAddress ip;
    if (!ip.fromString(host)) return false;
    return ip[0] == 10 ||
           (ip[0] == 172 && ip[1] >= 16 && ip[1] <= 31) ||
           (ip[0] == 192 && ip[1] == 168);
}

static String normalize_bridge_url(String value) {
    value.trim();

    while (
        value.length() > 0 &&
        value.endsWith("/")
    ) {
        value.remove(
            value.length() - 1
        );
    }

    if (
        !value.startsWith("http://") &&
        !value.startsWith("https://")
    ) {
        return String();
    }
    // Une base doit contenir une autorite sans chemin, query ni fragment.
    const int scheme_len = value.startsWith("https://") ? 8 : 7;
    if (value.indexOf('/', scheme_len) >= 0 || value.indexOf('?', scheme_len) >= 0 ||
        value.indexOf('#', scheme_len) >= 0) return String();
    if (!w3_bridge_url_allowed(value)) return String();
    return value;
}

}

bool w3_bridge_url_allowed(const String& url) {
    if (url.startsWith("https://")) return true;
    return p20_http_private_ipv4(url);
}

void w3_bridge_runtime_begin() {
    if (bridge_loaded)
        return;

    bridge_loaded = true;
    bridge_base_url = "";

    Preferences prefs;

    if (!prefs.begin("w3bridge", true))
        return;

    bridge_base_url =
        normalize_bridge_url(
            prefs.getString("base", "")
        );

    prefs.end();
    W3_LOG.printf("[W3 P20] Transport Bridge au demarrage=%s\n",
        bridge_base_url.startsWith("http://") ? "HTTP-LAN" :
        bridge_base_url.startsWith("https://") ? "HTTPS-CA" : "NON-CONFIGURE");
}

// P17: permet de distinguer l'absence de connexion TCP d'un echec TLS.
// Aucun secret, aucune requete en clair : socket ouverte puis refermee.
int w3_bridge_tcp_probe(const String& url, uint32_t& elapsed_ms) {
    elapsed_ms = 0;
    const int scheme_end = url.indexOf("://");
    if (scheme_end < 0 ||
        (!url.startsWith("https://") && !url.startsWith("http://"))) return -1;
    const int begin = scheme_end + 3;
    int end = url.indexOf('/', begin);
    if (end < 0) end = (int)url.length();
    String authority = url.substring(begin, end);
    if (!authority.length() || authority.indexOf('@') >= 0) return -1;
    const int colon = authority.lastIndexOf(':');
    uint16_t port = url.startsWith("https://") ? 443 : 80;
    if (colon >= 0) {
        const String port_text = authority.substring(colon + 1);
        const long value = port_text.toInt();
        if (value <= 0 || value > 65535) return -1;
        port = (uint16_t)value;
        authority.remove(colon);
    }
    if (!authority.length()) return -1;
    const uint32_t started = millis();
    WiFiClient client;
    const bool connected = client.connect(authority.c_str(), port, 500);
    client.stop();
    elapsed_ms = millis() - started;
    return connected ? 1 : 0;
}

bool w3_bridge_configured() {
    if (!bridge_loaded)
        w3_bridge_runtime_begin();

    return bridge_base_url.length() > 0;
}

const String& w3_bridge_base_url() {
    if (!bridge_loaded)
        w3_bridge_runtime_begin();

    return bridge_base_url;
}

String w3_bridge_url(const char* route) {
    String result =
        w3_bridge_base_url();

    if (
        route == nullptr ||
        route[0] == '\0'
    ) {
        return result;
    }

    if (route[0] != '/')
        result += '/';

    result += route;

    return result;
}

bool w3_bridge_set_base_url(
    const String& input
) {
    const String normalized =
        normalize_bridge_url(input);

    if (!normalized.length())
        return false;

    Preferences prefs;

    if (!prefs.begin("w3bridge", false))
        return false;

    prefs.putString(
        "base",
        normalized
    );

    const String verify =
        prefs.getString(
            "base",
            ""
        );

    prefs.end();

    if (verify != normalized)
        return false;

    bridge_base_url = normalized;
    bridge_loaded = true;

    return true;
}
bool w3_bridge_clear() {
    Preferences prefs;

    if (!prefs.begin("w3bridge", false))
        return false;

    prefs.remove("base");

    const String verify =
        prefs.getString(
            "base",
            ""
        );

    prefs.end();

    if (verify.length())
        return false;

    bridge_base_url = "";
    bridge_loaded = true;

    return true;
}

// WYLYN3D AUTH TRANSITION V1.8.87
// Un token hexadécimal aléatoire de 256 bits ; NVS namespace séparé.
namespace {
String w3_station_auth_token;
bool w3_station_auth_loaded = false;

bool w3_auth_valid_token(const String& value) {
    if (value.length() != 64) return false;
    for (size_t i = 0; i < value.length(); ++i) {
        const char c = value[i];
        if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') ||
              (c >= 'A' && c <= 'F'))) return false;
    }
    return true;
}

void w3_auth_load() {
    if (w3_station_auth_loaded) return;
    w3_station_auth_loaded = true;
    Preferences prefs;
    if (!prefs.begin("w3auth", true)) return;
    const String candidate = prefs.getString("token", "");
    prefs.end();
    if (w3_auth_valid_token(candidate)) w3_station_auth_token = candidate;
}
}

bool w3_bridge_auth_set_token(const String& token) {
    if (!w3_auth_valid_token(token)) return false;
    Preferences prefs;
    if (!prefs.begin("w3auth", false)) return false;
    const size_t n = prefs.putString("token", token);
    const bool verified = n == token.length() && prefs.getString("token", "") == token;
    prefs.end();
    if (!verified) return false;
    w3_station_auth_token = token;
    w3_station_auth_loaded = true;
    return true;
}

bool w3_bridge_auth_clear_token() {
    Preferences prefs;
    if (!prefs.begin("w3auth", false)) return false;
    prefs.remove("token");
    const bool verified = prefs.getString("token", "").isEmpty();
    prefs.end();
    if (!verified) return false;
    w3_station_auth_token = "";
    w3_station_auth_loaded = true;
    return true;
}

bool w3_bridge_auth_configured() {
    w3_auth_load();
    return w3_station_auth_token.length() == 64;
}

String w3_bridge_auth_token_snapshot() {
    w3_auth_load();
    return w3_station_auth_token;
}

void w3_bridge_auth_apply(HTTPClient& client) {
    w3_auth_load();
    if (!w3_station_auth_token.isEmpty()) {
        client.addHeader("Authorization", String("Bearer ") + w3_station_auth_token);
    }
}

bool w3_bridge_http_begin(HTTPClient& client, const String& url) {
    if (url.startsWith("https://")) {
        // Un certificat d'autorite VIDE ne doit jamais donner une connexion insecure.
        if (!w3_tls_trust_ca_pem()[0]) {
            W3_LOG.println("[W3 TLS] REFUS HTTPS : CA publique absente du firmware");
            return false;
        }
        // L'ESP32 demarre sans horloge RTC fiable : NTP au premier usage.
        // Refus tant que l'horloge n'est pas plausible, sans insecure/fallback.
        static bool ntp_started = false;
        if (time(nullptr) < 1760000000) {
            if (!ntp_started && WiFi.status() == WL_CONNECTED) {
                static String ntp_gateway;
                ntp_gateway = WiFi.gatewayIP().toString();
                configTime(0, 0, ntp_gateway.c_str(), "pool.ntp.org", "time.cloudflare.com");
                ntp_started = true;
            }
            return false;
        }
        return client.begin(url, w3_tls_trust_ca_pem());
    }
    if (url.startsWith("http://")) {
        if (!w3_bridge_url_allowed(url)) {
            W3_LOG.println("[W3 P20] REFUS HTTP : destination hors LAN IPv4 prive");
            return false;
        }
        return client.begin(url);
    }
    return false;
}
