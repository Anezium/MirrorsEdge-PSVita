# Known divergences

Two kinds of entries. **Version**: the game's engine (package 690, engine 6759) differs from the
2013 reference (build 10897), checked on the game's data. **Runtime**: our runtime knowingly does
something different from the original, with the reason and how it could be checked.

## Version divergences (verified on the game's data)

| Topic | Build 10897 | Game (690/6759) | Evidence |
|---|---|---|---|
| SuperField location | `UStruct::SuperStruct` (v756+) | stored in `UField`, before `Next` | every field export parses to its exact SerialSize (56,018 / 56,018) |
| State masks | `ProbeMask` DWORD, no IgnoreMask (v691+) | `ProbeMask` QWORD + `IgnoreMask` QWORD | same |
| StateFrame in object headers | QWORD reduced mask from v691 | QWORD ProbeMask, WORD LatentAction (v566+) | same; 86 `LevelStreamingVolume` objects carry a stack |
| Class header | `bForceScriptOrder` (v749), class groups (v789) | absent (console cooked, and older) | classes parse exactly |
| Script token set | adds `EX_DynArraySort` 0x59, `EX_JumpIfFilterEditorOnly` 0x5A | neither token appears in 10,866 bodies | `amr_inspect --tokens` |
| Optional parameter defaults, cast tokens | same encoding | same | all bodies transcode to their stored memory size |
| Native lookup | `GNatives` + per-class tables | same: 200 indexed natives, per-class name tables (REPORT-E, REVIEW-E) | linker finds the same 200 indices |

## Format facts that the reference does not show directly

- **Script pointer size.** Object references in bytecode are 4-byte package indices on disk and
  8 bytes in memory on Xenon too (`ScriptPointerType` is a QWORD). Jump targets are memory
  offsets. Verified: memory size equals the stored `ScriptBytecodeSize` for all 10,866 bodies.
- **Object flags.** `RF_ClassDefaultObject` (0x200) and `RF_ArchetypeObject` (0x400) are in the
  low half of the 64-bit flags, `RF_HasStack` and `RF_Native` in the high half. The 2,429 exports
  with 0x200 are exactly the objects that `Class::cdo` points at.
- **Immutable structs.** Binary struct values (StructFlags 0x20 or 0x80) carry every property,
  including Transient and Native ones. `Engine.CoverLink.CoverSlot` is exactly 126 bytes that way.
- **Enum bytes** are written as names everywhere, inside arrays too (tag Size 8 per element).
- **Class, Component and Interface properties** are tagged `ObjectProperty` (26,912 tags).
- **Subobject template records** precede the tagged list of 1,376 component and level subobjects
  (4, 12 or 16 bytes).

## Runtime divergences

