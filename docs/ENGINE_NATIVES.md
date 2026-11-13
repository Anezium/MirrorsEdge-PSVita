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
