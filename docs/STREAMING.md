# Level streaming (the first level)

`Chapter1_L1_P` is the persistent level (`WorldInfo`), but most of the orphanage
is cooked as separate sublevel packages listed in `WorldInfo.StreamingLevels`.
This file records the inventory, the engine order recovered from the game's
classes and recompiled functions, and what `src/core/streaming.cpp` implements.
The engine function names below are the ones the cooked classes' `cpptext`
declares (`USeqAct_*`, `ULevelStreaming`, `ULevelStreamingVolume`); the Xbox 360
binary carries no C++ symbols, so each row also names the object data that pins
the behaviour (class fields, Kismet inputs, volume geometry).

## Inventory

`WorldInfo_4` (the `Chapter1_L1_P` persistent level) holds 34 `Engine.LevelStreamingKismet`
objects. Every one has `bShouldBeLoaded=false` and `bShouldBeVisible=false` in
the cooked package: the starting state comes from volumes or Kismet, not from
per-level flags. The class has no `bInitiallyLoaded`/`bInitiallyVisible` fields
in this build.

| Package | Streaming object | Volumes | Actors | First request |
|---|---|---|---:|---|
| `Chapter1_L1_Minge_World` | `LevelStreamingKismet_11` | `_2` | 12 | volume `_2` |
| `Chapter1_L1_Cin_114` | `LevelStreamingKismet_16` | `_14` | 16 | volume `_14` |
| `Chapter1_L1_Doctor_Ext` | `LevelStreamingKismet_3` | `_3` | 3 | volume `_3` |
| `Chapter1_L1_Doctor_Office` | `LevelStreamingKismet_15` | `_13` | 7 | volume `_13` |
| `Chapter1_L1_LSP_DocUp` | `LevelStreamingKismet_20` | `_18`,`_19` | 20 | volume `_18` |
| `Chapter1_L1_Doctor_Ins` | `LevelStreamingKismet_4` | `_4` | 56 | map load (initial) |
| `Chapter1_L1_LSP_DocLow` | `LevelStreamingKismet_21` | `_16` | 10 | volume `_16` |
| `Chapter1_L1_Doctor_Ins2` | `LevelStreamingKismet_9` | `_10`,`_1` | 55 | volume `_10` |
| `Chapter1_L1_Doctor_S` | `LevelStreamingKismet_17` | `_24` | 24 | volume `_24` |
| `Chapter1_L1_LSP_Road` | `LevelStreamingKismet_22` | `_20` | 36 | volume `_20` |
| `Chapter1_L1_Minge_01` | `LevelStreamingKismet_1` | `_5` | 49 | volume `_5` |
| `Chapter1_L1_LSP_Market` | `LevelStreamingKismet_23` | `_21` | 63 | volume `_21` |
| `Chapter1_L1_Minge_02` | `LevelStreamingKismet_5` | `_6` | 23 | volume `_6` |
| `Chapter1_L1_Minge_03` | `LevelStreamingKismet_6` | `_7` | - | never in 900 frames |
| `Chapter1_L1_LSP_Pubs` | `LevelStreamingKismet_24` | `_22` | - | never |
| `Chapter1_L1_Minge_04` | `LevelStreamingKismet_7` | `_9` | - | never |
| `Chapter1_L1_Minge_04_S` | `LevelStreamingKismet_27` | `_9` | - | never |
| `Chapter1_L1_Minge_05` | `LevelStreamingKismet_8` | `_8` | - | never |
| `Chapter1_L1_LSP_Alley` | `LevelStreamingKismet_25` | `_23` | - | never |
| `Chapter1_L1_Alley_01` | `LevelStreamingKismet_10` | `_11` | - | never |
| `Chapter1_L1_Cin_115` | `LevelStreamingKismet_18` | `_15` | - | never |
| `Chapter1_L1_Roof_01` | `LevelStreamingKismet_0` | `_12` | - | never |
| `Chapter1_L1_Roof_01_S` | `LevelStreamingKismet_26` | `_12` | - | never |
| `Chapter1_L1_Cin_117` | `LevelStreamingKismet_19` | `_12`,`_0` | - | never |
| `Chapter1_L1_Roof_02` | `LevelStreamingKismet_12` | `_0` | - | never |
| `Chapter1_L1_Sound_01` | `LevelStreamingKismet_2` | - | 85 | Kismet (f1) |
| `Chapter1_L1_Music_01` | `LevelStreamingKismet_13` | - | 2 | Kismet (f1) |
| 7 `*_PhysX` packages | `_28`..`_34` | - | - | never |