| Area | What we do | Original | How to check |
|---|---|---|---|
| Property layout | Our own offsets, 32-bit pointers on the Vita, 64-bit on the host | Engine C++ layout | Script never sees offsets; natives are ours |
| Strings | 8-bit; UTF-16 characters above 0xFF become `?` | UTF-16 `FString` | Localized text (Japanese packs) will need wide strings |
| `Rand`, `FRand`, `VRand`, `RotRand` | Deterministic LCG, seedable | CRT `rand()` | Values differ by design; distributions are uniform |
| `appRound` | `floor(x + 0.5)` | SSE `cvtss2si(2x + 0.5) >> 1` on PC; Xenon form not read yet | Compare in the recompiled `Round` native |
| Float/vector to string | `%.4f` and `%.2f,%.2f,%.2f` (build 10897 formats) | Not yet confirmed for 6759 | Trace `CST_FloatToString` on the Mac build |
| None context skip | Skips the exact sub-expression by parsing it | Jumps by the compiler's stored skip | The stored skip differs from the sub-expression size in 421 of 22,174 contexts (1.9%) (`amr_inspect --tokens`), sometimes by hundreds of bytes; following it desynchronises the stream |
| Array element on a None context | Writes nothing, as UE3 | Same | `vm_none_context_skips_exact_expression` |
| State code locals | None: the game has no `EX_StateVariable`, state code runs with an empty locals block | UE3 keeps per-state locals | Raise if a token appears |
| Latent actions | A per-object poll callback, called once per tick before state code | `GNatives[LatentAction]` poll natives | `vm_auto_state_code_with_latent_action` |
| Script stack | 1 MiB arena, recursion limit 250 | Native stack | Raise if real script needs more |
| `Enable` / `Disable` | Logged, probe masks not applied yet | Filters events per state | Needed once engine events are dispatched |
| `PushState` / `PopState` | Keeps the state stack and restores the state plus its code offset; no per-state locals, latent action or probe masks | Full `FStateFrame::FPushedState` (State, Node, Code) and locals | `nc_push_pop_state`; revisit when a state declares its own variables |
| `Localize` | Returns `<?int?Section.Key?>` and logs every call | Reads the package's `.int` localization resource | `nc_localize` |
| `DynamicLoadObject` | Looks the path up in already-loaded packages, applies the class check, logs; never loads on demand | Can load any package/object by name at runtime | `nc_dynamic_load_object`; only the linked packages are searched |
| `FindObject` | Exact dotted-path lookup plus class check | `StaticFindObject` searches outers and global names | `nc_find_object`; misses are logged |
| `SaveConfig` / `StaticSaveConfig` | Logged, nothing is written | Writes config properties to the INI files | `nc_disabled_engine_natives_log` |
| `ScriptTrace` | Logs that no trace exists (the game's body is a no-op token bump) | Dumps the script call stack | `nc_disabled_engine_natives_log` |
| `IsUTracing` / `SetUTracing` | Always false / no-op, with a log line | Same in the shipped non-tracing build (verified body) | `nc_disabled_engine_natives_log` |
| `FInterpTo` near-zero test | `d*d < 1e-8` as a double | Constant at `0x8206…+792` was not readable from the recompiled code | Only affects targets closer than ~1e-4; `nc_finterp_to` avoids it |
| `PointDistToLine` degenerate line | Length below `1e-4` normalizes to zero | Compares the squared length against a float constant at pool offset 592 | `nc_point_dist_to_line`; only near-zero lines differ |
| `QuatToRotator`, `Acos`, `Atan2` | Host `std::atan2`, `std::acos` | Xenon polynomial/libm routines | Last-bit differences; unit tests use tolerances |
| `IsPendingKill` flag | Tests bit `0x02000000` | UE3 `RF_PendingKill` in the 64-bit object flags | No package in the smoke set sets it |
| `Normalize` | Wraps the rotator axes into [-32768,32767] | `FRotator::GetNormalized` (same) | `nc_normalize`; this is not vector normalization |
| `ParseStringIntoArray` | Empty delimiter means one space; `bCullEmpty` drops trailing empties only | 2013 `FString::ParseIntoArray` drops every empty token; the game's body drops trailing ones only | `nc_parse_string_into_array` follows the game's body |
| `EqualEqual_InterfaceInterface` | Compares `Object` pointers; `Interface` only when both Objects are None | Same (verified body) | `nc_interface_compare` |
| Native-only engine classes (`StaticMesh`, `Level`, `Model`, ...) | Placeholder objects, no storage; script access raises | Native C++ classes | 41 imports and 326 instances affected |
| `Engine.Actor` transform/state natives (`SetLocation`, `SetRotation`, `SetPhysics`, `SetHidden`, `SetCollision`, `SetCollisionSize`, `SetCollisionType`, `SetDrawScale`, `SetDrawScale3D`, `SetBase`) | Write the property (and `BaseChange`/`PhysicsChangedFor` where the engine sends them), then log once; no collision, physics, component or attachment update | Move the actor, update body instances, mark components dirty, propagate to attached actors | `docs/ENGINE_NATIVES.md`; `world_transform_natives_real_packages` |
| `Engine.PrimitiveComponent.SetHidden`/`SetBlockRigidBody` | Write `HiddenGame`/`HiddenEditor` and `BlockRigidBody`, log once | Mark the render/physics state dirty | No component renderer or body instance |
| `Engine.Actor.SetOwner` | Maintains `Owner` and the `Children` array and sends `LostChild`/`GainedChild`; `World::spawn`/`destroy` still set `Owner` without touching `Children` | Every ownership change keeps `Children` in sync | Spawned/destroyed actors keep an empty `Children` entry; `world_*` tests cover SetOwner only through the native |
| `AllActors`/`DynamicActors` `InterfaceClass` | Filter by `BaseClass` (and `bStatic`) only; log once when an interface class is passed | Also require the actor to implement the interface | `world_actor_iterators_real_packages` |
| `LocalPlayerControllers`/`GetALocalPlayerController` | Yield nothing / return None and log once; there is no game viewport or local player | Iterate the local `APlayerController`s | No player system yet |
| `Engine.Actor.IsInPersistentLevel` | Compares the actor's outer level with the persistent level only; the streaming-level branch logs once | Also accepts the loaded level of a streaming level | Package streaming is not implemented |
| `Engine.Actor.GetLanguage` | Always `INT` (the packages' `.int` locale) and logs once | The platform/console locale (`INT`, `FRA`, `DEU`, ...) | `Engine.InterpActor.setMatLocalize` picks the English material path |
| `Engine.Actor.ConsoleCommand` | Logs the command and returns an empty string | Runs it through the local player's viewport and returns its output | No console or viewport |
| `Engine.Actor.SetForcedInitialReplicatedProperty` | Reads both parameters and logs once | Keeps the engine's forced initial replication list | No network replication |
| `Engine.MeshComponent.GetNumElements` | Returns 0 | Number of elements in the loaded mesh asset | Mesh assets are not loaded |
| `Engine.GameEffectSpeedController.QueueReset` | Clears `SpeedControlParaQueue` and its cursors, logs once | Enqueues the reset parameter that drives time dilation | No game-speed consumer |
| **Game startup order** | `src/core/game.cpp` applies config before the level objects, spawns `AliceGame.AliceGameInfo`, sets `WorldInfo.Game`, calls `InitGame`, `InitGameReplicationInfo`, routes BeginPlay, then `PreLogin`/`Login`/`PostLogin`, which reaches `RestartPlayer` -> `FindPlayerStart` -> `SpawnDefaultPawnFor` -> `Possess` | `UGameEngine::LoadMap` plus the game's `Engine.GameInfo` events (same order) | `amr_world --ticks 900`: one `AliceGame.AlicePlayerController`, one `AlicePawn` on `PlayerStart_0`, 0 script errors; `docs/ENGINE_NATIVES.md` |
| **Net mode** | `WorldInfo.NetMode` is set to `NM_ListenServer` (2) before the game is spawned | The Xenon build runs as server and client; a PC standalone build would be `NM_Standalone` | `GameInfo.RestartPlayer` aborts with `bRestartLevel=true` when `NetMode` is not 1 or 2; `amr_world` gets its pawn only with 2 |
| **Game engine object** | `GameInfo.GetGameEngine` and `AliceGameInfo.getAliceGameEngine` return a bare `AliceGame.AliceGameEngine` instance built from its CDO (`CurrentUserID = -1`); no subsystems, config save or profile | The real `UAliceGameEngine` singleton | The -1 makes `AlicePlayerController.Possess` skip persistent save loading; no save data is read |
| **Engine.Actor.Trace / TouchingActors** | Every trace misses (`HitLocation = TraceEnd`, zero `HitNormal`/`HitInfo`, returns None); `TouchingActors` yields nothing | Collision hash and traces | `docs/ENGINE_NATIVES.md`; `test_game` drives the parameter readers |
| **Engine.Actor.AllOwnedComponents** | Iterates the actor's `Components` array only | Recurses through subobject components | Level actors' Components come from the packages; no subobject components are instantiated |
| **Component attachment / transforms** | `Actor.AttachComponent`, `SkeletalMeshComponent.AttachComponent`, `SetParentAnimComponent`, `SetAnimTreeTemplate`, `AllAnimNodes`, `SetTranslation`, `SetLightEnvironment`, `SetShadowParent`, `MeshComponent.SetMaterial` write the script-visible properties; no scene, renderer, skeleton or animation tree | Full component scene and skeletal animation | `test_game`; `amr_world` logs each native once |
| **SetAnchor / ClearPathStep / SetDesiredRotation** | `Anchor`, `DesiredRotation` and the three flags are written; there is no navigation handle, path step or rotation interpolation | Navigation graph and physics tick | `test_game`; the values are readable from script |
| **Camera natives** | `SetViewTarget` writes `ViewTarget`; the ability/preset getters zero the out struct and return false, the setters drop the preset, `GetActiveCameraPresetNum` returns 0 | Camera stack and presets | `test_game` |
| **Online, DLC, UI, Scaleform, FaceFX** | `GetOnlineSubsystem` and `GetDataStoreClient` return None; `DLCGetStatus` returns 0; `GFxMovie.Start` returns false; `Advance`/`SetFocus` no-op; `MountFaceFXAnimSet` no-op; `ClearRenderingThreadParameterMaps` no-op | Platform services | Each logs once; `GetUserWonderlandDress` falls back to `CurWonderlandDress` because there is no profile |
| **Level streaming** | `ClientUpdateLevelStreamingStatus` and `ClientFlushLevelStreaming` no-op; `IsInSeamlessTravel` false | Streaming and seamless travel | The level is a single persistent package |
| **Kismet and checkpoints** | `GetGameSequence` returns None, `NotifyMatchStarted`/`AttachToEvent` no-op, `AliceCheckPointManager.RegisterWhenPostBeginPlay` does not record the actor | Sequence events and save data | `amr_world` logs them; all other startup events run |
| **WorldInfo.GetMapName** | The persistent level's package name (`Chapter1_L1_P`); the prefix flag is ignored | Full URL/map name | `test_game` covers the empty case; `amr_world` starts from `Chapter1_L1_P` |
| **GetNextPlayerID** | A process-global counter starting at 0 | The engine's global player-ID counter | The recompiled body (`SUB_82586BF0`) is the same increment |
| **Kismet runtime** | `src/core/kismet.cpp` initializes every `Engine.Sequence` of the level packages, registers all 15 events, fires the two `SeqEvent_LevelLoaded` events at level start, moves output impulses to the linked ops' input links and updates latent ops after the actor tick. The engine entry is the level-start hook (`World::begin_play`); `Engine.WorldInfo.GetGameSequence` still returns None and `NotifyMatchStarted` in `natives_engine.cpp` still logs its no-op, because those rows are owned there | `USequence::Initialize`/`Update`/`UpdateOp` and `AWorldInfo::NotifyMatchStarted` drive the same sequence objects | `amr_world --ticks 900 --kismet-trace`; `test_kismet` |
| **Kismet actions that need absent systems** | Activated and logged once, then completed as the game would on completion where the op completes: `SeqAct_MultiLevelStreaming`/`SeqAct_WaitForLevelsVisible` count the loaded packages as visible and fire "Finished" on the first update; `SeqAct_Interp` (Matinee) fires its outputs at once; `SeqAct_CameraFade` fires Out and Finished; `AliceGame.SeqAct_SwitchLand` drops the land/archetype switch; `AliceGame.SeqAct_Chapterpoint`/`SeqAct_Checkpoint` run their script but the checkpoint/chapter manager has no save data | Level streaming, Matinee playback, camera/post-process, archetype switch, checkpoint save data | `docs/KISMET.md`; the stops ranked by `--kismet-trace` |
| **Kismet event sources not present** | `SeqEvent_Touch` never fires (no collision hash; `CheckTouchActivate` returns false), `SeqEvent_Console` never fires (no console input), `SeqEvent_ChapterPointLoaded` never fires (the chapter point manager does not load chapters) | Collision, console and chapter point systems | The three event classes are registered and counted; only the two level-loaded events activate on this level |
| **Kismet variable links and queue** | Object, bool, int, float, name and string variable values are read and written through `VariableLinks`; the `Targets` array, `Instigator` and scalar properties are bound. Vector/array variable links and `bWriteable` publishing beyond the event's `Instigator`/`Originator` and the SetBool/Toggle targets are not implemented. Output/input impulses are processed in `SequenceObjects` order once per frame; `ActivateDelay`, `EventLinks` and `bPushTop` are recorded but not queued | Every `FSeqVarLink` type, delayed activations and the full queued-activation stack | `test_kismet`; the level's 46 variable links are object/bool/named only |
