# Set up Mirror’s Edge on PS Vita

The VitaUE3 version of Mirror’s Edge needs two things on your Vita. The VPK installs the application, and ME-Setup converts data from your own PC installation. Keep your game files, prepared data and saves private.

## Compatibility

- **GOG 1.01 jpfix (41238)** is the [verified PC baseline](ME_GOG_41238.md). The Edge stage also passed with only `INT` in both localization folders on a test copy of this installation.
- **Steam** still needs a complete test by a Steam owner using a real installation. The English-only test used GOG files.
- **EA App / Origin** detection is available. End-to-end testing is pending.

Setup checks key UE3 packages for version 536 and licensee version 43. Passing these checks does not guarantee that every map will work.

## Prepare the game data

1. Install the full PC game, including movies and the language packs you want. If files are missing, use the store client’s verify or repair option. Setup reads the packages locally without starting the game.
2. Extract the release on your PC. Keep **ME-Setup.exe** next to **cook-tools**. Open the app and select **Detect PC game**. If necessary, browse to the folder containing **TdGame** and **Engine**. A green check means the preliminary checks passed.
3. Choose text and voice languages from those detected. For English only, use `INT` for both. For French text with English audio, choose `FRA` for text and `INT` for voice. Each voice language except `INT` needs matching selected text. Include `INT` voices for any text without its own dub, including `CZE`, `HUN` and `POR`. The English base texts must be installed. Setup can detect Japanese, but the converter does not support it yet.
4. Choose `base` for the tutorial, Edge and Flight. Enter `sp02,sp03` to add two chapters to the base, or `all` for the campaign. Choose a fresh output folder outside the game and repository. Check the estimated disk space, which includes temporary files, then select **Prepare**.

The interface starts in English. Select `fr` in the app or use `--lang fr` on the command line for French. This setting is independent of the game languages.

### Disk space

| Selection | Free PC space during conversion (estimate) | Data kept on Vita (estimate) |
| --- | ---: | ---: |
| `base` | 10 GB | 4 GB |
| `all` | 45.2 GB | 19.6 GB |

These are decimal GB. The PC estimate includes the staged output and temporary files. Setup checks the free space on the output drive. If Windows cannot create a directory link, Setup also checks for room to copy `TdGame/CookedPC` into scratch. Chapter sizes and language packs vary. Leave some extra room for the VPK and saves on Vita.

Setup checks the complete cook first. It then keeps the first copy of each repeated zone package in the chapter’s load order and compares SHA-256 hashes before removing duplicates. Files from different chapters stay separate.

### Update just the tutorial on v0.0.3 or v0.0.4

Close the game. Extract the complete v0.0.5 release in a new folder and run its **ME-Setup**.
Choose your PC game and **Update tutorial only (~95 MB)**. Allow 2 GB on the PC temporary drive
and at least 220 MB free at the destination. Setup checks the actual update size. Movies, voice
packs and a new conversion of the other chapters are unnecessary.

- **PC copy** updates your prepared data. Select the output folder containing `data/MirrorsEdge`
  or that game data folder itself. Then send the updated copy by USB or FTP.
- **USB / card** updates the existing installation directly. Select the mounted drive or the
  game data folder. Wait for **Done** and safely eject the drive before disconnecting.
- **FTP** updates the installation directly over VitaShell. Use a trusted private network,
  enter the displayed address and leave the server running until **Done**. Then stop FTP.
  If the server cannot report free space, Setup uploads and checks the temporary files
  before replacing any installed file.

Use the same mode and destination again after an interruption. Leave the game closed until
Setup finishes recovery and verification. If the recovery log is damaged, preserve the backup
folder and the installation together. Keep your PC copy current before sending it again.
An older copy can overwrite the update. The update preserves saves, other chapters, collision
and character data. Install the matching VPK separately.

```powershell
.\ME-Setup.exe --cli cook --tutorial-only --game "C:\Games\Mirror's Edge" --output "C:\ux0_data_ready"
.\ME-Setup.exe --cli cook --tutorial-only --game "C:\Games\Mirror's Edge" --usb F:\
.\ME-Setup.exe --cli cook --tutorial-only --game "C:\Games\Mirror's Edge" --ftp 192.168.1.25:1337
```

### Shrink existing v0.0.3 data

You can reclaim about 20 GB on a full campaign without running the converters again. Close the game and any transfer tools. In **Output**, select the folder containing `data/MirrorsEdge/setup.manifest.json` or the root of the mounted VitaShell USB drive. Click **Shrink existing data (~20 GB saved)**. Check the path in the confirmation window before choosing **Yes**. Shrink deletes duplicate `.upk` files with identical SHA-256 hashes. Back up your saves and data first or be prepared to convert again after an interruption.

To preview the file count and space savings, run the first command below. Replace the example folder with your own output folder or drive root.

```powershell
.\ME-Setup.exe --cli shrink --output "D:\ux0_data_ready" --dry-run
.\ME-Setup.exe --cli shrink --output "D:\ux0_data_ready"
.\ME-Setup.exe --cli verify --output "D:\ux0_data_ready"
```

