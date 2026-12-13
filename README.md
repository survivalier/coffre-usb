# Coffre USB

## Créer une clé (Debian/Ubuntu)
    sudo apt install build-essential pkg-config curl file psmisc squashfs-tools nodejs npm \
                     libsodium-dev libfuse3-dev
    ./build.sh
    ./creer.sh

## Format du disque : CoffreFS (ni LUKS, ni ext4)
La 2e partition utilise un système de fichiers propre à Coffre, défini dans `src/coffrefs.h` :
- chaque secteur de 4096 octets est chiffré et authentifié (XChaCha20-Poly1305, libsodium), le numéro de secteur
  fait partie des données authentifiées : un secteur modifié ou déplacé est refusé ;
- le code passe par Argon2id (512 Mo, 4 passes) pour déchiffrer une clé maître aléatoire stockée dans l'en-tête ;
- au-dessus : inodes, bitmaps, répertoires, liens, fichiers jusqu'à ~500 Go, servis au noyau par FUSE (`src/fusefs.h`).
Cette partition n'est lisible par aucun autre outil (cryptsetup, mount…) : seul Coffre sait l'ouvrir.
Test sans clé ni montage : `gcc -I/usr/include/fuse3 src/test.c -o test -lfuse3 -lsodium && truncate -s 4G img && ./test img`

## Utiliser
Branchez la clé, ouvrez le volume, lancez `Coffre`, autorisez (mot de passe administrateur), tapez le code.
Fermer la fenêtre ou « Éjecter » referme le coffre.
Rien à installer sur le PC qui ouvre la clé : outils et bibliothèques sont dans l’AppImage.
Il faut un Linux de bureau x86_64 avec pkexec (polkit), FUSE et une glibc au moins aussi récente
que celle de la machine de build. Sans FUSE : `./Coffre --appimage-extract-and-run`.

## Icône du volume
Le démon fournit trois fichiers virtuels en lecture seule à la racine du coffre (jamais écrits sur la clé) :
`.VolumeIcon.png` (l'icône de l'application), `.directory` (KDE/Dolphin) et `.xdg-volume-info`. À l'ouverture, l'interface exécute
aussi `gio set … metadata::custom-icon` si `gio` existe (GNOME/Nautilus, Nemo, Caja, Thunar). Selon l'explorateur,
l'icône s'applique au dossier plutôt qu'à l'entrée de la barre latérale ; ce comportement n'est pas contrôlable.

## Limites
- Le lanceur est en lecture seule (squashfs) : pas de renommage, suppression ni déplacement depuis le volume.
  La COPIE ne peut pas être empêchée (lire = pouvoir copier). La copie refuse de fonctionner hors d'une clé Coffre.
- Root peut toujours accéder à un coffre ouvert, et quelqu'un peut reformater la clé.
- Un code numérique peut être attaqué hors ligne sur une image de la clé : prenez 12 chiffres ou plus.
- Les fichiers appartiennent toujours à l'utilisateur qui ouvre le coffre (pas de souci d'uid d'un PC à l'autre).
- Pas de journal : une coupure brutale (clé arrachée en pleine écriture) peut laisser le coffre incohérent. Éjectez avant de retirer.
- Un ancien état complet de la clé (copie faite avant) peut être remis en place sans être détecté (pas de protection contre le retour en arrière).
- Le format est maison : il n'a pas été audité. Les primitives (XChaCha20-Poly1305, Argon2id) viennent de libsodium.
- À la fermeture, les programmes qui utilisent encore le coffre sont arrêtés : enregistrez avant.
