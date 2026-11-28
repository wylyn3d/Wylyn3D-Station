# Wylyn3D Station — installation neuve R16.5.2 (guide utilisateur)

**Mise à jour : 28 novembre 2026.** Ce guide décrit la première installation de **R16.5.2 / C5.1**, firmware **R14 + FIX14B2**, Bambuddy **1.3.0**, Bridge, Web, Gateway et Station HTTP. Par rapport à R16.5.1, le changement important est **Bambuddy HTTPS LAN en deux phases, directement dans l'assistant Windows**, sans tunnel SSH obligatoire.

**Validation réelle déclarée par le testeur le 28 novembre 2026 :** nouvelle installation complète depuis un serveur C5 remis à l'état `W3_SETUP=NEW` / `W3_RUNTIME=ABSENT`, premier flash R14 avec effacement total du Waveshare, déroulement de l'assistant et tournage intégral réussis. La Station, la pesée U177, la création de bobine, la double écriture/relecture NFC et la synchronisation de poids ont également été vérifiées sur la configuration de référence lors des essais précédents. Ce retour utilisateur ne remplace pas un journal de qualification multi-machines ou une revue indépendante de chaque écran du tournage.

## Préparation

- PC Windows avec PowerShell 5.1, OpenSSH et accès au serveur Debian amd64 ; Docker et Compose opérationnels sur Debian.
- Waveshare ESP32-S3-Touch-LCD-3.5B 480×320, U177, **deux PN532 UART/HSU**, **deux NTAG215** de test, imprimante Bambu Lab P1S.
- Réseau local privé : le serveur, le PC et la Station doivent pouvoir communiquer sur le LAN. Relever les adresses réelles ; **ne pas reprendre les IP de l'auteur**.
- **Installation neuve uniquement** : le serveur doit répondre `W3_RUNTIME=ABSENT`, `W3_SETUP=NEW`, `W3_SSH_RC=0`. Ne jamais lancer le processus de premier déploiement sur une installation à conserver.
- Le dossier Windows R16.5.2 complet et **ses deux manifestes** (`R16-SHA256SUMS.txt` et `R1652-SHA256SUMS.txt`) doivent être présents. Le dépôt GitHub, seul, ne contient pas les binaires firmware et `payload/C5_SOURCE.zip` du paquet d'origine : **un checkout du dépôt n'est pas un installateur autonome**.

## Parcours Windows : 10 étapes

1. **Bienvenue.** Extraire le paquet complet puis lancer `LANCER-WYLYN3D-R1652.cmd`. Les vérifications d'empreintes doivent réussir, sans contourner les erreurs.
2. **Serveur Debian.** Renseigner l'IP et l'utilisateur SSH ; effectuer le contrôle en lecture seule. Vérifier `W3_SETUP=NEW` et `W3_RUNTIME=ABSENT`. Un état `STOP_PARTIAL` ou `STOP_UNVERIFIED` impose un diagnostic, jamais une réinstallation aveugle.
3. **Firmware Waveshare.** Choisir **Station vierge / effacée : premier flash**, même si une ancienne Station doit être complètement réinitialisée. Sélectionner **le bon port COM ESP32-S3**, accepter les deux confirmations et attendre `ECRITURE TERMINEE`. Ce flash effectue **l'effacement total** (Wi-Fi, NVS, calibration, firmware ancien) : aucun `erase_flash` séparé. Si l'écran reste noir après la fin du flash, appuyer brièvement sur **RESET, sans BOOT**, puis valider la réponse USB.
4. **Wi-Fi.** Configurer sur l'écran ou via l'USB ; constater connexion, sauvegarde et IP réelle du Waveshare. L'IP peut changer à chaque réinstallation.
5. **Serveur C5.1.** Déployer une seule fois les cinq services : Bambuddy, Bridge, Web, Gateway, Station HTTP. Recontrôler l'état C5 après l'opération ; ne jamais relancer une installation dont le résultat est incertain.
6. **Bambuddy 1.3.0 et HTTPS LAN** (nouveauté R16.5.2). **Préparer HTTPS Bambuddy** : le proxy est d'abord limité au PC d'installation. Ouvrir Bambuddy sur `https://IP_DU_SERVEUR:19447`, créer le premier compte administrateur, puis cliquer **Activer réseau LAN**. Cette ouverture n'est permise qu'après la vérification de l'authentification Bambuddy et du refus d'accès anonyme à l'inventaire. Enfin cliquer **Vérifier LAN et sécurité** ; l'assistant exige `LAN_AUTH_VERIFIED=YES`, `PROXY_MANAGED=YES; PHASE=lan`, et l'URL attendue. Associer la P1S, si nécessaire, et poursuivre seulement après l'état de serveur adapté. **Ne jamais réutiliser le port 19547 du laboratoire**.
7. **Clé API Bambuddy.** Créer la clé avec les onze permissions demandées ; la saisir à l'invite masquée après le mot de passe SSH Debian, puis vérifier l'état C5. Ne pas filmer ni enregistrer la clé.
8. **Autorisation IP.** Autoriser l'IP **réelle** de la Station dans la passerelle HTTP LAN ; ce n'est pas encore l'association de sécurité.
9. **Bridge et association Web.** Dans le Waveshare, tester puis sauvegarder `http://IP_DU_SERVEUR:19446`. Ensuite créer un **code de huit chiffres** dans le Waveshare et l'autoriser sur le Web `https://IP_DU_SERVEUR:19443` (Stations associées). Vérifier l'association et la visibilité de la Station.
10. **Vérification fonctionnelle.** Tester catalogue matière/fabricant/couleur, tare et pesée U177 ; créer une bobine de test, écrire **les deux tags NFC**, vérifier leur relecture, retirer/reposer la bobine et contrôler le poids restant dans Bambuddy. Les cases de l'assistant sont des attestations humaines, pas une télémétrie automatique.

## Adresses et ports (configuration de référence)

| Service | Adresse |
|---|---|
| SSH Debian | `IP_DU_SERVEUR:22` |
| Web Wylyn3D / association | `https://IP_DU_SERVEUR:19443` |
| Station vers Bridge (HTTP LAN limité à l'IP Station) | `http://IP_DU_SERVEUR:19446` |
| Bambuddy HTTPS LAN | `https://IP_DU_SERVEUR:19447` |
| Bambuddy interne au serveur | `127.0.0.1:19444` |
| Ancien tunnel SSH facultatif (non requis en R16.5.2) | `127.0.0.1:19445` |
| **Laboratoire isolé : ne pas utiliser en production** | `19547` / `19544` |

## Sécurité et limites connues

- Le certificat HTTPS local est **autosigné** dans cette préversion ; l'avertissement de confiance navigateur est une limite de cette préversion expérimentale. **Ne pas recommander de désactiver globalement les contrôles TLS.**
- Les ports 19443 et 19447 sont destinés au LAN restreint ; **19446 est HTTP non chiffré**, et ne doit jamais être exposé sur Internet. Ne pas ouvrir de redirection de ports Internet ni publier le secret API, les mots de passe ou les certificats privés.
- Les commandes de premier flash et d'installation serveur sont destructives / à usage unique ; ne pas utiliser ce guide comme procédure de migration.
- Le fonctionnement n'a été qualifié que sur le matériel de référence. Les fichiers CAO V5 sont **non réimprimés, non revalidés en assemblage** : consulter l’avertissement livré avec la CAO V5.
