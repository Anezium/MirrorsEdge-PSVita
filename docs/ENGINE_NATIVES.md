# Engine natives

The Engine natives the first level and the most-called script reach, implemented
on top of `World` in `src/core/natives_engine.cpp` and registered by
`register_engine_actor_natives(vm, world)`. Behaviour comes from the game's own
recompiled bodies (`DEFINE_REX_FUNC(sub_*)` in
`mac-run/alice-mac/generated/default/alice_recomp.*.cpp`), reached through
`tests/golden/compat_matrix.csv` (`target_evidence`); parameter lists and call
counts come from `tests/golden/native_inventory.csv`.

A native with a script body is called through `EX_NativeParm` tokens: when the
call comes from script, the parameter readers (`Vm::get_*`) consume the caller's
argument expressions; when the host calls it as an event, they read the
parameter buffer. Optional parameters follow the compiled default in the
caller (`EX_EmptyParmValue`/`EX_EndFunctionParms` makes `Vm::last_parm_given()`
false), so every native that has one restores its declared default.

Natives marked **partial** implement everything script can observe (properties,
events, return values) and log once, per native, what the runtime does not
simulate. The log lines are also listed in `docs/KNOWN_DIVERGENCES.md`.

| Native | Recompiled | Behaviour implemented | Status |
|---|---|---|---|
| Engine.Actor.SetLocation | SUB_82588838 | read the vector; dead actor -> false; unchanged location -> true; otherwise write `Location` and return true | partial: no collision sweep, base movement or component transform |
| Engine.Actor.SetLocationNoCheck | SUB_825888D0 | same as SetLocation (the game's body forwards to the same mover) | partial, as above |
| Engine.Actor.SetRotation | SUB_82588968 | read the rotator; dead actor -> false; unchanged -> true; otherwise write `Rotation` and return true | partial: no attached-actor or component rotation |
| Engine.Actor.SetPhysics | SUB_82672A28 | compare and write `Physics`, then send `PhysicsChangedFor(self)` to `PhysicsVolume` | partial: no physics simulation |
| Engine.Actor.SetHidden | SUB_8258A2F8 | compare and write `bHidden` | partial: no render components to mark dirty |
| Engine.Actor.SetOwner | SUB_82588D68 | refuse a dead actor, the same owner and ownership cycles; `LostChild` on the old owner, `Owner` write, `Children` array move, `GainedChild` on the new owner | complete for script; `Children` is only maintained here (see divergences) |
| Engine.Actor.SetCollision | SUB_826A6398 | write `bCollideActors`, `bBlockActors`, `bIgnoreEncroachers` (all three optional, default false) | partial: no collision hash or touch/encroachment checks |
| Engine.Actor.SetCollisionSize | SUB_825884C0 | write `CollisionHeight`/`CollisionRadius` on `CollisionComponent` when it exists | partial: no collision primitives or bounds update |
| Engine.Actor.SetCollisionType | SUB_82588570 | write `CollisionType` | partial: no collision primitives |
| Engine.Actor.SetTickIsDisabled | SUB_8258A800 | write `bTickIsDisabled`; `World::tick` checks the same property, so the level's tick lists are not needed | complete |
| Engine.Actor.SetBase | SUB_826A64D8 | compare and write `Base`, then send `BaseChange` to the actor | partial: no floor offset, skeletal attachment or attachment movement |
| Engine.Actor.SetDrawScale | SUB_825885F8 | write `DrawScale` | partial: no component transform or bounds update |
| Engine.Actor.SetDrawScale3D | SUB_825886A0 | write `DrawScale3D` | partial, as above |
| Engine.Actor.IsInPersistentLevel | SUB_8258C690 | true when the actor's outer level is `WorldInfo`'s persistent level; the optional flag only accepts that level here | partial: no level streaming |
| Engine.Actor.AllActors | SUB_826A8768 | `Vm::iterate` over `World::actors()`, skipping dead actors and non-`BaseClass` actors; the `out` actor is written each iteration | partial: `InterfaceClass` is not filtered |
| Engine.Actor.DynamicActors | SUB_826A8A00 | as AllActors, additionally skipping `bStatic` actors | partial: `InterfaceClass` is not filtered |
| Engine.Actor.LocalPlayerControllers | SUB_826AB3C0 | runs the compiled loop skeleton and yields nothing (no local player exists) | partial: no player/game viewport |
| Engine.Actor.GetALocalPlayerController | SUB_8258BDB8 | returns None and logs once | partial: no local player |
| Engine.Actor.ConsoleCommand | SUB_82588290 | log the command (`bWriteToLog` defaults to true) and return an empty string | partial: no console/viewport |
| Engine.Actor.GetLanguage | SUB_8258CEE0 | returns `INT`, the packages' `.int` locale | partial: no platform locale (see divergences) |
| Engine.Actor.SetForcedInitialReplicatedProperty | SUB_82588DF0 | reads both parameters and logs once | partial: no network replication, so there is no list to keep |
| Engine.WorldInfo.IsConsoleBuild | SUB_825853F8 | `ConsoleType <= 1` (Any and Xbox 360 are console builds; the optional parameter defaults to Any) | complete: this build is the Xenon one |
| Engine.DecalComponent.GetDecalMaterial | SUB_8250A5F0 | return the `DecalMaterial` property | complete |
| Engine.InterpActor.SetShadowParentOnAllAttachedComponents | SUB_824FF2E0 | no script state; logs once | partial: no attached components |
| Engine.PrimitiveComponent.SetHidden | SUB_823FBB50 | write `HiddenGame` and `HiddenEditor` | partial: no render components |
| Engine.PrimitiveComponent.SetBlockRigidBody | SUB_827AA8F0 | write `BlockRigidBody` | partial: no physics body to update |
| Engine.MeshComponent.GetNumElements | SUB_823FCEC8 | returns 0 (no mesh asset is loaded) | partial: no mesh resources |
| Engine.GameEffectSpeedController.QueueReset | SUB_8225FFC8 | clears `SpeedControlParaQueue` and its two cursors | partial: no game-speed/time-dilation consumer |

| Engine.WorldInfo.AllControllers | SUB_826A5C30 | `Vm::iterate` over `World::actors()`, skipping dead actors and non-`BaseClass` actors (the same loop as AllActors) | partial: no net relevancy filter |
| Engine.WorldInfo.AllNavigationPoints | SUB_826A51D8 | as AllControllers, used with `Engine.PlayerStart` | partial: no navigation graph |
| Engine.WorldInfo.GetMapName | SUB_82585DA8 | the persistent level's package name; the prefix flag does not change it | complete for a single persistent level |
| Engine.WorldInfo.GetGameSequence | SUB_825851F0 | returns None | partial: no Kismet |
| Engine.WorldInfo.NotifyMatchStarted | SUB_82585628 | reads the three flags, then logs once | partial: Kismet level events are not activated |
| Engine.WorldInfo.IsInSeamlessTravel | SUB_82585B68 | false | complete: no map travel |
| Engine.GameEngine.GetOnlineSubsystem | SUB_825A8D80 | returns None, logs once | partial: no online subsystem |
| Engine.GameInfo.GetNextPlayerID | SUB_82586BF0 | returns a process-global counter and increments it | complete: the recompiled body is the same counter |
| Engine.GameInfo.GetGameEngine | SUB_82586D40 | returns `World::game_engine()` | partial: a bare engine object, no subsystems |
| AliceGame.AliceGameInfo.getAliceGameEngine | SUB_82A8AD60 | returns the same `World::game_engine()` object | partial: `CurrentUserID` stays -1 (no profile) |
| Engine.Pawn.SetAnchor | SUB_82574BD8 | writes `Anchor` | partial: the navigation handle and AnchorItem are not resolved |
| Engine.Pawn.ClearPathStep | SUB_825756E8 | no-op, logs once | partial: no navigation path |
| Engine.Pawn.SetDesiredRotation | SUB_82573A88 | writes `DesiredRotation`, `bDesiredRotationSet`, `bLockDesiredRotation`, `bUnlockWhenReached`; returns whether the rotator changed | partial: no rotation interpolation |
| Engine.Actor.AllOwnedComponents | SUB_826A9360 | `Vm::iterate` over the actor's `Components` array, filtered by `BaseClass` | partial: subobject components do not exist |
| Engine.Actor.TouchingActors | SUB_826A9578 | runs the loop skeleton and yields nothing | partial: no collision or touch hash |
| Engine.Actor.AttachComponent | SUB_8258A5D8 | writes the component's `Owner` and `bAttached` | partial: no component scene |
| Engine.Actor.Trace | SUB_826A70C8 | reads every parameter; writes `HitLocation = TraceEnd`, zero `HitNormal`, zero `HitInfo`; returns None | partial: no collision geometry, every trace misses |
| Engine.Actor.MakeNoise | SUB_8258BB78 | reads both parameters, logs once | partial: no AI or hearing |
| Engine.Actor.EnableForceTranslucency | SUB_8258BDE8 | writes `bForceTranslucency` and `ForceTranslucencyAlpha` | partial: no renderer |
| Engine.PlayerController.SetViewTarget | SUB_82576F30 | writes `ViewTarget` | partial: no camera or viewport blend |
| Engine.PlayerController.HasClientLoadedCurrentWorld | SUB_82576E10 | true | complete for a local listen server |
| Engine.PlayerController.GetPlayerNetworkAddress | SUB_82575E70 | `127.0.0.1:0` | partial: no net driver |
| Engine.PlayerController.ClientUpdateLevelStreamingStatus | SUB_82577138 | reads all four parameters, logs once | partial: no level streaming |
| Engine.PlayerController.ClientFlushLevelStreaming | SUB_82577330 | no-op, logs once | partial: no level streaming |
| Engine.InventoryManager.InventoryActors | SUB_826AB1A8 | `Vm::iterate` over `InventoryChain` and the `Inventory.Inventory` links | complete for script inventory |
| Engine.HUD.GetConfigSettings | SUB_822F4508 | no-op, logs once | partial: no HUD renderer |
| Engine.UIInteraction.GetDataStoreClient | SUB_82510208 | returns None | partial: no Scaleform/UI data store |
| Engine.PrimitiveComponent.SetTranslation | SUB_823FC640 | writes `Translation` | partial: no component transform or bounds update |
| Engine.PrimitiveComponent.SetLightEnvironment | SUB_823FBD00 | swaps `LightEnvironment` and `PreviousLightEnvironment` | partial: no lighting |
| Engine.PrimitiveComponent.SetShadowParent | SUB_823FBC30 | writes `ShadowParent` and `bHasExplicitShadowParent` | partial: no shadows |
| Engine.SkeletalMeshComponent.AttachComponent | SUB_82712E00 | writes the component's `AttachedToSkelComponent` | partial: no skeleton or bone attachment |
| Engine.SkeletalMeshComponent.SetParentAnimComponent | SUB_82713BE0 | writes `ParentAnimComponent` | partial: no animation |
| Engine.SkeletalMeshComponent.SetAnimTreeTemplate | SUB_827159D8 | writes `AnimTreeTemplate` and `bAnimTreeInitialised` | partial: no animation tree evaluation |
| Engine.SkeletalMeshComponent.AllAnimNodes | SUB_82715BA8 | runs the loop skeleton and yields nothing | partial: no animation tree |
| Engine.MeshComponent.SetMaterial | SUB_823FCE20 | stores `Material` at `ElementIndex` in the `Materials` array | partial: nothing renders |
| Engine.MaterialInstanceTimeVarying.ClearRenderingThreadParameterMaps | SUB_82A8D768 | no-op, logs once | partial: no render thread |
| Engine.FaceFXAsset.MountFaceFXAnimSet | SUB_82581A60 | no-op, logs once | partial: no FaceFX |
| GFxUI.GFxMovie.Start | SUB_82A0A4E8 | reads `StartPaused`, returns false | partial: no Scaleform |
| GFxUI.GFxMovie.Advance | SUB_82A0B248 | reads `Time`, logs once | partial: no Scaleform |
| GFxUI.GFxMovie.SetFocus | SUB_82A0AD88 | reads both flags, logs once | partial: no Scaleform |
| AliceGame.AlicePawn.UpdateAliceDressLoading | SUB_82AAE690 | logs once | partial: no dress streaming |
| AliceGame.AlicePawn.AttachToEvent | SUB_82AABFD0 | reads the class, logs once | partial: no Kismet events |
| AliceGame.AlicePawn.GetVorpalBlade | SUB_82AAD2B8 | finds the first `AliceGame.VorpalBlade` in the inventory chain | complete for script inventory |
| AliceGame.AlicePawn.GetHobbyHorse | SUB_82AAD300 | same for `AliceGame.HobbyHorse` | complete for script inventory |
| AliceGame.AlicePawn.GetUserWonderlandDress | SUB_82AAE5C8 | returns `CurWonderlandDress` | partial: no profile |
| AliceGame.AlicePawn.SetCurAbilityCamera / SetCurCameraPreset | SUB_82AADB28 / SUB_82AADF18 | zeros the out struct | partial: no cameras |
| AliceGame.AlicePawn.GetCurAbilityCamera / GetPreviousAbilityCamera / GetCurCameraPreset / GetActiveCameraPreset | SUB_82AADCB0 / SUB_82AADE40 / SUB_82AAE0A0 / SUB_82AAD968 | zero the out struct and return false | partial: no cameras |
| AliceGame.AlicePawn.GetActiveCameraPresetNum | SUB_82AAD920 | returns 0 | partial: no cameras |
| AliceGame.AlicePawn.SetCurAbilityCameraNull / SetCurCameraPresetNull | SUB_82AADBD8 / SUB_82AADFC8 | log once | partial: no cameras |
| AliceGame.AliceGamePawn.AutoSetMaterialsForAllSkelComponents | SUB_82AAAF50 | reads the flag, logs once | partial: no mesh or materials |
| AliceGame.AliceGamePawn.SetMeshTranslationOffset | SUB_82573D58 | reads both parameters, logs once | partial: no mesh component |
| AliceGame.AlicePlayerController.DLCGetStatus | SUB_82AB29B0 | returns 0 (not installed) | partial: no DLC/online store |
| AliceGame.AttackActorInfo.Reset | SUB_824C9360 | clears `AttackActor`, the trigger counters, `bShieldDamage` and both actor lists | complete |
| AliceGame.AliceCheckPointManager.RegisterWhenPostBeginPlay | SUB_82A8AB68 | reads the actor, logs once | partial: checkpoint saving is not implemented |


## Game startup on the host

`src/core/game.cpp` runs the game part of `UGameEngine::LoadMap` in the order the
game's cooked script expects. The class comes from the config string
`Engine.GameInfo.DefaultGameType`; `Engine.GameInfo.GetDefaultGameClassPath`
reads it (`PathName(DefaultGameType)`). The static default
`Engine.GameInfo.SetGameType` returns the `Class` property (the class the event
was invoked on), so it does not choose the class in this build.

| Step | Event | Evidence and script-visible effect |
|---|---|---|
| 1 | read `DefaultGameType` | `Engine.GameInfo.DefaultGameType` is a config `StrProperty`; the cooked value is `AliceGame.AliceGameInfo` (`Engine.GameInfo.GetDefaultGameClassPath`, 31 B) |
| 2 | set `WorldInfo.NetMode = NM_ListenServer` | the Xenon process is server and client; `Engine.GameInfo.RestartPlayer` aborts when `bRestartLevel` is set in any other non-server mode |
| 3 | `Engine.Actor.Spawn(GameClass)` | `UGameEngine::LoadMap` spawns the GameInfo before the world begins play |
| 4 | `WorldInfo.Game = GameInfo` | `err`/`InitGame` spawn children that read `WorldInfo.Game` |
| 5 | `Engine.GameInfo.InitGame(Options, out ErrorMessage)` | 2022 B: clamps `MaxPlayers`/`MaxSpectators`, `GameDifficulty`, `TimeLimit`; spawns `BroadcastHandler`, `AccessControl` and `CheckPointManager`; reads the online subsystem |
| 6 | `Engine.GameInfo.InitGameReplicationInfo()` | 74 B: `ReceivedGameClass` on `GameReplicationInfo` (None here, guarded) |
| 7 | `World::begin_play` | `Engine.Actor.PreBeginPlay` (358 B) for every actor, then `PostBeginPlay` and `SetInitialState`; `AliceGameInfo.PostBeginPlay` (377 B) spawns `RemoteSpeaker_Generic` and `AliceSpeechManager`, `Engine.GameInfo.PostBeginPlay` (97 B) clamps `MaxIdleTime` |
| 8 | `Engine.GameInfo.PreLogin(Options, Address, out ErrorMessage)` | 375 B: AccessControl and perf/spectator options; none apply to the local player |
| 9 | `Engine.GameInfo.Login(Portal, Options, UniqueId, out ErrorMessage, out PlayerController)` | 2903 B: `FindPlayerStart` (627 B) -> `SpawnPlayerController` (53 B, `Engine.Actor.Spawn` of `PlayerControllerClass`) -> StartSpot/PRI -> `GetNextPlayerID` -> `ChangeName` |
| 10 | `Engine.GameInfo.PostLogin(PlayerController)` | 1318 B: counters, `GetPlayerNetworkAddress`, `GenericPlayerInitialization` (265 B), then `RestartPlayer` (1874 B) |
| 11 | `Engine.GameInfo.RestartPlayer(PC)` | 1874 B: `FindPlayerStart` -> `ChoosePlayerStart` (391 B) -> `RatePlayerStart` -> `SpawnDefaultPawnFor` -> `Possess` -> `SetPlayerDefaults` |
| 12 | `AliceGameInfo.SpawnDefaultPawnFor(PC, StartSpot)` | 433 B: sets `AliceArcheTypeID = 1`, spawns `DefaultPawnClass` with `AliceCachedArcheType[1]`, then `AlicePlayerController.PostSpawnPawn` |
| 13 | `Controller.Possess(Pawn, false)` / `AlicePlayerController.Possess` | 328 B / 651 B: `Pawn.PossessedBy`, `Controller.Pawn`, `SetFocalPoint`, `Restart`; the Alice override asks `getAliceGameEngine.CurrentUserID` and skips persistent save loading when it is -1 |

The PlayerStart used on the first level is
`Chapter1_L1_P.TheWorld.PersistentLevel.PlayerStart_0`; the pawn spawns at its
`Location` and `Rotation.Yaw`. With no viewport or input system the camera and
input do not exist: `SetViewTarget`, `GetPlayerNetworkAddress` and the player
tick are marked partial in `docs/KNOWN_DIVERGENCES.md`.

## Effect on the first level

`amr_world --ticks 90` before these natives: 5 script error groups (the missing
DecalComponent, WorldInfo, InterpActor and Actor natives) and 90 live actors.
After: **0 script error groups**, 93 live actors (three are spawned by
`PreBeginPlay` once it gets past the missing natives), and 22 VM log lines.
The same holds at 900 ticks.

## What `World` does not provide

`World` exposes `get_bool/get_float/get_object/get_name/get_vec/get_rot` and the
matching setters, but Engine natives also need:

- **Byte properties** (`Physics`, `CollisionType`). `World` has no
  `get_byte/set_byte`; `natives_engine.cpp` reads and writes the byte through
  `World::prop(name)` and `Object::props` instead.
- **Component and class references** (`CollisionComponent` is a
  `ComponentProperty`, not an `ObjectProperty`). `World::get_object` returns
  None for it; the same direct property read is used.
- **Non-actor property access.** `World::prop` only searches
  `Engine.Actor`. Component natives (`DecalComponent.GetDecalMaterial`,
  `PrimitiveComponent.SetHidden`, `PrimitiveComponent.SetBlockRigidBody`,
  `GameEffectSpeedController.QueueReset`) look properties up on the object's own
  class with `Class::find_prop`.
- **The `Children` array.** Adding/removing an element is done with
  `ScriptArray`, `prop_inner` and `array_resize` from `props.h`.
- **Level identity.** There is no per-actor level accessor; `IsInPersistentLevel`
  compares `self->outer` with `WorldInfo->outer`, which is the level object the
  packages use for `Outer`.
- **A local player.** There is no game viewport or player, so the player
  controller natives see none.

None of these required a change to `world.*`; if `World` grows byte accessors,
component getters and a level accessor, the helpers in `natives_engine.cpp` can
be replaced by them.

## Tests

`tests/unit/test_world_data.cpp` loads the nine packages, links and
instantiates them, adopts `Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins` and
skips (prints SKIP) when the package directory is absent. It covers:

- `SetTimer`/`IsTimerActive`/`GetTimerCount`/`GetTimerRate`/`ClearTimer` on a
  non-static level actor, a looping timer over exact `dt` steps (two calls every
  second tick with rate 0.25 and `dt` 0.25, counted through a probe native), the
  removal of a cleared timer and a one-shot timer;
- `Spawn` of a concrete, non-static, deletable Engine actor class (location,
  rotation, `WorldInfo`, `CreationTime`) and `Destroy`;
- `SetLocation`, `SetRotation`, `SetHidden`, `SetPhysics`, `SetCollision`,
  `SetDrawScale` and `SetTickIsDisabled` through a hand-built caller stream in
  the VM's memory bytecode layout, so the real parameter readers run;
- `AllActors` and `DynamicActors` counts against a manual count, with a real
  iterator body, and `LocalPlayerControllers` yielding zero times;
- `WorldInfo.IsConsoleBuild` with an omitted and an explicit console type.
