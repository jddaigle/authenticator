# Guide utilisateur de l’authentificateur

L’authentificateur affiche des codes de connexion à usage unique (TOTP)
hors ligne. Les comptes sont enregistrés dans un coffre chiffré sur la
carte MicroSD. Les libellés en gras correspondent aux boutons affichés
en anglais sur l’appareil.

> Si tu utilises le firmware de test (*Test root*), utilise une carte et
> des comptes de test. [Détails sur le mode de test](collection-setup.md#device-identity-and-test-mode)

## Créer ou ouvrir un coffre

1. Insère une carte MicroSD vierge formatée en FAT32 pour créer un coffre.
2. Ouvre **New collection**. Tu peux choisir un nom avec **Change name**,
   puis appuyer sur **Create collection**.
3. Choisis un PIN à six chiffres, puis saisis-le une deuxième fois.
4. Conserve la clé de récupération hors de l’appareil. Elle s’affiche une
   seule fois pendant la création. Coche **I saved the recovery key** et
   appuie sur **Finish setup** pour enregistrer le coffre.

Pour ouvrir un coffre existant, insère sa carte, saisis le PIN sur l’écran
**Unlock vault**, puis appuie sur **Unlock**. Attends la fin de la
vérification. Si **Please wait…** apparaît, l’appareil reprend l’action
dès que le traitement en cours se termine.

Le nom du coffre apparaît en haut de la liste, par exemple **Vault: Personal**.
Fais défiler jusqu’en bas des comptes pour atteindre **Settings**, **Lock**,
**Edit** et **Scan QR**.

## Récupérer ton coffre

Sur l’écran du PIN ou sur un ESP32 de remplacement avec ta MicroSD insérée,
appuie sur **Recover vault**. Saisis les 52 caractères de ta clé et appuie
sur **Done**, ou appuie sur **Scan recovery QR** et utilise le déclencheur
blanc. Les caractères s’affichent pendant la saisie. Choisis ensuite et
confirme un nouveau PIN à six chiffres. Tu gardes tes comptes et ta clé de récupération. Le coffre
actuel s’ouvre sur un seul ESP32 autorisé. Une sauvegarde antérieure conserve
ses anciens accès.

## Ajouter un compte

1. Sur le service à configurer, ouvre l’écran d’activation de la double
   authentification par application et affiche le QR de configuration.
2. Sur l’appareil, appuie sur **Scan QR**. Centre le QR dans l’aperçu et
   appuie sur le déclencheur blanc rond.
3. Vérifie le fournisseur (*issuer*) et le nom du compte, puis appuie sur
   **Save account**.

Si la lecture échoue, ajuste la distance ou ouvre la roue dentée de la
caméra pour régler l’exposition. Tu peux aussi choisir **Manual entry**,
renseigner les champs, saisir la clé Base32 avec **Enter secret**, puis
choisir **Review account** et **Save account**. L’écran **Account already
exists** affiche le fournisseur et le nom du compte déjà enregistré.
Pour essayer la caméra, utilise un QR public de test.
[Images de test](camera.md#validation)

## Utiliser un code et gérer les comptes

- **Afficher le code.** Appuie sur un compte dans la liste. Sa page affiche
  le code courant et le temps restant. Appuie sur **Close** pour revenir.
- **Saisir le code par USB.** Branche l’appareil à l’ordinateur avec un
  câble de données et déverrouille le coffre. Place le curseur dans le champ
  du formulaire, ouvre le compte, puis appuie sur **Type**. L’appareil saisit
  les chiffres. Valide ensuite le formulaire sur l’ordinateur.
- **Modifier ou supprimer un compte.** Appuie sur **Edit** dans la barre
  d’outils, puis sélectionne le compte. Relis et enregistre tes modifications,
  ou appuie sur la corbeille rouge et confirme la suppression. Sur la liste,
  **Done** rétablit le mode de consultation.

**Lock** verrouille le coffre. Le retrait de la carte, le redémarrage ou
12 heures d’inactivité terminent également la session.

## Régler l’heure UTC

Les codes dépendent de l’heure de l’appareil. Si l’écran affiche **UTC
unavailable** ou si un code est refusé, compare l’heure UTC affichée à une
horloge fiable.

1. Ouvre **Settings → System → Set UTC**.
2. Saisis les 14 chiffres de la date et de l’heure UTC dans l’ordre
   `AAAAMMJJhhmmss`, avec le clavier numérique de l’écran.
3. Appuie sur **Save UTC**, puis sur **Authenticator** pour revenir au
   coffre. Saisis à nouveau le PIN.

Sur la page d’un compte, attends le code suivant si le compte à rebours
arrive à zéro. Si **Type** indique que le clavier est déconnecté, vérifie
le câble de données et la détection du clavier côté ordinateur.

Pour mettre à jour le firmware, suis la procédure de flash dans le README.
[Flash depuis VS Code](../README.md#flash-from-vs-code-in-wsl-through-windows-com6)
