# Wylyn3D Station

<p align="center">
  <img src="station-wylyn3d.png" alt="Wylyn3D Station avec écran tactile et bobine rouge" width="400">
</p>

**Station de pesée et de gestion des bobines pour l'impression 3D, avec double identification NFC et intégration Bambuddy.**



> [!WARNING]
> **État de la version publique — mise à jour en cours**
>
> Le dépôt public et son installateur ne correspondent pas encore à la version actuellement utilisée sur la station de développement.
>
> - **MakerWorld :** le fonctionnement a été corrigé et vérifié sur la station de développement, mais cette mise à jour n'est pas encore intégrée à ce dépôt public ni à l'installateur distribué ici. La version publique actuelle ne doit donc pas être considérée comme à jour pour MakerWorld.
> - **Extension navigateur :** les sources de Wylyn3D MakerWorld Direct **v1.4.1** sont maintenant présentes dans [`server/sources/web/makerworld-extension/`](server/sources/web/makerworld-extension/). L'archive de l'extension et son intégration au paquet d'installation public restent à publier.
> - **Pipelines Bambuddy :** la version de développement sait exploiter un pipeline créé dans Bambuddy. La version publique R16.5.2 ne doit toutefois pas être considérée comme contenant cette intégration mise à jour. Pour les prérequis d'utilisation, voir [Prérequis des pipelines Bambuddy](docs/PREREQUIS-PIPELINES-BAMBUDDY.md).
>
> Cet avertissement ne signifie pas que MakerWorld ou les pipelines sont en panne sur la version de développement mise à jour : il signale que le dépôt et le paquet publics sont en retard sur cette version.

## R16.5.2 — première préversion

Une installation neuve a été réalisée et filmée le 28 novembre 2026. Les fonctions de pesée et NFC ont été validées sur le matériel de référence. Les autres configurations restent à qualifier.

**Préversion expérimentale — installation neuve uniquement.**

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

La [page Releases](https://github.com/wylyn3d/Wylyn3D-Station/releases) est le point de téléchargement de l'installateur complet R16.5.2, des modèles CAO V5 et du paquet de sources du firmware. Les fichiers présents dans ce dépôt sont des **sources de référence**, pas un installateur autonome : les binaires, archives scellées et manifestes d'exécution sont réservés à l'asset d'installation complet. Ne pas lancer les scripts extraits de ce dépôt comme s'il s'agissait du ZIP validé.

[Guide utilisateur R16.5.2](docs/INSTALLATION-R16_5_2.md). Installation neuve uniquement ; premier flash destructif, pas de migration.

## Architecture et sécurité

Bambuddy, Bridge, Web, Gateway HTTPS, Station HTTP et proxy HTTPS Bambuddy. Web HTTPS 19443 ; Bambuddy HTTPS 19447 ; API Station HTTP 19446, limitée à l'IP autorisée. Ne pas exposer ces services à Internet. Certificats locaux autosignés : vérifier l'identité du serveur avant de leur accorder sa confiance. L'API HTTP ne chiffre pas les échanges.

## CAO V5

Les 13 pièces de cette révision n'ont pas été réimprimées ni validées en assemblage. Deux caches PN532 présentent des frontières de maillage ouvertes. Vérifier les dimensions, l'ajustement et le maillage avant fabrication. Les modèles sont prévus dans un ZIP distinct de l'installateur.

## Sources et licences

- [Licences et périmètre](LICENSES/README.md)
- [Notices des composants tiers](THIRD_PARTY_NOTICES.md)
- [Versions et empreintes des outils](docs/VERROU-OUTILS-R14.json)
- [Reconstruction du firmware et reliaison LGPL sans flash](docs/RECONSTRUIRE-R14-LINUX.md)
- [Prérequis des pipelines Bambuddy](docs/PREREQUIS-PIPELINES-BAMBUDDY.md)

Les sources de référence du firmware sont dans `firmware/`, celles du serveur dans `server/`, celles de l'assistant Windows dans `installer/windows/`. Le paquet de sources du firmware et les instructions de reconstruction accompagnent la préversion. La reconstruction et la reliaison du core modifié ont été démontrées avec les outils officiels ; la provenance exhaustive du SDK précompilé et la version exacte d'esp_diagnostics ne sont pas établies. Le dépôt ne contient pas les images Docker.

[Notes, empreintes SHA-256 et limites de la R16.5.2](docs/RELEASE-R16_5_2.md).

Les créations logicielles originales Wylyn3D relèvent d'Apache-2.0, la documentation originale de CC BY 4.0 et la CAO originale de CERN-OHL-P-2.0. Les composants tiers gardent leurs licences, notamment Arduino-ESP32 (LGPL) et Bambuddy (AGPL). Voir les notices.

## Remerciements

Merci au [TigerTag Project — TigerScale V3](https://github.com/TigerTag-Project/Tiger-Scale-V3) pour l'inspiration extérieure. La CAO Wylyn3D a été modélisée de zéro sous Fusion 360 selon son auteur, sans réemploi du 3MF TigerScale. Le projet est distinct, sans affiliation ni approbation. Merci aussi aux projets Bambuddy, Arduino-ESP32 et LVGL.

© 2026 Wylyn3D.
