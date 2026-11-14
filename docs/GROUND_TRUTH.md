# Ground truth: chapter 1 on the real game and on our runtime

The recompiled game runs on this Mac (`mac-run/alice-mac`, see REPORT-C/E). This file compares
chapter 1's startup, Kismet, streaming, Matinee and player state on the real game (measured, with
probes described below) against `amr_world`. Raw logs, traces, screenshots and the checkpoint save
are under `../amr-data/ground-truth/` (`run1`..`run5`).

## 1. Answer: where does the real game put Alice, and what happens first?

The real game does **not** start the player on `PlayerStart_0`. On a CONTINUE from the chapter
checkpoint it restores Alice to **`PathNode_9`** in the orphanage hallway:

- The game's own checkpoint file
  `run2/userdata/.../Alice2Checkpoint.sav` stores the player start
  **(35915.6484, 1735.9916, 116781.9922)**, which is `PathNode_9` (cooked
  `(35914.90, 1736.10, 116754)` plus the 28-unit capsule floor offset) and not
  `PlayerStart_0` `(36633, 2159, 116785.54)`.
- The live chapter map (guest-memory probe, run 3) still contains `PlayerStart_0` at
  `(36633.00, 2159.00, 116785.54)` and `PathNode_9` at `(35914.90, 1736.10, 116753.99)`;
  `BlockingVolume_21`'s doorway is between them (x 36203..36287), `InterpActor_0` is at
  `(36224, 1664, 116704)` and `Trigger_0` at `(35765.06, 1687, 116744.09)`. These are the
  coordinates REPORT-W measured in the cooked packages.
- The first frame under player control (run 5, CONTINUE) shows Alice in the hallway with the
  "boys room" sign ahead of her (`run3/shots/after_continue.png`); holding W walks her through the
  doorway opposite into the room with the fish skeleton (`run5/shots/after_w2.png`), i.e. the
  sealed boys' room is behind her, not in front.

So the real game's sequence is: the chapter map loads (persistent level + sublevels), the 2D
storybook movie plays (`C1_111.bik`), the in-engine orphanage cutscene plays in the boys' room
(the camera is there; the player pawn is not), then the checkpoint restores the pawn at
`PathNode_9` and control starts. `PlayerStart_0` is the map's literal start point but is used only
before that handoff; the room is sealed by design and the shipped game never asks the player to
walk out of it. Our default `amr_world` run (spawn at `PlayerStart_0`) is therefore the
pre-cinematic state, not the playable chapter start; `--route chapter1_first_event` matches the
real post-checkpoint position.

Measured timeline of a NEW GAME (run 2; boot 42-90 s, menus at 92-140 s):

| time (s) | frame | what |
|---|---:|---|
| 129.2 | 3860 | chapter map start (`AWorldInfo::NotifyMatchStarted`) |
| 129.2-131.6 | 3860-3930 | Kismet event activations (35 in run 2, 27 in the clean run 3), streamed packages open |
| 140-300 | ~4200-9000 | storybook movie (screenshots `run1/shots/t180..t280.png`) |
| 360-410 | ~10800-12300 | in-engine orphanage cutscene, boys' room (t360/t400) |
| 420 | ~9965* | pad A ends the cutscene; player control |
| 420-480 | 9965-11765 | first 60 s of gameplay: no Kismet event activation |

`*` the dump thread's fault spam stretched wall time; the frame number comes from the swap
counter, not wall time.

## 2. Method (words and function names only)

The Mac build was instrumented locally (all files under `mac-run/`, nothing in the Vita repo):

