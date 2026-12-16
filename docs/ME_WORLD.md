# GOG 41238 tutorial world

Run the host checks in `contracts/2026-12-16-me-tutorial-world.contract.md`.
`me_world` checks adoption, not gameplay. `--play` starts a separate fresh
world, selects the GameMode of `TrainingArea UIDataProvider_TdMaps`, runs
InitGame, routes BeginPlay by level, and checks local player creation and
the first 60 ticks. A missing binding or event error is a failure, even if
the script subsequently creates a controller.

## Ownership correction

The old bake iterated every mesh component export in a map package. A
package is not a list of placements. The independent package census
(`$D/reports/me-actor-inheritance.log`) found 3746 native actor slots, 3744
non-null references, 2564 direct component exports under those actors and
219 component templates outside the level. Of the templates, 198 carried
meshes. Six template owners were InterpActors.

There are **29** live InterpActors: 21 own explicit component exports, eight
inherit a prefab component without exporting an override. Each of the eight
needs a separate VM child with its own owner and transform. The VSC binding
uses the child path; ALC3 relocates the pair (actor export, template export)
to the matching private child. The PC cache identity changed. The cooker
compares each relocated triangle's corners, rank, actor, component and flags
against the flat source. Do not mix the old scene or ALC3 with this world.

## Host results, 2026-12-16

- `$D/world-qual-2`: 2408 rendered placements, 736039 triangles, 3419 draws,
  957 batches, 284 textures, 1492 atlas and 885 vertex lightmaps. All 533
  material overrides preserved. Six levels emit LOD clusters; seven maps
  load. The audio level has no static collision.
- Seven ALC3 levels, 2411 mesh instances, 73 blockers, 113 BSP faces.
  Separate trigger image: 62 volumes, 744 faces. 12066105 bytes total.
- After releasing package bytes: 3744 actors, 159 tutorial checkpoints,
  29 resolved mobile bindings, 28 visible. The checkpoint trace hits
  `StaticMeshActor_162` at Z=5760 with normal Z=1.
- Of 338 sequence exports, 228 are UIStateSequence, 70 UISequence and five
  belong to Prefabs. The 35 level-owned graphs contain 127 `SeqEvent_`
  and 104 `SeqEvt_` events. Registration: 231 VM calls, zero errors.
- The old ALC3 is rejected at load. The old VSC fails the live actor set
  check. Logs: `$D/reports/me-j3a-stale*.log`, `me-j3-b-{tests,collision,scene,lod,play}.log`
  and `me-j3-c-world.log`. 1131 unit tests passed.

The original play probe crashed on a write to `TimerTimeDilation`. The PC
`Engine.Actor.TimerData` exports only TimerObj, Count, Rate, FuncName and
bLoop. Both the set and tick paths now support that layout. The next probe
reached `TdSPTutorialGame` and `TdPlayerController` login but failed during
InitInputSystem; this is not playable. No device metrics in `ME_SP00.md`
apply to the corrected assets until another physical qualification.
