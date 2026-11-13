# Porting progress

A milestone is marked passed only with the command, the evidence and its limits. Host results
come from an Apple M5; console results from the user's PS Vita (192.168.1.23).

| Milestone | Status | Evidence |
|---|---|---|
| M0 runtime builds and starts on the Vita | **passed on hardware** (2026-11-13) | below |
| M1 package loading and valid objects | **passed on host** (console: loading and linking only) | below |
| M2 UnrealScript and native dispatch | **in progress, running real script on host**: all 194 referenced Core natives, 28 Engine actor natives, world, timers, states, latent actions; first level begins play and ticks with no script error | below |
| M3 scene with a controllable camera | not started | |
| M4 animated character with movement and collision | not started | |
| M5 first interactive sequence (Kismet, Matinee) | not started | |
| M6 sustained gameplay, save/load, performance | not started | |

## M0 on the console (2026-11-13)

Build: `cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release &&
cmake --build build/vita` (commit `d388666`), VPK 171,525 B. Data: the 7 script packages,
uncompressed by `tools/amr_unpack.py`, copied by FTP to `ux0:data/amr/packages/` (100 MB with the
two level packages, 40 s). VPK installed by hand from VitaShell, launched with vitacompanion
(`launch AMRV00001`), log read back by FTP. Log kept outside the repository at
`amr-data/m0-console-20261113.log`.

Measured on the console:

| Item | Value |
|---|---|
| Packages loaded / failed | 7 / 0 |
| Load time AliceGame.upk (77,112,250 B) | 25.23 s (3.06 MB/s) |
| Load time Engine.upk (10,818,961 B) | 3.82 s |
| Link time, all 7 packages | 2,980 ms (host: 62 ms) |
| Objects | 85,361 |
| Fields parsed / failed | 56,018 / 0 |
| Bytecode bodies transcoded exactly | 10,866 / 10,866 |
| Unresolved imports | 0 (38 native-only objects synthesized) |
| Kernel free memory outside the heap, before and after | user 106,954,752 B, CDRAM 117,440,512 B, phycont 27,262,976 B |

Reading: the console produces exactly the host's linker results. The 256 MiB newlib heap was
granted and 102 MiB of user memory remained outside it, so the extended-memory attribute
(`ATTRIBUTE2=12`) took effect: 256 + 102 is about the documented 365 MiB budget.

Limits found:
- The free-memory probe sits outside the newlib heap, so it cannot show how much of the heap the
  packages and objects use. Next probe: heap statistics (`mallinfo`) before and after each step.
- Loading is slow: 29 s for the script packages, mostly AliceGame.upk read whole. The full file
  holds sounds, meshes and animations next to the script. Next step: an offline script image
  (only classes, functions and defaults), and streaming reads for the rest.
- The 48x link-time gap (2.98 s against 62 ms) is the first CPU data point for this design. It is
  one-off work, not per frame.

## M1 on the host

`amr_inspect ../amr-data/packages Core Engine GameFramework IpDrv GFxUI Kynapse AliceGame
Chapter1_L1_P Chapter1_L1_Doctor_Ins`: 86,903 exports, 3,056 imports, 0 unresolved, 41 native-only
objects synthesized, 56,018 fields parsed and 0 failed, 10,866 / 10,866 bytecode bodies whose
memory-layout size equals the stored ScriptBytecodeSize. Unit tests (synthetic packages, no game
data): `build/host/amr_unit_tests`.

## M1 and M2 on the host (2026-11-13, commit `1fa22b4`)

- Objects: 30,160 instantiated from 295,555 tagged properties, 0 parse failures
  (`amr_instances`); config and localized values from `Coalesced_INT.bin` applied to class
  defaults (`amr_config`: 110 files, 4,360 keys, 0 import failures).
- Script: `amr_run` calls 4,609 candidate functions of the game with 3 input sets each:
  8,954 calls succeed, deterministic across runs; the rest fail on natives not written yet
  (audio, animation, player, Scaleform, Kismet), ranked in `docs/SCRIPT_SMOKE.md`.
- World: `amr_world` adopts the 90 actors of `Chapter1_L1_P` and `Chapter1_L1_Doctor_Ins`, routes
  BeginPlay (3 more actors are spawned by script), then runs 900 ticks at 30 Hz with 0 script
  errors, 112 script steps and 0.024 ms per tick on the M5 (not a Vita figure).
- Unit tests: 70 cases (synthetic packages, plus 5 that use the real packages when present).

Not done for M2: no GameInfo, PlayerController or Pawn yet (`WorldInfo.Game` is None), config
is applied to class defaults only (level objects were created before it), Kismet sequences do
not run, no collision or physics. The VM has not run on the console yet.

## Measurements that size the remaining work

- `docs/NATIVE_INVENTORY.md`: 2,781 natives declared, 1,224 referenced by bytecode, 200 by index.
- `docs/NATIVE_CLOSURES.md`: the recompiled code reachable from those natives through direct
  calls is 18.2 MB (7.8% of the game's code). 50,658 indirect calls are not followed, so each
  figure is a lower bound.
