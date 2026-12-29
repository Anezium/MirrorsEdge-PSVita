# Mirror's Edge persistent profile and menu layer

`src/core/me_save.*` and the optional profile path in `src/core/me_hud.*` are
self-contained. They do not require changes to the VM, world, parkour, or
checkpoint systems. The intended Vita directory is:

```text
ux0:data/MirrorsEdge/save/profile.sav
```

The enhanced menus are deliberately opt-in. Constructing `MeHud` exactly as
before keeps the legacy menu layout used by the original runtime tests. Calling
`MeHud::bind_profile()` enables the Mirror's Edge title menu, pause Options
submenu, option persistence, and saving toast.

## Profile binary format v1

`profile.sav` is exactly 144 bytes, little-endian, deterministic, and padded
with zeroes. No host struct layout, pointer, or endian-dependent value is
written.

| Offset | Size | Contents |
| --- | ---: | --- |
| 0 | 4 | ASCII `MEP1` |
| 4 | 2 | Format version, uint16, currently `1` |
| 6 | 2 | Reserved, zero |
| 8 | 4 | Total file size, uint32, currently `144` |
| 12 | 4 | IEEE CRC32, uint32. The CRC covers the complete file with these four bytes treated as zero. |
| 16 | 1 | `MePerfMode`: `0` Performance60, `1` Quality30 |
| 17 | 1 | `0` for French, `1` for every other language. The name of the one that the player chose is in `settings.sav` (`core/me_language.h`) |
| 18 | 1 | Look sensitivity in tenths, `5..20` for `0.5..2.0` |
| 19 | 1 | Flags: bit0 invert Y, bit1 subtitles, bit2 dot reticle, bit3 SP00 complete, bit4 saved pawn pose valid |
| 20 | 1 | Audio volume, `0..100` in steps of 10 |
| 21 | 1 | Best completed SP00 challenge index/byte |
| 22 | 1 | `MeChapter`: `0` SP00, `1` SP01 |
| 23 | 1 | Reserved, zero |
| 24 | 4 | `total_play_seconds`, uint32 |
| 28 | 1 | Checkpoint byte length, `0..64` |
| 29 | 3 | Reserved, zero |
| 32 | 64 | Checkpoint name bytes, zero-padded |
| 96 | 16 | Saved pawn `x,y,z,yaw` as four little-endian IEEE-754 float32 values when valid; otherwise all zero |
| 112 | 32 | Reserved, zero |

The table offsets above are absolute file offsets. Payload-relative layout is
kept in `me_save.cpp` next to the encoder and decoder; do not edit one without
the other. Unknown versions, wrong sizes, bad magic, nonzero reserved bytes,
out-of-range enum/range bytes, nonzero padding, non-finite poses, and CRC
mismatches are rejected.

`me_perf_video_mode()` exposes the rendering metadata:

| Mode | Internal target | Frame pacing |
| --- | --- | --- |
| `Performance60` | 960×544 | One refresh per frame, up to 60 FPS |
| `Quality30` | 960×544 | Two refreshes per frame, up to 30 FPS |

Both modes use the native 3D target and the same HUD. A change in the pause
menu takes effect on the next render job. Frames already queued keep the
previous interval. Actual cadence depends on simulation and GPU load.

## Atomic write and recovery contract

`save_me_profile(dir, profile, error)`:

1. validates every ranged field before touching the filesystem;
2. creates missing parent directories (`sceIoMkdir` on Vita, `mkdir` on host);
3. writes all 144 bytes to `profile.sav.tmp`;
4. syncs and closes that temporary file;
5. if the current primary is complete and valid, copies it to
   `profile.sav.bak` through its own synced temporary file;
6. renames `profile.sav.tmp` to `profile.sav` and syncs the containing
   directory/device.

`load_me_profile(dir, out, error)` tries the primary first, then the backup.
A missing, truncated, malformed, or CRC-invalid primary therefore does not
erase progress. If neither file is readable, `out` is reset to
`default_me_profile()` and the function returns false. A successful backup
fallback still returns true.

`reset_me_profile_progress()` clears only campaign/progress fields. Graphics,
language, camera, reticle, subtitles, and volume survive the reset.

