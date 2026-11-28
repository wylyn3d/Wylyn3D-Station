# Avis des composants tiers

Conserver tous les copyrights des fichiers tiers. Les versions de reconstruction sont Arduino-ESP32 3.3.12 (LGPL-2.1 et licences individuelles), ESP-IDF 5.5.5, LVGL 9.6.0 (MIT), Arduino_GFX 1.6.8 (BSD-2-Clause et avis spécifiques), TCA9554 0.1.3 (MIT), pilote tactile AXS15231B Waveshare (Apache-2.0), ES8311 (en-têtes Espressif). Le fichier LVGL authentifié dérive du modèle MIT officiel. Les notices du SDK (Wi-Fi, Bluetooth, coexistence, PHY, FreeRTOS, lwIP, Mbed TLS, cJSON, protobuf-c, Newlib, WPA Supplicant) sont conservées dans LICENSES/FIRMWARE. Mbed TLS offre le choix Apache-2.0 ou GPL-2.0-or-later ; les avis individuels prévalent. Les références et empreintes sont dans docs/MANIFESTE-COMPOSANTS-FIRMWARE-R14.json, docs/NOTICES-SDK-R14.json et docs/VERROU-OUTILS-R14.json.

Bambuddy 1.3.0 : maziggy et contributeurs, AGPL-3.0, https://github.com/maziggy/bambuddy. Le ZIP ne contient pas son image Docker ni les wheels Python ni les couches des images de base ; ces dépendances sont récupérées auprès de leurs fournisseurs lors de l’installation. Les composants et versions installés peuvent évoluer lorsque leurs références ne sont pas figées. Les droits tiers sont indépendants des créations Wylyn3D.

TigerScale V3 / TigerTag Project : inspiration esthétique reconnue, https://github.com/TigerTag-Project/Tiger-Scale-V3. Aucune affiliation ni approbation revendiquée. Les fichiers CAO sont fournis séparément.

La présente liste n’est pas une certification exhaustive. Le paquet doit être distribué avec les sources correspondantes et avis applicables au firmware, accessibles avec le binaire. La procédure de reconstruction et de reliaison se trouve dans l’archive de sources associée.

## Avis complémentaires du SDK et du runtime

Network Provisioning 1.0.2 (Apache-2.0) : six en-têtes concordants. ESP Diagnostics (Apache-2.0) : en-têtes des versions 1.3.3 et 1.3.4 identiques au SDK ; version exacte non encore démontrée. GCC Xtensa 14.2.0 : GPL-3.0 et exception de runtime 3.1, selon les fichiers concernés. Les textes officiels de GCC et les notices Newlib du paquet du compilateur sont inclus, sans redistribuer le compilateur. Voir docs/NOTICES-RUNTIME-R14.json et docs/NOTICES-NEWLIB-TOOLCHAIN.json.
