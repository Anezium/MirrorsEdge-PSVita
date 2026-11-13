# UE3 compatibility matrix

Columns: symbol, subsystem, UE3 source file (reference build 10897, read-only, outside the repo),
target evidence (what in the game's own data or recompiled binary supports the row), version
compatibility, implementation status, priority, tests, confidence.

Version compatibility values:
- **MATCH**: the behaviour or format was checked against the game's data or the recompiled target.
- **PARTIAL_MATCH**: the same symbol exists in the reference; behaviour not yet compared with the target.
- **VERSION_DIVERGENCE**: the game's version differs from the reference, and the difference is known.
- **GAME_CUSTOM**: Spicy Horse code (AliceGame), absent from any engine source.
- **THIRD_PARTY**: middleware (Kynapse, Scaleform via GFxUI).
- **NOT_FOUND**: nothing of that name in the reference.
- **UNVERIFIED**: assumed, not checked.

A name alone never gives MATCH.

## Core infrastructure

| Symbol | Subsystem | UE3 source | Target evidence | Version compat | Implementation | Prio | Tests | Confidence |
|---|---|---|---|---|---|---|---|---|
| FPackageFileSummary | Core/linker | Core/Src/UnLinker.cpp | 9 packages: tag, v690/0, engine 6759, cooker 107 | MATCH | `package.cpp` | P0 | `package_*` unit tests; 9 real packages | high |
| FObjectImport / FObjectExport | Core/linker | Core/Src/UnLinker.cpp | 86,903 exports, 3,056 imports, 0 unresolved | MATCH | `package.cpp`, `linker.cpp` | P0 | real packages | high |
| UObject header (StateFrame, NetIndex) | Core | Core/Src/UnObj.cpp | 86 objects with RF_HasStack parse exactly | VERSION_DIVERGENCE (QWORD ProbeMask before v691) | `linker.cpp`, `instance.cpp` | P0 | real packages | high |
| UField / UStruct serialisation | Core | Core/Src/UnClass.cpp | 56,018 fields end at SerialSize | VERSION_DIVERGENCE (SuperField in UField before v756) | `linker.cpp` | P0 | real packages | high |
| UState / UClass serialisation | Core | Core/Src/UnClass.cpp | 2,429 classes, 167 states exact | VERSION_DIVERGENCE (IgnoreMask before v691) | `linker.cpp` | P0 | real packages | high |
| UFunction serialisation | Core | Core/Src/UnClass.cpp | 10,655 functions exact | MATCH | `linker.cpp` | P0 | real packages | high |
| UProperty and subclasses | Core | Core/Src/UnProp.cpp | all property exports exact; BitMask not on disk | MATCH | `linker.cpp` | P0 | real packages | high |
| SerializeExpr (bytecode grammar) | Core/VM | Core/Inc/ScriptSerialization.h | 10,866 / 10,866 bodies reach their stored memory size | MATCH (0x59/0x5A unused) | `script.cpp` | P0 | `transcoder_*` test; real packages | high |
| ScriptPointerType = 8 bytes | Core/VM | Core/Inc/UnVcWin32.h (Win32) | memory sizes match only with 8-byte refs | MATCH (Xenon too) | `script.cpp` | P0 | real packages | high |
| FPropertyTag, tagged properties | Core | Core/Inc/UnPropertyTag.h, Core/Src/UnProp.cpp | 295,555 tags, 0 size mismatches | MATCH, plus game facts in KNOWN_DIVERGENCES | `instance.cpp` | P0 | `instance_*` tests; real packages | high |
| Immutable struct binary form | Core | Core/Src/UnProp.cpp | CoverSlot = 126 B with transient members | VERSION_DIVERGENCE (all members serialised) | `instance.cpp` | P0 | real packages | high |
| EObjectFlags (CDO, archetype, stack, native) | Core | Core/Inc/UnObjBas.h | 2,429 flagged CDOs = Class::cdo targets | MATCH | `package.h` | P0 | real packages | high |
| ProcessInternal / CallFunction | Core/VM | Core/Src/UnCorSc.cpp | not yet traced on the target | PARTIAL_MATCH | `vm.cpp` | P0 | 9 `vm_*` tests | medium |
| Optional params (EX_DefaultParmValue) | Core/VM | Core/Src/UnCorSc.cpp | 667 tokens in the game | PARTIAL_MATCH | `vm.cpp` | P0 | `vm_optional_parameter_default` | medium |
| Out params (FOutParmRec) | Core/VM | Core/Src/UnCorSc.cpp | 1,892 EX_LocalOutVariable in the game | PARTIAL_MATCH | `vm.cpp` | P0 | `vm_out_parameter` | medium |
| Iterators (PRE/POST_ITERATOR) | Core/VM | Core/Inc/UnScriptMacros.h | 299 EX_Iterator, 45 EX_DynArrayIterator | PARTIAL_MATCH | `vm.cpp` (`iterate`) | P0 | `vm_dynamic_array_length_and_element` | medium |
| States, GotoState, labels | Core/VM | Core/Src/UnObj.cpp | 167 states, 28 label tables | PARTIAL_MATCH | `vm.cpp` | P0 | `vm_goto_state_runs_begin_state` | medium |
| Latent functions (Sleep, FinishAnim, MoveTo) | Engine | Engine/Src/UnActor.cpp | 7 latent natives indexed | PARTIAL_MATCH | missing | P1 | - | low |
| Timers (SetTimer, ClearTimer) | Engine | Engine/Src/UnActor.cpp | `sub_8258AD90`, `sub_8258AEF8` | PARTIAL_MATCH | missing | P0 | - | low |
| Physics (physWalking, physFalling, MoveSmooth) | Engine | Engine/Src/UnPhysic.cpp | `Actor.MoveSmooth` 3969 | PARTIAL_MATCH | missing | P1 | - | low |
| Kynapse | AI | absent | 16 natives mapped (REPORT-E) | THIRD_PARTY | missing | P2 | - | low |
| Scaleform (GFxUI) | UI | GFxUI headers only | 126 natives, 12 movies | THIRD_PARTY | missing | P2 | - | low |

## Natives

`tools/compat_matrix.py` writes one row per native to `tests/golden/compat_matrix.csv` (2,781 rows).
Command: `python3 tools/compat_matrix.py`. It reads `native_inventory.csv`, `native_closures.csv`, the
reference tree (2,067 exec definitions found by name) and the runtime's registered natives.

| Subsystem | GAME_CUSTOM | THIRD_PARTY | PARTIAL_MATCH | NOT_FOUND |
|---|---:|---:|---:|---:|
| AliceGame | 304 | | | |
| Core | | | 239 | 4 |
| Engine | | | 1,246 | 713 |
| GameFramework | | | 43 | 6 |
| GFxUI | | 126 | | |
| Kynapse | | 16 | | |
| IpDrv | | | | 84 |

Priority: P0 = Core, or 100+ static call sites; P1 = 10-99; P2 = 1-9; P3 = no static reference.

| Priority | Implemented | Missing |
|---|---:|---:|
| P0 | 155 | 105 |
| P1 | 0 | 148 |
| P2 | 0 | 895 |
| P3 | 0 | 1,478 |

Implemented: the 155 indexed Core natives (`SaveConfig`, index 536, is still missing). Their tests
are synthetic unit tests, so their version compatibility stays PARTIAL_MATCH until a trace from
the recompiled target is compared.

Largest missing P0 natives by static call sites: `Actor.SetTimer` 198, `Canvas.SetPos` 178,
`Canvas.DrawText` 176, `AliceCheckpoint.GetAlicePlayerController` 175 (game), `Actor.SetRotation`
173, `Actor.PlaySound` 163, `Actor.Spawn` 160, `AliceGamePawn.IsDoingSpecialMove` 158 (game),
`AliceGameInfo.getAliceGameEngine` 153 (game), `Actor.SetLocation` 151, `Object.GetFuncName` 139,
`Object.NotEqual_InterfaceInterface` 139, `Actor.SetPhysics` 129, `ParticleSystemComponent.SetTemplate`
116, `ConsoleCommand` 113 (4 classes), `Actor.ClearTimer` 112.

IpDrv's 84 natives (online subsystem) have no recompiled mapping and are planned as explicit
offline stubs that log their use.