1. **Frame counter.** `librexruntime` exports `rex_gt_frame_count()`, incremented once in
   `VulkanCommandProcessor::IssueSwap` (the guest's 30 Hz swap). Every probe line carries that
   frame number and a monotonic millisecond stamp.
2. **Kismet probes.** Host wrappers installed with `FunctionDispatcher::SetFunction` on:
   `USequenceEvent::CheckActivate` (the virtual core, originator/instigator logged),
   `USequenceOp::ActivateOutputLink` (the impulse core, op + output index),
   `USeqAct_Interp::SetPosition`/`Stop`, `AWorldInfo::NotifyMatchStarted`,
   `APlayerController::ClientTravel`/`ServerNotifyLoadedWorld`/`ClientUpdateLevelStreamingStatus`/
   `ClientFlushLevelStreaming`, `AliceGameEngine.LoadCheckpoint`/`SaveCheckpoint`,
   `AliceGameInfo.InitLoadPersistentSaveData`/`LoadLastCheckpointFromTitleMenu`,
   `AWorldInfo::PrepareMapChange`/`CommitMapChange`, plus the touch checks
   `SeqEvent_Touch.CheckTouchActivate`/`CheckUnTouchActivate`. Each wrapper calls the original
   function unchanged; no guest state is written.
3. **Package opens.** `NtCreateFile` logs every `.xxx` package path with a wall-clock stamp
   (`ALICE_GT_FILES`), which gives the streaming order without touching the engine.
4. **Guest dumps.** At a chosen delay the app writes every non-zero 64 KiB block of selected
   guest ranges (`ALICE_DUMP_RANGES`): the user heap (0x40000000-0x46000000) and the image
   (0x82000000-0x84000000). Objects were identified from their cooked coordinates and class
   pointers, not from names (see limits).
5. **Live reads.** `lldb` attached read-only to the process; the shared-memory arena is mapped
   at a per-process host offset (guest 0x4025f180 = host 0x34025f180 in run 5), so an object's
   bytes and Location (+0x64) can be read without a dump.
6. **Screenshots** by window id (`screencapture -l`), keys posted to the pid (`keytopid`,
   `holdkey`), no console or window server change.

Our runtime side is the normal `amr_world` with `--kismet-trace --anim-trace --every 30`.
Raw: `our-runtime/route.txt` (1800 ticks, `--route chapter1_first_event`),
`our-runtime/default.txt` (1800 ticks, default spawn).

## 3. Streaming: which sublevels, in what order

The real game at the chapter checkpoint (run 3 CONTINUE, `files.log`; the same map is loaded by
NEW GAME behind the movie):

| delta | package | in our runtime |
|---:|---|---|
| 0 ms | Chapter1_L1_P (persistent) | loaded at map start |
| 490 | Chapter1_L1_Minge_World | f0 |
| 557 | Chapter1_L1_Cin_114 | f0 |
| 610 | Chapter1_L1_Doctor_Ext | f0 |
| 652 | Chapter1_L1_LSP_DocUp | f0 |
| 691 | Chapter1_L1_Doctor_Ins | f0 |
| 831 | Chapter1_L1_LSP_DocLow | f0 |
| 853 | Chapter1_L1_Doctor_Ins2 | f0 |
| 976 | Chapter1_L1_Doctor_S | f0 |
| 984 | Chapter1_L1_LSP_Road | f0 |
| 1059 | Chapter1_L1_Minge_01 | f0 |
| 1258 | Chapter1_L1_LSP_Market | f0 |
| 1417 | Chapter1_L1_Minge_02 | f0 |
| 1580 | Chapter1_L1_LSP_Pubs | **never** |
| 2021 | Chapter1_L1_Sound_01 | f2 |
| 2074 | Chapter1_L1_Music_01 | f2 |
| 2358 | Lighting | **never** |

Extra on our side: `Chapter1_L1_Doctor_Office` is loaded and made visible at f0 (the real game
does not open it at this checkpoint). Our runtime also makes every loaded sublevel visible at f0
(`stream f0 ... visible 1`), while the game loads them over 0-2.4 s and drives visibility from
the volumes/Kismet separately.

## 4. Kismet and Matinee in the first 60 s

| Item | real game | our runtime (`--route chapter1_first_event`) |
|---|---|---|
| `NotifyMatchStarted` | frame 3860 (`run2`), 4233 (`run3`) | frame 0 |
| `CheckActivate` fires at map load | 27 (run 3, frames 4171-4235; 35 in run 2 including cutscene-start events) | 22 event activations (frames 0-1) |
| `CheckActivate` fires in the first 60 s after control | 0 | 0 (except the touch at f0, see below) |
| Doctor_Ins touch firing | not seen after control; one map-load fire has a non-WorldInfo originator/instigator | 1, at f0 |
| `ActivateOutputLink` (ops) | not captured (engine internal path; see limits) | 43 |
| `SeqAct_Interp` play | not captured; the opening cutscene is a movie, not a Matinee | 35 ambient interps, 35 starts, 155 loop wraps, 0 completed |
| GameInfo/PlayerController | map start and Continue load observed; `LoadCheckpoint` not called on the Continue path (the save is loaded before the map) | InitGame, PreLogin, Login, PostLogin, RestartPlayer inside PostLogin |

Interpretation: the game's 27 map-load activations (run 3) are the level-start events of the persistent
and already-loaded streamed levels; our 22 are the same class of events for the 13 levels we
load, on a different frame origin. The touch is the chapter's first *player-driven* event in our
runtime because the checkpoint is inside `Trigger_0` and `bForceOverlapping=1`; the real game
performs the same teleport but the touch check (`CheckTouchActivate`, not `CheckActivate`) was
not captured on the Mac, so this row is a method gap, not a proven divergence.

## 5. Player state

| Sample | real game | our runtime route |
|---|---|---|
| chapter start | `(35915.65, 1735.99, 116781.99)` (checkpoint save) | `(35914.90, 1736.10, 116783.00)` |
| after 1 s idle | not sampled numerically (pawn in hallway, screenshots) | `(35798.38, 1584.69, 116783.00)` after the 40-frame route walk |
| after 60 s idle | static (no input; screenshots t424/t440/t460/t480) | static from f30 to f1800 |
| physics | not exposed | `PHYS_Walking` (1), floor normal (0,0,1) |
| rotation | not exposed | yaw -30000 -> -19335 -> -18944 |

The Mac numeric pose trace is missing because the pawn moves through the engine movement path
(`AActor::MoveSmooth`/`AutonomousPhysics`), not through the `AActor::SetLocation` core that was
hooked; `SetLocation` was never called for the pawn during the 60 s window (0 lines from the
probe). The position above comes from the checkpoint save and the live `PathNode_9`/`PlayerStart_0`
objects, which is stronger evidence for the start question than a sampled pose would be.

## 6. Ranked divergences

| # | Divergence | Likely cause | File that should change |
|---:|---|---|---|
| 1 | Default chapter start is `PlayerStart_0` (sealed room); the real game starts at `PathNode_9` | Our scenario spawns the pawn at the map's literal PlayerStart; the game's checkpoint handoff is not modelled as the default | `src/core/scenario.cpp` (default route/scenario), `src/core/player.cpp` |
| 2 | No storybook movie and no orphanage cutscene; control starts at t0 | No Bink movie path and the Cin_114 interp is not activated by our runtime | `src/core/scenario.cpp`, `src/core/matinee.cpp`, UI/movie layer |
| 3 | `LSP_Pubs` and `Lighting` never load; `Doctor_Office` loads but should not | Volume coverage test and package inventory differ from the game's streaming set | `src/core/streaming.cpp` (`StreamingState`, volumes, `Lighting`) |
| 4 | All sublevels load and become visible at f0; the game staggers loads over 2.4 s | Our volume test requests everything at once and makes all loaded levels visible immediately | `src/core/streaming.cpp` |
| 5 | Touch fires at level frame 0; the game's first 60 s of control has no `CheckActivate` fire | Frame origin differs (no cinematic) and the touch check path is not captured on the Mac | `src/core/kismet.cpp`, `src/core/scenario.cpp` |
| 6 | 35 ambient Matinees play from f1; the game's cutscene is a movie and its Matinee activation was not captured | Hook limit on the Mac; our runtime plays the LevelLoaded interps it can | `src/core/matinee.cpp` (keep), movie layer for the cutscene |
| 7 | Mac pawn pose trace absent; no numeric 60 s pose from the game | Movement bypasses the hooked setter; FName/object name table only partially recovered | `mac-run/alice-mac/src/ground_truth.cpp` (hook `MoveSmooth`/`AutonomousPhysics`), name-table resolver |

## 7. Limits

- The engine's internal Kismet output path does not call the `USequenceOp::ActivateOutputLink`
  native wrapper we can hook, so the real game's op activations are not in the trace; only event
  checks and level start are.
- The Mac build's FName/object-name table was only partially recovered (the 16-bit field in
  `FNameEntry` is not the object name index we first assumed); real-game object names are
  therefore not printed, only pointers and the cooked coordinates that identify the objects.
- The guest dump thread read an unmapped range once (0x70000000) and the resulting access-
  violation log slowed two runs; the affected wall times are marked in the timeline, frame
  numbers remain valid.
- `run4` did not leave the boot screen (key timing), and `run5`'s first W snapshot pair was taken
  before the key registered; they are included only for the screenshots cited.
