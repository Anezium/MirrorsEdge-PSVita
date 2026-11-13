# Script smoke test

How much of the game's own UnrealScript the VM runs today. The tool links nine packages, instantiates every CDO and calls each candidate function three times with fixed inputs, the class default object as self. Every call uses a fresh parameter buffer; results after the first run are compared with a second load/link/execute pass in the same process. This is a measurement of our VM and its natives, not ground truth for the shipped game.

## Command

```
cmake -S . -B build/run -G Ninja -DCMAKE_BUILD_TYPE=RelWithDebInfo
cmake --build build/run --target amr_run amr_unit_tests
./build/run/amr_unit_tests
./build/run/amr_run ../amr-data/packages \
  Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame Chapter1_L1_P Chapter1_L1_Doctor_Ins \
  --csv tests/golden/script_smoke.csv --doc docs/SCRIPT_SMOKE.md
```

## Totals

| item | value |
| --- | ---: |
| functions (native and script) | 10655 |
| non-native functions with bytecode | 7874 |
| candidates | 4609 |
| — pure (no missing native, no EX_New/EX_Context, no unresolved or bodyless call) | 1443 |
| not pure: missing natives / EX_New / EX_Context / unresolved call / bodyless callee | 2075 / 127 / 2855 / 1734 / 398 |
| skipped: latent or iterator / backward jump outside pure code / bodyless callee | 0 / 525 / 293 |
| executed candidate functions | 3791 |
| calls attempted (3 input sets each) | 11373 |
| calls that returned normally | 8738 (77%) |
| calls that raised (of which timed out, crashed) | 2635 (1, 0) |
| distinct error groups | 221 |
| VM steps executed | 170547 |

Candidates are non-native functions with bytecode declared by a class, whose parameters are Int, Float, Bool, Byte, Name, Str, Vector or Rotator. Functions owned by a state, on classes without CDO values, or with other parameter kinds are not candidates: 730 / 0 / 2535. The purity rows overlap.

## Top 40 error groups

| calls | message |
| ---: | --- |
| 413 | native not implemented: Engine.UIScene.GetWorldInfo |
| 172 | native not implemented: GFxUI.GFxMovie.ActionScriptVoid |
| 118 | native not implemented: Engine.Actor.SetTimer |
| 107 | native not implemented: Engine.GameEngine.GetOnlineSubsystem |
| 102 | native not implemented: Engine.Actor.ClearTimer |
| 66 | native not implemented: Engine.Actor.Spawn |
| 63 | native not implemented: Engine.Actor.SetCollision |
| 61 | operand is not a property |
| 57 | native not implemented: Engine.Actor.Destroy |
| 50 | native not implemented: Engine.Actor.IsTimerActive |
| 48 | native not implemented: Engine.Actor.SetPhysics |
| 45 | native not implemented: Engine.Actor.SetRotation |
| 37 | native not implemented: Engine.Actor.LocalPlayerControllers |
| 36 | native not implemented: Engine.Actor.SetHidden |
| 27 | native not implemented: AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 27 | native not implemented: Engine.ParticleSystemComponent.SetTemplate |
| 27 | native not implemented: Engine.PlayerController.ConsoleCommand |
| 27 | native not implemented: GFxUI.GFxMovie.SetFocus |
| 26 | native not implemented: Engine.Actor.Trace |
| 25 | native not implemented: Engine.AnimNodeSequence.SetAnim |
| 24 | native not implemented: Engine.Actor.PlaySound |
| 21 | native not implemented: Engine.Actor.AllActors |
| 21 | native not implemented: Engine.Actor.MakeNoise |
| 21 | native not implemented: Engine.ParticleSystemComponent.SetActive |
| 18 | native not implemented: Engine.GameUISceneClient.GetActiveScene |
| 18 | native not implemented: Engine.SequenceObject.GetWorldInfo |
| 16 | native not implemented: Engine.AudioComponent.Stop |
| 15 | native not implemented: AliceGame.AliceGameWeaponBase.GetWeaponMesh |
| 15 | native not implemented: Engine.Engine.IsEditor |
| 15 | native not implemented: Engine.InventoryManager.InventoryActors |
| 15 | native not implemented: Engine.ParticleSystemComponent.DeactivateSystem |
| 15 | native not implemented: Engine.SkeletalMeshComponent.SetSkeletalMesh |
| 15 | native not implemented: GFxUI.GFxMovie.Invoke |
| 12 | native not implemented: AliceGame.AlicePlayerCamera.Project |
| 12 | native not implemented: Engine.Actor.AllOwnedComponents |
| 12 | native not implemented: Engine.Actor.DrawDebugCylinder |
| 12 | native not implemented: Engine.AudioComponent.Play |
| 12 | native not implemented: Engine.LightComponent.UpdateColorAndBrightness |
| 12 | native not implemented: Engine.Pawn.GetPawnViewLocation |
| 12 | native not implemented: Engine.PlayerController.ClientTravel |

