#pragma once

// Configuration de la station Wylyn3D.
// Wi-Fi configure depuis l'ecran tactile et stocke dans NVS.

// Le Bridge est configure depuis l'ecran tactile et stocke dans NVS.
// Aucune adresse propre a une installation n'est compilee dans le firmware.

// V1.8.70 : le M5Stack U177 confirme alimente maintenant le moteur de pesee.
// Le backend SIMULATED reste disponible en secours via ce parametre.
#define W3_SCALE_BACKEND_DISABLED    0
#define W3_SCALE_BACKEND_REAL_U177   1
#define W3_SCALE_BACKEND_SIMULATED   2
#define W3_SCALE_BACKEND W3_SCALE_BACKEND_REAL_U177

// V1.8.78 : pesage automatique EN LIGNE pour bobines connues (inchange).
// Create/refill : parcours historiques apres confirmation, jamais automatique.
// Finalisation du poids apres encodage manuel sous contrat Bridge/Bambuddy.
// Pas de replay des files offline.
#define W3_U177_ENABLE_AUTO_WRITES 1
#define W3_U177_AUTO_MAX_DELTA_G 15
#define W3_U177_AUTO_PAIR_STABLE_MS 1200UL
#define W3_U177_AUTO_UNLOAD_MS 1500UL
#define W3_U177_AUTO_EMPTY_G 25.0f

// Politique de reveil NFC.
#define W3_NFC_WEIGHT_TRIGGER_G 30.0f
#define W3_NFC_WEIGHT_HOLD_MS   5000UL
#define W3_NFC_MANUAL_MS        30000UL

// Diagnostic USB facultatif. La production reste silencieuse.
#ifndef W3_DEBUG
#define W3_DEBUG 1
#endif