The 24 non-CDO `Engine.LevelStreamingVolume` objects (`_0`..`_24`, no `_17`)
are brushes. Each `StreamingLevels` entry is a `LevelStreaming` object pointer,
and `StreamingUsage` is 1 (`SVB_LoadingAndVisibility` from the game's
`EStreamingVolumeUsage`) for all 24; `bDisabled=false`. The convex element's
`FacePlaneData` is the half-space set used below (6 planes for a box, 8/14 for
the two shaped volumes). Thirteen volumes contain the `PlayerStart` point
`(36633, 2159, 116785.54)` and therefore request their levels at map load.
`Volume_4` (the office) contains `Chapter1_L1_Doctor_Ins`, which the scenario
already adopts as an initial level.

Sizes of the packages the run reads (uncompressed, `amr_unpack.py` output) and
the actors they contribute:

| Package | Bytes | Actors |
|---|---:|---:|
| Chapter1_L1_Minge_World | 2,791,187 | 12 |
| Chapter1_L1_Cin_114 | 3,186,896 | 16 |
| Chapter1_L1_Doctor_Ext | 2,840,019 | 3 |
| Chapter1_L1_Doctor_Office | 6,996,750 | 7 |
| Chapter1_L1_LSP_DocUp | 2,521,474 | 20 |
| Chapter1_L1_LSP_DocLow | 1,652,168 | 10 |
| Chapter1_L1_Doctor_Ins2 | 13,061,788 | 55 |
| Chapter1_L1_Doctor_S | 120,999 | 24 |
| Chapter1_L1_LSP_Road | 5,039,506 | 36 |
| Chapter1_L1_Minge_01 | 17,263,775 | 49 |
| Chapter1_L1_LSP_Market | 13,224,575 | 63 |
| Chapter1_L1_Minge_02 | 17,917,698 | 23 |
| Chapter1_L1_Sound_01 | 3,687,391 | 85 |
| Chapter1_L1_Music_01 | 2,924,837 | 2 |
| **new in the first 900 frames** | **93,229,063** | **405** |

`Chapter1_L1_Doctor_Ins` (12,036,821 B, 56 actors) is adopted with the map:
its actors are already in the world before frame 0.

## Package lifetime and memory

Streaming used to keep every sublevel package image, table and export-body
prefix resident for the whole run because the collision build reads the cooked
native tails (BSP, UPolys, kDOP, collection matrices) after adoption. The
lifetime now follows the readers:

1. A level package is linked and its exports instantiated. Its bodies are
   dropped immediately (`Package::release_bodies()`): the file stays open, and
   a later `export_reader` re-reads the prefix it needs into the one parser
   scratch buffer instead of a per-export arena. Re-read bytes are not counted
   twice in the read accounting (only exports that had been read before the
   release are discounted), so the reported byte totals are unchanged.
2. Collision is built after the starting volume loads. It is the last reader of
   the cooked tails.
3. The scenario then calls `Streaming::release_package_bytes()` (Vita and
   `--release-packages`): bodies and files are freed for every linked package.
   A level that loads later (Sound_01/Music_01 at frame 2) frees its bodies on
   adoption and closes the file at once.

What stays resident is the object graph and property storage (the actors and
their script values), the transcoded bytecode, the interned names, the path
index and the collision triangles. On Vita3K the streamed-set bodies were
8,650,752 B plus 489,906 B of scratch; releasing them and compacting the linker
containers took the heap after startup from 212,152,128 B to 196,742,928 B and
the 900-tick peak from 214,596,184 B to 198,112,616 B. Counts, read totals,
steps per tick and the pawn's final point are unchanged
(`docs/VITA_BUILD.md`, "Memory choices").

## Engine order from the game's classes and recompiled code

