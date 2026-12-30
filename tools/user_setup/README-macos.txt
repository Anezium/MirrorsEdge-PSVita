ME-Setup v0.0.5 • Apple Silicon (arm64) • macOS 13.0 ou ultérieur

Décompressez l’archive entière. Gardez ME-Setup, _internal et cook-tools
ensemble. Aucun Python, FFmpeg ou Homebrew à installer. Le jeu et le VPK
ne sont pas fournis. Utilisez votre installation PC complète du jeu.

Double-cliquez sur ME-Setup.command puis choisissez fr. Sélectionnez le
dossier contenant TdGame et Engine. Pour le tutoriel et le premier chapitre,
saisissez base dans Chapitres. Préparez les données dans un nouveau dossier
sur le Mac. La préparation peut temporairement utiliser 10 Go pour base.

La signature est locale (ad hoc), sans notarisation Apple. Si Gatekeeper
bloque le démarrage, vérifiez la provenance et le SHA-256 du ZIP. Uniquement
si vous faites confiance à cette copie, ouvrez Terminal dans le dossier
parent du dossier extrait et exécutez la commande suivante.

xattr -dr com.apple.quarantine "ME-Setup"

Dans Terminal, depuis le dossier extrait, vous pouvez aussi utiliser

./ME-Setup.command --cli --help
./ME-Setup --cli cook --chapters base --game "/chemin/jeu" --output "$HOME/ux0_data_ready"
./ME-Setup --cli verify --output "$HOME/ux0_data_ready"
./ME-Setup --cli shrink --dry-run --output "$HOME/ux0_data_ready"

Mise à jour du tutoriel seul (~95 Mo) sur une installation v0.0.3 ou v0.0.4

Fermez le jeu et sauvegardez vos données. Choisissez la mise à jour du
tutoriel dans l’application ou utilisez --tutorial-only. Prévoyez 2 Go de
travail sur le Mac et au moins 220 Mo libres à destination. Sélectionnez
une seule destination existante, par exemple votre copie sur le Mac.

./ME-Setup --cli cook --tutorial-only --game "/chemin/jeu" --output "$HOME/ux0_data_ready"

Pour mettre la carte à jour directement, remplacez --output et son chemin
par --usb "/Volumes/PS Vita" ou --ftp 192.168.1.25:1337. Utilisez l’adresse
affichée par VitaShell sur un réseau privé de confiance. Le FTP n’est pas
chiffré. La v0.0.5 corrige le listage des dossiers, la suppression et le
renommage avec le serveur FTP de VitaShell. Attendez la fin des contrôles
avant d’arrêter le serveur. Après une coupure, relancez avec la même
destination et le même mode pour reprendre. Une ancienne copie envoyée
ensuite pourrait écraser cette mise à jour. Installez le VPK correspondant
séparément.

Transfert USB de la copie préparée

Dans VitaShell, activez le mode USB. Sélectionnez la racine du volume monté
dans /Volumes, contenant app ou data. Sauvegardez vos données avant envoi.
Avec plusieurs volumes possibles, indiquez explicitement la racine.

./ME-Setup --cli transfer --output "$HOME/ux0_data_ready" --usb "/Volumes/PS Vita"
./ME-Setup --cli verify --output "/Volumes/PS Vita"
./ME-Setup --cli shrink --dry-run --output "/Volumes/PS Vita"

Remplacez PS Vita par le nom réel du volume. Pour une détection automatique,
utilisez --usb sans chemin. Éjectez le volume avant de débrancher le câble.
