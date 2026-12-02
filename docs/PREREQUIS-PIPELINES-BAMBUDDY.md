# Prérequis des pipelines Bambuddy dans Wylyn3D Station

Cette note concerne la version de Wylyn3D Station qui intègre la prise en charge des pipelines Bambuddy. Elle ne signifie pas que cette fonction est disponible dans l'ancienne préversion publique R16.5.2.

## Avant d'utiliser un pipeline

Deux conditions sont indispensables :

1. **Bambuddy doit être connecté au cloud.** Cette connexion est nécessaire pour récupérer les profils utilisés par les opérations concernées. Une installation Bambuddy locale qui n'est pas connectée au cloud ne suffit pas pour cette étape.
2. **L'utilisateur doit créer au moins un pipeline directement dans Bambuddy.** Wylyn3D Station ne crée pas le pipeline à sa place et ne remplace pas l'éditeur de pipelines de Bambuddy.

La création et la configuration du pipeline se font dans Bambuddy. Une fois le pipeline créé et disponible, Wylyn3D Station peut le retrouver et l'utiliser via son intégration.

## Rôle de Wylyn3D Station

Wylyn3D Station sert d'interface pour exploiter les pipelines existants : sélection du pipeline, association au modèle MakerWorld, contrôles avant lancement, mise en file d'attente et suivi du travail.

Les contrôles de sécurité et la gestion de la file d'attente déjà présents dans l'intégration Wylyn3D doivent être conservés. Cette note ne demande pas de recréer ces mécanismes ni de développer un système de création de pipelines parallèle à Bambuddy.

## À expliquer aux utilisateurs

Avant de chercher un pipeline dans Wylyn3D Station, vérifier :
- que Bambuddy est bien connecté au cloud ;
- qu'au moins un pipeline a été créé et enregistré dans Bambuddy ;
- que le pipeline est disponible dans Bambuddy.

**À retenir :** le pipeline se crée dans Bambuddy ; Wylyn3D Station le sélectionne et l'exploite.