| Step | Function | Evidence / effect |
|---|---|---|
| Level list | `AWorldInfo::WorldInfo.StreamingLevels`, `ULevelStreaming::PackageName` | 34 `LevelStreamingKismet` exports in `Chapter1_L1_P`, each with `PackageName`, `LoadedLevel`, `bShouldBeLoaded`, `bShouldBeVisible`, `bIsVisible`, `bHasLoadRequestPending`; the cooked values are all false/None. |
| Volume coverage | `ULevelStreamingVolume::StreamingLevels`, `StreamingUsage`, `bDisabled`; `ULevelStreaming::ShouldBeLoaded( ViewLocation )` / `ShouldBeVisible( ViewLocation )` | 24 volumes; each points at `LevelStreaming` objects and uses `SVB_LoadingAndVisibility`. The volume brush's convex `FacePlaneData` is the point test. The view location is the player camera POV, or the `PlayerStart` before the local player exists. |
| Kismet request | `USeqAct_LevelStreamingBase::ActivateLevel`, `USeqAct_MultiLevelStreaming::Activated`/`UpdateOp`/`UpdateStatus`, `USeqAct_LevelStreaming::Activated`/`UpdateOp` | `SeqAct_MultiLevelStreaming.Levels` is an array of `LevelStreamingNameCombo {LevelStreaming Level; Name LevelName}`; the cooked `Level` pointers are None, the names are the payload. The start action `Main_Sequence.SeqAct_MultiLevelStreaming_6` names `Chapter1_L1_Sound_01` and `Chapter1_L1_Music_01`, `bMakeVisibleAfterLoad=true`, `bShouldBlockOnLoad=false`. |
| Latent wait | `USeqAct_WaitForLevelsVisible::CheckLevelsVisible`/`UpdateOp` | `LevelNames` array; the action completes when every named level is loaded and visible. |
| Per-frame update | `UWorld::UpdateLevelStreaming`, `ULevelStreaming::UpdateStreamingStatus`, `RequestLevel`, `SetLoaded`, `SetShouldBeLoaded`, `SetShouldBeVisible` | `bShouldBeLoaded` starts a package load and `bHasLoadRequestPending` stays set; `SetLoaded` attaches the new `ULevel`, routes `ULevel::RouteBeginPlay`, and `bIsVisible` follows `bShouldBeVisible` once loaded. `ClientUpdateLevelStreamingStatus` (`SUB_82577138`) is the client-side copy of the same three flags by package name. |
| New-level actors | `UWorld::AddLevel`, `ULevel::RouteBeginPlay`, `AActor::PreBeginPlay`/`PostBeginPlay`/`SetInitialState`; `ULevel::GameSequences` | The streamed level's actors join the world and go through the same BeginPlay route; its `Engine.Sequence` objects are added to the GameSequence list and their `SeqEvent_LevelLoaded` is checked with "Loaded and Visible". |
| Level start | `AWorldInfo::NotifyMatchStarted` `SUB_82585628` | At map load it reaches the persistent and already-streamed sequences; `SeqEvent_LevelLoaded` outputs 0 and 1. A level streamed later only gets output 0 (`bLoaded`). |

The `LevelStreamingKismet` class:
`ShouldBeLoaded` returns its transient `bShouldBeLoaded` flag (set by Kismet),
and `ShouldBeVisible` the `bShouldBeVisible` flag. Volume coverage writes the
same two flags through the base `ShouldBeLoaded`/`ShouldBeVisible` virtuals, so
a level with an `EditorStreamingVolumes` list is loaded when the view is inside
one of them and made visible according to `StreamingUsage`. In this level the
usage is `SVB_LoadingAndVisibility` everywhere, so load and visible requests
move together.

## Runtime mapping and divergences

`src/core/streaming.{h,cpp}` implements:

1. **State machine.** `StreamingState` holds every streaming level, the
   Kismet request flags and the per-frame volume flags. `update()` returns
   `kLoad`/`kShow`/`kHide` transitions; a load is pending until `loaded()` or
   `failed()`. Unit tests cover request, visibility, volume loss and failure.
2. **Loading.** On a `kLoad` the host's `ScenarioHost::load_package` opens
   `<dir>/<PackageName>.upk` with the same mode as the startup packages.
   `Linker::link_package` adds the package to the already linked `Linker`
   (shells, paths, import resolution, class/archetype resolution and field
   bodies, defined in `streaming.cpp`), and the same tagged-property parser
   instantiates its exports. The level's actors are adopted through
   `World::adopt_streamed_level`; if this happens before `World::begin_play`
   they take part in the normal BeginPlay pass, otherwise each is routed
   through PreBeginPlay/PostBeginPlay/SetInitialState immediately. The
   starting volume loads happen before the scenario builds collision: the
   trace world holds every loaded level (899,376 triangles), the movement world
   keeps the startup set (113,764), as `docs/COLLISION.md` describes. No
   per-level collision rebuild happens.
3. **Volume coverage.** `Streaming::tick` reads the view location, tests the
   local point against the baked convex half-spaces of every enabled volume,
   and applies `StreamingUsage` (0/1/3/4 request a load, 1/2 request
   visibility). The world's `PlayerStart` is the view at map load; afterwards
   the local player's `PlayerCamera.CameraCache.POV.Location`.
4. **Kismet.** `SeqAct_MultiLevelStreaming`, `SeqAct_LevelStreaming` and
   `SeqAct_WaitForLevelsVisible` are latent; they complete when their levels
   are loaded/visible and then fire `Finished`. A failed load logs once and
   completes the action so the sequence cannot hang.
