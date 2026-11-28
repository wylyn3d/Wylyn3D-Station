#pragma once

#include <Arduino.h>
class HTTPClient;

// Charge la configuration Bridge depuis NVS.
void w3_bridge_runtime_begin();

// True uniquement si une adresse Bridge valide est enregistree.
// P17: diagnostic transport TCP uniquement, sans requete HTTP ni donnees.
// 1=TCP joignable, 0=echec, -1=URL non prise en charge. Ne teste pas TLS.
int w3_bridge_tcp_probe(const String& url, uint32_t& elapsed_ms);
bool w3_bridge_configured();

// URL active sans slash terminal.
// Vide si aucun Bridge n'est configure.
const String& w3_bridge_base_url();

// Construit base + route.
String w3_bridge_url(const char* route);

// Enregistre une adresse Bridge validee par l'application.
bool w3_bridge_set_base_url(const String& base_url);

// Efface uniquement la configuration Bridge du NVS.
bool w3_bridge_clear();
// WYLYN3D AUTH TRANSITION V1.8.87: jeton aléatoire conservé en NVS,
// jamais codé dans les sources et jamais imprimé dans les logs.
bool w3_bridge_auth_set_token(const String& token);
bool w3_bridge_auth_clear_token();
bool w3_bridge_auth_configured();
void w3_bridge_auth_apply(HTTPClient& client);
// Copie sur la tache principale, pour une requete reseau immuable.
String w3_bridge_auth_token_snapshot();

// Enveloppes dans l'expression d'origine : conservent le if/else NFC.
#define W3_AUTH_GET(client) (w3_bridge_auth_apply(client), (client).GET())
#define W3_AUTH_POST(client, data) (w3_bridge_auth_apply(client), (client).POST(data))

// P20 : HTTP autorise uniquement vers une IPv4 privee RFC1918 du LAN.
// HTTPS conserve sa verification CA existante (aucun fallback automatique).
bool w3_bridge_url_allowed(const String& url);

// V1.8.94 : debut HTTP existant ou HTTPS verifie via CA public compile.
// Jamais de setInsecure, jamais de fallback HTTPS->HTTP.
bool w3_bridge_http_begin(HTTPClient& client, const String& url);