Messages are grouped with the trailing ` in <function> @<offset>` removed, so one row is one VM or native failure.

## Missing natives by first execution failure

For each candidate the first failing call of the three is taken; the table counts the candidates whose first failure was `native not implemented` on that native. Top 20 of 214:

| candidates | native |
| ---: | --- |
| 142 | Engine.UIScene.GetWorldInfo |
| 58 | GFxUI.GFxMovie.ActionScriptVoid |
| 39 | Engine.Actor.SetTimer |
| 36 | Engine.GameEngine.GetOnlineSubsystem |
| 34 | Engine.Actor.ClearTimer |
| 22 | Engine.Actor.Spawn |
| 21 | Engine.Actor.SetCollision |
| 19 | Engine.Actor.Destroy |
| 17 | Engine.Actor.IsTimerActive |
| 16 | Engine.Actor.SetPhysics |
| 15 | Engine.Actor.SetRotation |
| 14 | Engine.Actor.LocalPlayerControllers |
| 12 | Engine.Actor.SetHidden |
| 9 | AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 9 | Engine.Actor.Trace |
| 9 | Engine.ParticleSystemComponent.SetTemplate |
| 9 | Engine.PlayerController.ConsoleCommand |
| 9 | GFxUI.GFxMovie.SetFocus |
| 8 | Engine.Actor.AllActors |
| 8 | Engine.Actor.PlaySound |

## Missing natives by static reach

Candidates whose walked bytecode reaches the native, directly or through calls resolved on the owning class. Top 20 of 588:

| candidates | native |
| ---: | --- |
| 254 | Engine.Actor.SetPhysics |
| 206 | Engine.Actor.LocalPlayerControllers |
| 183 | Engine.Actor.SetTimer |
| 178 | Engine.Actor.Spawn |
| 138 | Engine.Actor.PlaySound |
| 114 | Engine.Actor.SetLocation |
| 113 | Engine.Actor.ClearTimer |
| 102 | AliceGame.AliceGamePawn.PlayConfigAnim |
| 94 | Engine.GameEngine.GetOnlineSubsystem |
| 92 | Engine.Actor.SetRotation |
| 90 | Engine.Actor.SetCollision |
| 86 | AliceGame.AliceGamePawn.IsDoingSpecialMove |
| 86 | Engine.SequenceEvent.CheckActivate |
| 80 | Engine.Actor.SetHidden |
| 79 | Engine.Actor.Destroy |
| 71 | Engine.AudioComponent.Play |
| 70 | Engine.PrimitiveComponent.SetHidden |
| 68 | Engine.Actor.Trace |
| 68 | Engine.WorldInfo.GetLocalPlayerPawn |
| 64 | GFxUI.GFxMovie.ActionScriptVoid |

## Throughput and determinism

The execution phase took 23.321 s for 170547 VM steps: **0.007 million steps per second**. Harness overhead dominates that wall time: the average completed call is 15 steps, every call runs in a forked copy of the runtime, and 1 calls hit the 200 ms watchdog. Inside the calls the VM spent 0.751 s (0.2 million steps per second); the 101 successful calls of at least 100 steps, which amortise the per-call setup, ran 44897 steps in 0.015 s (3.1 million steps per second), the closest figure to interpreter speed. Calls above the 5000000-step budget: 0 (largest completed call 4840 steps). Loading, linking, instantiation and static reach are excluded. The pipeline ran twice; candidate count, purity, skips, ok/raised calls, error groups, both native rankings, VM step count and every golden row matched exactly.

## Golden file and limits

`tests/golden/script_smoke.csv` has one row per call that returned normally: function path, input set index, return value and out parameters. It is a regression baseline of this VM, not of the shipped game, so a change there means the VM or a native changed behaviour, not that the game disagrees. Candidates whose reach holds a callee without bytecode are skipped before execution: that path in the VM corrupts managed parameters. Only the nine loaded packages are covered; engine-driven events, states, delegates and calls made on other objects (EX_Context) are not followed by the reach walk, so static counts are lower bounds.