5. **New sequences.** `Kismet::add_level_package` registers the sequences and
   events of a level loaded after `Initialize` and fires its
   `SeqEvent_LevelLoaded` output 0. At map load the packages are already in the
   package scan, so `Kismet::level_start` covers them.

Divergences (also in `docs/KNOWN_DIVERGENCES.md`):

- **Synchronous load.** The host and the Vita load the whole package on the
  request frame instead of the engine's async package streamer; there is no
  `bShouldBlockOnLoad` difference and no loading-screen state. This is the
  intended temporary host behaviour.
- **No unload.** The first 900 frames never need it. Leaving a volume hides a
  level (`bShouldBeVisible`/`bIsVisible` false), but the level's objects and
  actors stay resident; only the package bytes are released (see "Package
  lifetime" below). `bIsRequestingUnloadAndRemoval` is never set.
- **Volume geometry** is the cooked convex element, not the BSP brush; the
  convex hull matches the boxes and wedges in this level (the point tests agree
  with the 13 expected volumes).
- **Component natives.** The streamed sublevels reach `Engine.SkeletalMeshComponent`,
  `Engine.Terrain` and `AliceGame.ContextActor` BeginPlay paths that the
  startup packages did not. `SaveAnimSets`, `SetSkeletalMesh`,
  `SetRefSkelMesh`, `SetClothFrozen`, `GetFaceFXSkelMeshComp`,
  `CalcLayerBounds`, `TransformParticleOffset` and `AudioComponent.Stop` are
  registered in `streaming.cpp`: they consume their parameters, store the
  script-visible fields they can, and log once; there is no renderer, skeleton,
  terrain or audio device.
- **Actor BeginPlay count.** `BeginPlay on N actors` becomes 424 instead of
  100: the starting volumes add 324 actors before the pass (the two remaining
  packages, Sound_01/Music_01, add 87 more at frame 2).

## Host result (900 frames)

    ./build/host-n/amr_world ../amr-data/packages --ticks 900

- 34 streaming levels, 24 volumes, 13 covering the start, 14 packages loaded
  (0 failed), 405 actors added; 440 live after startup, 527 after frame 2.
- `stream f0 ...` lines for the 13 volume levels; `Chapter1_L1_Sound_01` and
  `Chapter1_L1_Music_01` load at f2, become visible at f3; the Kismet action
  finishes at f3 and its `Finished` output fires at f4 (no linked op).
- 0 script error groups. The only new runtime notes are the component natives
  above (one line per class) and `ContextActor`'s own guarded `Accessed None`.
- With `--input forward:30-150` the pawn leaves the `Cin_114` volume at
  frame 69; that level hides but stays loaded (30 events; 29 with no input).
- The streamed actors and the collision trace world match a run that names all
  16 level packages up front (`--level` x16): 527 actors, 899,376 trace
  triangles, 0 script errors. The pawn walks on the startup-level collision
  subset (113,764 triangles) by the collision owner's design, so its final
  point `(36470.95, 1512.07, 116782.99)` is the streaming run's, not the
  fully-preloaded run's.
- 26,623,085 B read of the 93,229,063 B streamed packages (79,556,915 B of
  export bodies opened); 10,664 objects and 166,576 tags parsed.
- Steps per tick 3,808 against 3,166-3,192 before level streaming; the
  difference is the sublevel actors' ticks and their BeginPlay/state code.

## Vita result

Vita3K run `20261114T063510` (emulator, not a Vita measurement). The same
scenario reports the same counts:

| item | host | Vita3K |
| --- | ---: | ---: |
| streaming levels / loaded / failed | 34 / 14 / 0 | same |
| streaming events / requests | 30 / 2 | same |
| actors added / live after startup / final | 405 / 440 / 527 | same |
| streamed objects / tags parsed | 10,664 / 166,576 | same |
| streamed bytes read / package bytes | 26,623,085 / 93,229,063 | same |
| export bodies opened | 79,556,915 | same |
| script error groups | 0 | 0 |
| collision trace / movement triangles | 899,376 / 113,764 | 899,376 / 113,764 |
| pawn final point | (36470.95, 1512.07, 116782.99) | same |
| steps per tick | 3,808 | 3,808 |

The Vita heap (`mallinfo`, bytes): 196,742,928 used after startup,
198,112,616 peak during the ticks, 166,596,616 at the end; arena
268,034,048 B of the 256 MiB request. The trace world is 121.74 MB of that on
the 32-bit build (host: 133.74 MB); that difference is the 2-triangle delta in
the collision data and is owned by the collision module.

Run folder: `../amr-data/vita3k-runs/20261114T070719`.
