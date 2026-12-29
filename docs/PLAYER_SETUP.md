# Mirror’s Edge · PS Vita

[Français](#français) · [English](#english) · [CLI](#cli) · [Windows](#windows)

## Français

**Utilisez votre propre installation PC.** Installez le jeu complet depuis votre bibliothèque GOG, Steam ou EA App / Origin. Installez aussi les films et les langues voulues. Si un fichier manque, utilisez la vérification ou la réparation du client. L’outil lit les paquets localement sans lancer le jeu. Gardez les fichiers PC, le dossier préparé et les sauvegardes pour vous.

**Compatibilité.** GOG 1.01 jpfix (41238) a été vérifié sur le vrai jeu pour la [référence PC du projet](ME_GOG_41238.md). Le nouveau parcours de bout en bout a été testé avec des données synthétiques et des outils factices. Steam et EA App sont détectés et contrôlés sur le format UE3 (536, 43). La validation sur une vraie copie Steam et les essais EA App restent à faire. La présence du bon en-tête ne garantit pas la compatibilité de chaque carte.

1. Décompressez l’archive de test sur le PC. Gardez **ME-Setup.exe** et **cook-tools** ensemble. Ouvrez l’application, sélectionnez **fr** puis le dossier qui contient **TdGame** et **Engine** si la détection ne le trouve pas. Le voyant vert confirme les vérifications préliminaires.
2. Choisissez les langues disponibles, par exemple `FRA` pour les textes et `INT` pour les voix anglaises. Sur Steam en anglais seul, gardez `INT` pour les deux. Le japonais peut être détecté mais le convertisseur Vita actuel ne le prend pas en charge. Pour limiter la taille, entrez `base` (tutoriel, Edge et Flight) ou `sp02,sp03` (base incluse). `all` demande tous les chapitres. Choisissez un dossier de sortie neuf hors du jeu et du dépôt, sur un disque disposant de suffisamment de place. Cliquez sur **Préparer**. L’espace calculé est une estimation qui inclut les fichiers temporaires.
3. Fermez le jeu sur Vita. Dans VitaShell, activez l’USB sur **ux0**, choisissez la racine du lecteur contenant **app** ou **data**, puis **Envoyer en USB**. Attendez la fin et éjectez le lecteur avant de débrancher. Pour le Wi-Fi, activez le FTP de VitaShell sur un réseau privé de confiance, saisissez son adresse telle que `192.168.1.25:1337`, puis **Données par FTP**. Le FTP circule en clair. Coupez-le ensuite.

Pour une carte SD ou un téléphone, ouvrez le dossier préparé et copiez son dossier **data** à la racine de **ux0** en fusionnant les dossiers. Ne remplacez jamais un dossier entier. Les contrôles automatiques du transfert ne couvrent pas les copies manuelles. Les données vont dans `ux0:data/me`. Les sauvegardes du jeu restent dans `ux0:data/me/save`.

**Premier lancement et mises à jour.** Envoyez le VPK de la version correspondante avec **Envoyer le VPK seul**, puis ouvrez `ux0:me_vita.vpk` dans VitaShell pour l’installer. Pour une mise à jour compatible, par exemple g31 vers g32 annoncée à environ 6 Mo, répétez seulement cette opération. La taille dépend de la build. Si la note de version demande une nouvelle cuisson, utilisez le nouveau dossier **cook-tools** et une nouvelle sortie. Ne désinstallez pas le jeu pour effectuer la mise à jour.

**En cas de coupure**, relancez le même transfert. L’outil reprend les préfixes vérifiés des fichiers temporaires et écrit `setup.receipt` en dernier. Il ne supprime pas les anciens chapitres ou langues, même si vous réduisez la sélection. L’USB relit les fichiers et compare les empreintes des sauvegardes avant et après. Le FTP vérifie les fichiers reçus puis réutilise le reçu et les tailles pour les suivants. En cas de doute, contrôlez la carte par USB avec `verify`.

## English

**Use your own PC installation.** Install the full game from your GOG, Steam or EA App / Origin library, including movies and the language packs you want. Use the store client’s verify or repair option for missing files. Setup reads local packages without launching the game. Keep your PC files, prepared data and saves private.

**Compatibility.** GOG 1.01 jpfix (41238) was verified on the real game for the project’s [PC baseline](ME_GOG_41238.md). The new setup workflow was exercised with synthetic data and stand-in tools. Steam and EA App are detected and checked for UE3 (536, 43). A real Steam copy and an EA App installation still need testing. Matching headers alone cannot confirm every map works.

1. Extract the test release on your PC. Keep **ME-Setup.exe** beside **cook-tools**. Open the app and select **en**. If detection misses your copy, browse to the folder containing **TdGame** and **Engine**. Green indicates that preliminary checks passed.
2. Choose installed text and voice codes. Use `INT` for both on an English-only Steam installation. Japanese can be detected but the current Vita converter cannot select it. Choose `base` for the tutorial, Edge and Flight, `sp02,sp03` to add two chapters, or `all` for the full campaign. Select a fresh output folder outside the game and repository. Check the estimated space including temporary files, then select **Prepare**.
3. Close the game on Vita. In VitaShell enable USB for **ux0**, select the drive root containing **app** or **data**, then **Send USB**. Wait for completion and safely eject the drive. For Wi-Fi, start VitaShell FTP on a trusted private network, enter the displayed address such as `192.168.1.25:1337`, then **Send data via FTP**. FTP is unencrypted. Turn it off afterwards.

For an SD card or phone, open the output folder and merge **data** into the root of **ux0**. Never replace whole directories. Manual copies bypass automatic transfer checks. Data belongs in `ux0:data/me`. Game saves stay in `ux0:data/me/save`.

**First launch and updates.** Choose **Send VPK only** with the matching build, then open `ux0:me_vita.vpk` in VitaShell to install it. For a compatible update such as a roughly 6 MB g31 to g32 test build, repeat only this step. Actual size varies. If the release notes require a fresh cook, use the matching **cook-tools** and a new output directory. Leave the existing app installed.

**After an interruption**, repeat the same transfer. Verified partial files can resume. Setup writes `setup.receipt` last and never prunes old chapters or languages. USB reads back the files and compares save hashes before and after transfer. FTP checks uploads, then uses the previous receipt and sizes to skip unchanged files. To check for damage of the same size, use `verify` over USB.

## CLI

Python 3.12 depuis la racine du dépôt, sans dépendance pip. Sans Tk ou écran, l’aide s’affiche. Remplacez les chemins et l’adresse par les vôtres. La sortie par défaut est `~/ux0_data_ready`. `plan` et `cook --dry-run` n’écrivent aucune donnée. Utilisez `--json` pour les scripts. Les codes de sortie sont 0 pour succès, 1 pour échec, 2 pour erreur de syntaxe et 130 pour annulation.

Run Python 3.12 from the repository root. No pip dependencies at runtime. Without Tk or a display the tool prints help. Substitute your own paths and address. Output defaults to `~/ux0_data_ready`. Both `plan` and `cook --dry-run` leave the destination untouched. Add `--json` for scripts. Exit codes are 0 for success, 1 for failure, 2 for usage and 130 for cancellation.

```sh
python3 -m tools.user_setup --lang fr
python3 -m tools.user_setup --cli detect --lang en --json
python3 -m tools.user_setup plan --game "/games/Mirror's Edge" --chapters base --lang fr
python3 -m tools.user_setup cook --game "/games/Mirror's Edge" --tools-dir ./cook-tools --text-langs INT --voice-langs INT --chapters base
python3 -m tools.user_setup verify
python3 -m tools.user_setup transfer --usb /Volumes/VITA
python3 -m tools.user_setup verify --output /Volumes/VITA
python3 -m tools.user_setup transfer --ftp 192.168.1.25:1337
python3 -m tools.user_setup transfer --ftp 192.168.1.25:1337 --vpk ./me_vita.vpk
python3 -m tools.user_setup transfer --export-dir /media/SD
```

`--output` désigne la racine au-dessus de `data/me/setup.manifest.json`. `--usb` sans chemin exige un seul volume candidat. Les textes CZE, HUN et POR utilisent les voix INT. Pour toute autre langue sans sa banque de voix, incluez INT. Les textes anglais de base restent nécessaires.

`--output` names the root above `data/me/setup.manifest.json`. A bare `--usb` requires exactly one candidate volume. CZE, HUN and POR use INT voices. Include INT whenever a selected text has no matching voice bank. Base English texts are still required.

## Windows

**Pour les responsables de version.** Depuis la racine du dépôt, avec Python 3.12 pour Windows, Tk et PyInstaller installé uniquement pour la fabrication. Placez les convertisseurs Windows précompilés de la même révision dans un dossier **cook-tools** neuf, sans données du jeu. La commande conserve la console pour le mode CLI. Testez le paquet sur Windows avant publication.

**For release maintainers.** Run from the repository root with Windows Python 3.12, Tk and build-time PyInstaller. Start with a clean **cook-tools** folder of matching Windows host binaries. The console remains available for CLI use. Test the bundle on Windows before publishing it.

```powershell
py -3.12 -m PyInstaller --onefile --name ME-Setup --paths . --paths tools --paths tools/deploy --additional-hooks-dir tools/user_setup tools/user_setup/__main__.py
Copy-Item -Recurse -Path .\cook-tools -Destination .\dist\cook-tools
.\dist\ME-Setup.exe --cli detect --lang en --json
```

**Contenu requis / Required contents** (`.exe` sous Windows / on Windows)

```text
cook-tools/
  amr_body_cook  amr_scene_lod_build  me_cook_assets  me_cook_scene
  me_cook_collision  me_sp01_cook  me_cook_characters  me_cook_menus
  me_cook_ui  me_cook_particles  me_cook_loading_film  me_cook_audio
  me_cook_captions  me_pack_textures  me_stream_cook  me_stream_pack
  me_mirror_pack  ffmpeg  ffprobe
  generated/collision_revision.h
  lzo2.dll
```

Ajoutez les bibliothèques nécessaires aux binaires. Les convertisseurs de textures doivent lire le LZO, et FFmpeg doit décoder le Bink et encoder H.264/AAC. Sur Mac ou Linux, installez liblzo2. Le paquet n’inclut ni les entrées privées des recettes ni les listes privées d’amélioration de textures. Le reçu joueur est distinct du reçu de qualification d’une build. Ne distribuez aucun fichier commercial, aucune capture, aucune sauvegarde et aucun dossier de sortie.

Include the binaries’ runtime libraries. Texture tools need LZO support, and FFmpeg must decode Bink and encode H.264/AAC. Install liblzo2 on macOS or Linux. Private recipe inputs and private texture enhancement lists are excluded. The setup receipt is separate from build qualification. Never distribute commercial assets, captures, saves or cooked output.