Both modes read and verify the data, which can take about 15–35 minutes over USB depending on the amount of data and drive speed. Leave the drive connected until Setup finishes. If disconnected, reconnect the same drive and run **Shrink existing data** again to recover the interrupted operation. A preview never changes files. Setup updates the manifest and any existing transfer receipt, leaves saves alone and reports zero removals on a second run.

## Install the application

**The VPK must include the LiveArea images before the first installation in VitaShell.** Use the VPK that matches your release. Copying game data later will not install the artwork.

Close the game. Start VitaShell’s FTP server on a trusted private network and enter the displayed address, such as `192.168.1.25:1337`, in ME-Setup. Select **Send VPK only**. ME-Setup checks that the VPK declares title ID `MEDGE0001` before connecting. Then open `ux0:me_vita.vpk` in VitaShell to install it. FTP is unencrypted. Turn it off when you finish transferring files.

For a compatible update, install the new VPK over the existing application. Leave the game installed. If the release notes require a new conversion, use the matching **cook-tools** and a fresh output folder.

## Transfer the data

Close the game before transferring. ME-Setup copies `data/MirrorsEdge/` to `ux0:data/MirrorsEdge/` and leaves `ux0:data/MirrorsEdge/save/` untouched.

- **USB** — In VitaShell, enable USB for **ux0**. In ME-Setup, select the drive root containing **app** or **data**, then **Send USB**. Wait for completion and safely eject the drive before disconnecting.
- **Wi-Fi** — Connect to VitaShell as described above, then select **Send data via FTP**.
- **SD card or phone** — Select **Open output folder** and merge **data** into the root of **ux0**. Never replace whole directories. Manual copies bypass automatic transfer checks.

After an interruption, repeat the same transfer. Setup can resume partial files after verifying the existing bytes. It removes an obsolete developer `build.receipt` and writes `setup.receipt` last. When you transfer reduced data over an older installation, Setup checks both copies on the card by SHA-256 before deleting duplicates listed in the old manifest. This can take longer over FTP. It leaves older chapters and languages in place.

USB reads files back and compares save hashes before and after the transfer. FTP checks new uploads, then uses the previous receipt and file sizes to skip unchanged files. To detect damage that leaves a file’s size unchanged, run `verify` over USB.

## Command line

Run Python 3.12 from the repository root. No pip dependencies are required at runtime. Without Tk or a display, launching without a command prints help. Substitute your own paths and address.

```sh
python3.12 -m tools.user_setup
python3.12 -m tools.user_setup --lang fr
python3.12 -m tools.user_setup detect --json
python3.12 -m tools.user_setup plan --game "/games/Mirror's Edge" --chapters base
python3.12 -m tools.user_setup cook --game "/games/Mirror's Edge" --tools-dir ./cook-tools --text-langs INT --voice-langs INT --chapters base
python3.12 -m tools.user_setup verify
python3.12 -m tools.user_setup shrink --output ~/ux0_data_ready --dry-run
python3.12 -m tools.user_setup shrink --output ~/ux0_data_ready
python3.12 -m tools.user_setup transfer --ftp 192.168.1.25:1337 --vpk ./me_vita.vpk
python3.12 -m tools.user_setup transfer --usb /Volumes/VITA
python3.12 -m tools.user_setup verify --output /Volumes/VITA
python3.12 -m tools.user_setup transfer --ftp 192.168.1.25:1337
python3.12 -m tools.user_setup transfer --export-dir /media/SD
```

`--output` specifies the root above `data/MirrorsEdge/setup.manifest.json` and defaults to `~/ux0_data_ready`. A bare `--usb` requires exactly one candidate volume. Both `plan` and `cook --dry-run` leave the destination untouched. Add `--json` for scripts. Exit codes are 0 for success, 1 for failure, 2 for usage errors and 130 for cancellation.

## Build the Windows bundle

Release maintainers need Python 3.12 for Windows, Tk and PyInstaller. Run these commands from the repository root with a clean **cook-tools** folder of matching Windows binaries. The console remains available for CLI use. Test the bundle on Windows before publishing it.

```powershell
py -3.12 -m PyInstaller --onefile --name ME-Setup --paths . --paths tools --paths tools/deploy --additional-hooks-dir tools/user_setup tools/user_setup/__main__.py
Copy-Item -Recurse -Path .\cook-tools -Destination .\dist\cook-tools
.\dist\ME-Setup.exe --cli detect --lang en --json
```

Include the following files in **cook-tools**. Use the `.exe` extension for Windows executables.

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

Include the binaries’ runtime libraries. Texture tools need LZO support, and FFmpeg must decode Bink and encode H.264/AAC. Install liblzo2 on macOS or Linux. Exclude private recipe inputs and texture enhancement lists. The player setup receipt is separate from build qualification. Never distribute commercial assets, captures, saves or cooked output.
