# Mirror's Edge (2008) for PlayStation Vita

This port by **Anezium** is powered by **VitaUE3**, a custom Unreal Engine 3 runtime and offline cooker built in C++17 for multiple UE3 games on PS Vita. The runtime renders directly through `SceGxm`. The cooker converts your PC game files into a format the Vita can load.

**No copyrighted game files are included.** Use the [player setup tool](#quick-setup-for-players) (`tools/user_setup/`) to convert your own legally owned PC copy.

## What Works

- **Full story campaign** from the Prologue (*Edge*) through Chapter 9 (*The Shard*), playable on real PS Vita hardware.
- **Native 960×544 rendering** through `SceGxm` without an OpenGL wrapper, targeting **30 FPS**.
- **Parkour physics** alongside gunplay and close-quarters combat (CQC) disarms.
- **UE3 systems** including the retail UnrealScript VM, Kismet, Matinee, AnimTree and level streaming.
- **Subtitles, audio and game saves** throughout the campaign.

## Quick Setup for Players

You'll need a PS Vita running HENkaku or Ensō, VitaShell with USB or FTP access, and a legally owned PC installation of *Mirror's Edge (2008)*.

1. **Convert the PC game files.** Open `ME-Setup.exe` on your PC, select your game installation, choose `all` for the full campaign and click **Prepare**. See `docs/PLAYER_SETUP.md` for language and transfer options.
2. **Install the app.** Choose **Send VPK only** in the setup tool, then open `ux0:me_vita.vpk` in VitaShell to install it.
3. **Transfer the game data.** With the game closed, use the setup tool to send the prepared `data` folder to `ux0:data/` over USB or FTP. The tool never overwrites your saves in `ux0:data/me/save/`.

For compatible updates, repeat **step 2** only. The new `.vpk` is about 6 MB. You can keep your existing game data unless the release notes call for a fresh conversion.

## Known Limitations

- **PC versions.** GOG 1.01 (build `41238`) is verified. The setup tool detects Steam and EA App installations, but both still need end-to-end testing.
- **Checkpoint reloads.** After a death, the screen can stay black for 4–8 seconds at demanding checkpoints. Faster reloads are planned.
- **Chapter 2 water.** Water distortion is off by default for performance. To enable it, create an empty `ux0:data/me/water_bend.flag` file before launching the game.
- **Visuals.** The rooftop AC fans in Chapter 5 and the brightness of the Chapter 9 car park still need work to match the PC version.
- **Languages.** An upcoming build will add separate text and voice language selectors to Options.

## Building from Source

Install CMake 3.16 or newer, Ninja and VitaSDK (GCC 15.2). Set `VITASDK` to your SDK directory and run these commands from the repository root.

```sh
export VITASDK=/path/to/vitasdk
export PATH="$VITASDK/bin:$PATH"
cmake -S . -B build/vita -G Ninja -DCMAKE_BUILD_TYPE=Release -DME_VITA=ON
ninja -C build/vita -j1
```

The build produces `build/vita/me_vita.vpk`. Game data is prepared separately in [Quick Setup](#quick-setup-for-players).

## Credits and Tools

- **EA / DICE** — Original game.
- **VitaSDK** — ARMv7 toolchain, headers and stubs.
- **stb_vorbis** by Sean Barrett — Vorbis audio decoding (public domain or MIT).
- **meshoptimizer** by Arseny Kapoulkine — Mesh optimization (MIT).
- **liblzo2** — Offline package decompression in the PC cooking tools.
- **FFmpeg** — Offline video conversion.
- **Ghidra** — Reverse engineering.
- **VitaShell** by TheFloW and **vitastream** by xerpi — File transfers and video streaming.
- **Req** — The Prologue kickglitch route showcased in the TAS demo.

## Support

This port is free and open source. If you enjoy it and want to support my PlayStation Vita ports and **VitaUE3**, you can support me on Ko-fi or GitHub Sponsors (completely optional):

<a href="https://ko-fi.com/anezium" target="_blank"><img height="36" style="border:0px;height:36px;" src="https://storage.ko-fi.com/cdn/kofi4.png?v=6" border="0" alt="Buy Me a Coffee at ko-fi.com" /></a>
<a href="https://github.com/sponsors/Anezium" target="_blank"><img height="36" src="https://img.shields.io/badge/Sponsor-GitHub%20Sponsors-ea4aaa?style=for-the-badge&logo=githubsponsors&logoColor=white" alt="Sponsor on GitHub" /></a>

## Legal Disclaimer and License

This project is not affiliated with or endorsed by Electronic Arts or DICE. No copyrighted game assets are included in this repository or in any release package.

This port is licensed under the **GNU General Public License v3.0**. See [LICENSE](LICENSE).
