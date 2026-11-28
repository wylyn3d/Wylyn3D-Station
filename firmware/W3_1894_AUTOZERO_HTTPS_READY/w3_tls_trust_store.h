#pragma once
#include <Arduino.h>

// P26F : CA de confiance du Bridge, configuree par installation et chargee
// une fois au demarrage. Pointeur stable jusqu'au redemarrage.
// Une CA absente INTERDIT HTTPS ; jamais de TLS insecure.
const char* w3_tls_trust_ca_pem();
bool w3_tls_trust_is_configured();
// L'installation NVS NE MODIFIE PAS la CA active avant redemarrage.
bool w3_tls_trust_install_for_next_boot(const String& pem);