## Menu flows

### Legacy mode

No `bind_profile()` call: the original pause and main menu item layout is
unchanged. This is the compatibility mode used by `test_me_hud`,
`test_me_vita_glue`, `tools/me_world.cpp`, and current `scene_app.cpp` glue.

### Profile-bound title menu

`hud.main_menu(sp01_available)` shows:

```text
MIRROR'S EDGE

Continuer / Continue
SP00 - Entraînement / SP00 - Training      ([OK] badge when complete)
SP01 - Prologue
Options
```

The white panel, charcoal type, and `#D91E2A` Runner Vision bar are generated
as HUD rectangles. Saved SP00 completion and the active checkpoint name are
shown in the lower status area. Cross returns `Continue`, `StartSP00`,
`StartSP01`, or enters Options.

### Pause menu

A profile-bound pause contains Resume, checkpoint restart when available,
Restart, Options, and Quit. The resume-only tutorial mode keeps its restricted
flow but still exposes Options. Circle/Start resumes as before.

### Options submenu

Options is reachable from both Main and Pause. Up/Down selects; Left/Right or
Cross edits; Circle/Start returns to the originating menu.

| Row | Values |
| --- | --- |
| Mode graphique / Graphics mode | Performance (60 FPS) ↔ Qualité/Quality (30 FPS) |
| Langue / Language | Français (FRA) ↔ English (INT) |
| Sensibilité / Sensitivity | 50% to 200%, 10% steps |
| Axe Y inversé / Invert Y axis | Non/Off ↔ Oui/On |
| Sous-titres / Subtitles | Oui/On ↔ Non/Off (also hides active captions immediately) |
| Réticule / Reticle | Point/Dot ↔ Aucun/Off |
| Volume audio / Audio volume | 0% to 100%, 10% steps |

Actions are appended after the legacy enum values: `Continue`, `Options`,
`PerformanceMode`, and `OptionChanged`. Language edits still return `Language`.

If a save directory is bound, every successful edit synchronously writes the
144-byte profile and raises the localized `SAUVEGARDE...` / `SAVING...` toast
through `notify_saved(900)`. `notify_saved(duration_ms)` is public so explicit
checkpoint/profile writes can use the same non-intrusive badge.

## Copy-paste wiring guide

The snippets are intentionally small because `me_main.cpp` and `scene_app.cpp`
are owned by another integration lane.

### 1. Boot/profile ownership in `me_main.cpp`

Add the include:

```cpp
#include "core/me_save.h"
```

In `render_sp00`, declare the profile at function scope, immediately after
`amr::vita::SceneAppOptions options;`. It must outlive `run_scene_app`; do not
declare it inside the `if (live)` block because that block closes before the
scene run:

```cpp
amr::MeProfile profile;
std::string save_error;
if (!amr::load_me_profile(amr::kMeVitaSaveDir, profile, save_error)) {
    report(file, "ME profile fallback: " + save_error);
    // load_me_profile has already reset `profile` to defaults.
}
```

Replace the existing `options.render_scale = 2.f / 3.f;` assignment with the
initial video mode, still before renderer creation:

```cpp
const auto video = amr::me_perf_video_mode(profile.perf_mode);
options.render_scale = video.render_scale;
options.presentation.sync = profile.perf_mode == amr::MePerfMode::Quality30
    ? amr::vita::PresentationOptions::Sync::Queue
    : amr::vita::PresentationOptions::Sync::Gpu;
```

Bind the non-owning profile inside the live branch, immediately after creating
the HUD:

```cpp
options.me_hud = &session->enable_hud(profile.language);
auto* hud = options.me_hud;
hud->bind_profile(&profile, amr::kMeVitaSaveDir);
audio.set_master_volume(profile.audio_volume / 100.0f);
```

The constructor language remains a compatibility fallback; `bind_profile()` is
the authoritative application of the saved language and reticle.

### 2. Forward Left/Right in `scene_app.cpp`

The existing paused-menu input block currently forwards Cross, Circle, Up, and
Down. Add the horizontal edges after Down:

