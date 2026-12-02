# Extension MakerWorld → Wylyn3D

Extension Chrome / Brave / Edge (Manifest V3).

## Menus contextuels

- Clic droit n’importe où sur une page MakerWorld : **Envoyer cette page MakerWorld vers Wylyn3D**.
- Clic droit sur un lien de modèle : **Envoyer le modèle vers Wylyn3D**.
- Clic droit sur une image : **Envoyer l’image vers Wylyn3D**.

Pour l'image, l'extension transmet l'URL de la page MakerWorld, pas l'URL CDN de l'image.

## Comportement des onglets (v1.4.1)

- Si Wylyn3D n'est pas ouvert : MakerWorld reste dans son onglet et Wylyn3D s'ouvre dans un nouvel onglet avec `makerworld_url`.
- Si Wylyn3D est déjà ouvert : l'extension réutilise son onglet, transmet `makerworld_url` et revient dessus. MakerWorld reste ouvert.
- L'identification de l'onglet Wylyn3D ne dépend plus uniquement de `openerTabId` : l'extension mémorise aussi le dernier onglet Wylyn3D actif et recherche les onglets existants en dernier recours.
- Aucun onglet MakerWorld n'est fermé.

## Adresse par défaut (v1.4.1)

- Adresse par défaut : `https://192.168.1.182:19443`.
- Lors de la mise à jour depuis la v1.4.0, l'ancienne adresse par défaut `http://192.168.1.182:18111` est automatiquement remplacée.
- Toute adresse personnalisée différente de l'ancienne valeur par défaut est conservée. Elle peut toujours être modifiée dans les options.

## Installation / mise à jour

1. Décompresser l'archive.
2. Ouvrir `brave://extensions`.
3. Activer le mode développeur.
4. Si l'extension précédente est chargée depuis un dossier existant, remplacer les fichiers de ce dossier par ceux de `makerworld-extension`, puis cliquer sur **Recharger**. Sinon, cliquer sur **Charger l’extension non empaquetée** et sélectionner le dossier `makerworld-extension`.
5. Ouvrir les options de l'extension et vérifier l'adresse de Wylyn3D.

## Paramètre transmis

L'adresse cible est construite avec `URL` et `searchParams.set("makerworld_url", ...)` afin de préserver le lien MakerWorld complet.
