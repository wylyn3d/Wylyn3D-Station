# Wylyn3D Station

<p align="center">
  <img src="station-wylyn3d.png" alt="Wylyn3D Station avec écran tactile et bobine rouge" width="400">
</p>

**Station de pesée et de gestion des bobines pour l'impression 3D, avec double identification NFC et intégration Bambuddy.**

## R16.5.2 — première préversion

Une installation neuve a été réalisée et filmée le 28 novembre 2026. Les fonctions de pesée et NFC ont été validées sur le matériel de référence. Les autres configurations restent à qualifier.

**Dépôt de diffusion en préparation. Aucun téléchargement d'installation n'est encore ouvert.**

## Fonctionnalités

- Pesée et tare avec le module U177.
- Création des bobines dans Bambuddy 1.3.0 et catalogue de filaments.
- Écriture, relecture et confirmation de deux étiquettes NFC NTAG215.
- Synchronisation du poids restant vers Bambuddy.
- Configuration locale, association de la Station et contrôle d'accès à son API.
- Assistant Windows pour installation neuve du firmware et du serveur Debian.

## Matériel de référence

| Quantité | Élément |
|---:|---|
| 1 | Waveshare ESP32-S3 Touch LCD 3.5B, 480 × 320 |
| 1 | Module de mesure U177 |
| 2 | PN532 UART/HSU |
| 2 | Tags NTAG215 pour une bobine |
| 1 | Serveur Debian amd64 avec Docker et Compose |
| 1 | PC Windows avec PowerShell 5.1 et OpenSSH |

Bambu Lab P1S est l'imprimante de référence. Vérifier l'alimentation, la polarité et l'assemblage avant mise sous tension.

## Installation et téléchargement

Le futur installateur complet R16.5.2 sera proposé dans les releases, séparément des modèles CAO V5 et des sources tierces correspondantes. Les fichiers présents dans ce dépôt sont des **sources de référence**, pas un installateur autonome : les binaires, archives scellées et manifestes d'exécution sont réservés à l'asset d'installation complet. Ne pas lancer les scripts extraits de ce dépôt comme s'il s'agissait du ZIP validé.

[Guide utilisateur R16.5.2](docs/INSTALLATION-R16_5_2.md). Installation neuve uniquement ; premier flash destructif, pas de migration.

## Architecture et sécurité

Bambuddy, Bridge, Web, Gateway HTTPS, Station HTTP et proxy HTTPS Bambuddy. Web HTTPS 19443 ; Bambuddy HTTPS 19447 ; API Station HTTP 19446, limitée à l'IP autorisée. Ne pas exposer ces services à Internet. Certificats locaux autosignés : vérifier l'identité du serveur avant de leur accorder sa confiance. L'API HTTP ne chiffre pas les échanges.

## CAO V5

Les 13 pièces de cette révision n'ont pas été réimprimées ni validées en assemblage. Deux caches PN532 présentent des frontières de maillage ouvertes. Vérifier les dimensions, l'ajustement et le maillage avant fabrication. Les modèles seront fournis dans un asset séparé.

## Sources et licences

- [Licences et périmètre](LICENSES/README.md)
- [Notices des composants tiers](THIRD_PARTY_NOTICES.md)
- [Versions et empreintes des outils](docs/VERROU-OUTILS-R14.json)
- [Reconstruction du firmware et reliaison LGPL sans flash](docs/RECONSTRUIRE-R14-LINUX.md)

Les sources de référence du firmware sont dans `firmware/`, celles du serveur dans `server/`, celles de l'assistant Windows dans `installer/windows/`. Les sources tierces correspondantes et la procédure de reconstruction doivent être disponibles avec le binaire avant sa diffusion. Le dépôt ne contient pas les images Docker.

Les créations logicielles originales Wylyn3D relèvent d'Apache-2.0, la documentation originale de CC BY 4.0 et la CAO originale de CERN-OHL-P-2.0. Les composants tiers gardent leurs licences, notamment Arduino-ESP32 (LGPL) et Bambuddy (AGPL). Voir les notices.

## Remerciements

Merci au [TigerTag Project — TigerScale V3](https://github.com/TigerTag-Project/Tiger-Scale-V3) pour l'inspiration extérieure. La CAO Wylyn3D a été modélisée de zéro sous Fusion 360 selon son auteur, sans réemploi du 3MF TigerScale. Le projet est distinct, sans affiliation ni approbation. Merci aussi aux projets Bambuddy, Arduino-ESP32 et LVGL.

© 2026 Wylyn3D.