```cpp
else if (pressed & SCE_CTRL_LEFT) menu_key(MeHudKey::Left);
else if (pressed & SCE_CTRL_RIGHT) menu_key(MeHudKey::Right);
```

### 3. Apply sensitivity and invert Y before `tick_pad`

`PadSample` axes are bytes centered on 128. Scale the signed stick error rather
than the byte itself:

```cpp
auto shape_axis = [](int value, float sensitivity, bool invert) {
    const int centered = value - 128;
    const int scaled = int(std::lround(centered * sensitivity * (invert ? -1.0f : 1.0f)));
    return std::max(0, std::min(255, 128 + scaled));
};
sample.rx = shape_axis(sample.rx, profile.look_sensitivity, false);
sample.ry = shape_axis(sample.ry, profile.look_sensitivity, profile.invert_y);
```

In integration, `profile` can be read through `hud->profile()` if the variable
is not otherwise in scope.

### 4. Apply audio volume after option edits

`MeHud` stores the value but deliberately does not own `MeAudioBridge`. After
`press_hud`, apply:

```cpp
if (action == MeHudAction::OptionChanged)
    options.me_audio->set_master_volume(hud->profile()->audio_volume / 100.0f);
```

`press_hud` currently discards the return value in the local lambda in
`scene_app.cpp`; keep the returned action in a local when wiring this.

### 5. Apply performance mode changes at a scene boundary

Renderer scale and presentation sync are initialization-time properties. When
`press_hud` returns `PerformanceMode`, the profile has already been persisted.
The safe integration is to set a `restart_scene_for_video_mode` flag, return to
the title/chapter transition, tear down the renderer, and re-enter with:

```cpp
const auto video = amr::me_perf_video_mode(hud->profile()->perf_mode);
options.render_scale = video.render_scale;
options.presentation.sync = hud->profile()->perf_mode == amr::MePerfMode::Quality30
    ? amr::vita::PresentationOptions::Sync::Queue
    : amr::vita::PresentationOptions::Sync::Gpu;
```

Do not mutate `Renderer::render_scale_` directly mid-frame: the offscreen target
is sized during renderer initialization/scene upload.

### 6. Campaign progress writes

Update the same `MeProfile` object when the game owner observes authoritative
progress events, then call:

```cpp
std::string why;
if (amr::save_me_profile(amr::kMeVitaSaveDir, profile, why))
    hud->notify_saved(900);
else
    report(file, "ME profile save failed: " + why);
```

Typical updates:

```cpp
profile.sp00_completed = true;
profile.sp00_best_challenge = challenge_byte;
profile.current_chapter = amr::MeChapter::SP01;
profile.last_checkpoint_name = checkpoint_name;  // max 64 bytes
profile.saved_pawn_pos = {x, y, z, yaw, true};
profile.total_play_seconds += elapsed_seconds;
```

For a new-game/reset flow, preserve options with:

```cpp
amr::reset_me_profile_progress(profile);
```

## Verification surface

`tests/unit/test_me_save_hud.cpp` covers:

- deterministic roundtrip and exact 144-byte layout;
- nested directory creation and validation failures;
- backup fallback after CRC corruption and truncation;
- default fallback after total corruption/absence;
- FRA and INT options navigation;
- Performance/Quality toggling;
- sensitivity and volume clamping;
- Main → Options → Pause flow;
- immediate persistence and toast countdown;
- title/pause/options/toast rectangle bounds and `MeHudGxm` capacity.

The GXM path keeps its display-list storage preallocated. `MeHudGxm::update`
rejects overflowing rect lists rather than partially rendering them, and the
unit test checks generated menus against `MeHudGxm::max_quads`.

## With the real menus

The scripts of the game own the options and the place in the story: they keep them in `settings.sav`, and what
`profile.sav` can hold is written there too. When the profile is read, `profile.sav` wins for an option that differs,
and the furthest checkpoint wins for the story. So both menus can take turns on one save. Volumes of music and voices,
brightness, contrast, difficulty, runner vision and the controller type exist only in `settings.sav`.
`tools/me_settings_check.py` and `tools/me_save_check.py` check it, on saves that they make themselves.
