# R16.5.2 — première préversion de Wylyn3D Station

Installation neuve filmée le 28 novembre 2026, avec firmware R14/FIX14B2, Bambuddy 1.3.0 et serveur C5.1. La Bambu Lab P1S est l'imprimante de référence.

## Fichiers de distribution préparés

| Fichier | SHA-256 |
|---|---|
| `WYLYN3D_R16_5_2_INSTALLATEUR.zip` | `ba865d731d801941bf558d497a37fd5efb34670fc33b9d879074347f90a2dd02` |
| `WYLYN3D_R16_5_2_CAO_V5.zip` | `086f7bb08a74ecbb0ab92d850d73ba809bb9a22c2d1330b1246f1ae6a51be062` |
| `WYLYN3D_R16_5_2_SOURCES_R14.zip` | `0c32fa319345e51f40e7d33a1a89605710cd7c814c45524a1a783a0800bab02b` |

L'installateur est le candidat B vérifié sous Windows, sans modification des fichiers scellés depuis le test. Le texte historique « VERSION CANDIDATE PRIVEE » du lanceur demeure dans ce candidat ; il décrit son origine de qualification et ne doit pas être présenté comme un nouveau statut de licence. Ne pas modifier les scripts scellés à la main. La conservation de ce texte dans la distribution finale doit être approuvée par l'auteur.

## Installation et limitations

- Suivre le [guide d'installation](INSTALLATION-R16_5_2.md). Installation neuve uniquement, pas une migration. Le premier flash efface la Station.
- Configuration de référence : Waveshare ESP32-S3 Touch LCD 3.5B, U177, deux PN532 HSU/UART, tags NTAG215, serveur Debian amd64 et PC Windows.
- Ne pas exposer les ports 19443, 19446, 19447 à Internet. Le port Station HTTP n'est pas chiffré ; HTTPS local est autosigné.
- Les pièces CAO V5 (13 objets) n'ont pas été réimprimées ni validées en assemblage. Deux caches PN532 ont des frontières de maillage ouvertes. Vérifier la géométrie et les ajustements.
- Inspiration extérieure reconnue : TigerScale V3, TigerTag Project. Wylyn3D est indépendant, sans affiliation ni approbation.

## Sources du firmware

Le paquet de sources ciblé conserve les 64 fichiers applicatifs, le lv_conf.h exact, les sources du core et bibliothèques, les composants ESP-IDF sélectionnés, les trois candidats de composants gérés, les entrées de configuration officielles et les notices. Les exemples, médias et binaires inutiles des arbres amont ne sont pas redistribués dans ce paquet. Voir [reconstruction et reliaison sans flash](RECONSTRUIRE-R14-LINUX.md).

La reliaison d'un core Arduino modifié a été démontrée avec les outils officiels. Le paquet n'est pas une chaîne SDK autonome ; la provenance exhaustive des sources du SDK précompilé et la version exacte d'esp_diagnostics ne sont pas établies. Les versions 1.3.3 et 1.3.4 de ce dernier sont fournies. Aucune certification juridique exhaustive ni reconstruction bit à bit du SDK n'est revendiquée. Les licences et avis tiers restent applicables.

Les trois ZIP sont préparés mais ne sont pas encore publiés. La visibilité et la release seront décidées séparément.
