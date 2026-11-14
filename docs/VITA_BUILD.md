# PS Vita build (M2 world run)

Status: the Vita app runs the full world on Vita3K (functional check); it has
not been run on a console yet. The last console contact was M0
(`docs/PORTING_PROGRESS.md`); on 2026-11-14 the console did not answer
(192.168.1.23 down, ports 1337/1338 closed).

## Prerequisites

VitaSDK at `/Users/anezium/vitasdk` (GCC 15.2), CMake 3.16+, Ninja.

    export VITASDK=/Users/anezium/vitasdk
    export PATH=$VITASDK/bin:$PATH

## Build

    cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build/vita

Output: `build/vita/amr_vita.vpk` (about 370 KiB; 373,007 bytes as built with the
game startup file in the link); `build/vita/eboot.bin`
and `build/vita/amr_vita.velf` are intermediates. The Vita target now links the
whole core (`AMR_CORE_SOURCES`: package, linker, script, props, instance,
config, vm, natives_core, natives_engine, world, and game once that file is in the list). Every file compiles with
`arm-vita-eabi-g++ -std=c++17` with no portability fix; the one libc difference
that matters is printf: newlib prints `%zu` literally and does not consume the
argument, so the Vita program uses `%llu` with explicit casts.

Host build (tests, tools), separate directory:

    cmake -S . -B build/host-g -G Ninja -DCMAKE_BUILD_TYPE=Release
    cmake --build build/host-g && ./build/host-g/amr_unit_tests

## Stage the data

    tools/stage_vita_data.sh [destination]

Default destination: `.../amr-data/vita-stage/data/amr`. The script copies
every `*.upk` from `amr-data/packages` into `packages/`, copies
`Coalesced_INT.bin` from `amr-data/` (or from
`mac-run/game/AliceGame/CookedXenon/`), and writes `packages.txt` with the nine
names the app loads (Core, Engine, GameFramework, IpDrv, GFxUI, Kynapse,
AliceGame, Chapter1_L1_P, Chapter1_L1_Doctor_Ins). It only creates directories
and copies files; it never deletes anything and writes only under the
destination.

## Run in Vita3K

    tools/vita3k_run.py build/vita/amr_vita.vpk

The runner needs an isolated Vita3K copy with firmware (`../amr-vita3k` by
default). It installs the VPK under `portable/fs/ux0/app/AMRV00001`, hard-links
the staged packages, `packages.txt` and `Coalesced_INT.bin` into
`portable/fs/ux0/data/amr`, writes the `autoexit` marker (the app exits after
logging; Vita3K only writes a guest file once the guest closes it), starts the
emulator on the title, waits for the `autoexit file present` line and copies
`amr.log` plus the emulator log to `../amr-data/vita3k-runs/<time>/`. A cycle
takes about 3 s of emulator time. Vita3K timings and memory figures do not
measure a PS Vita: use it to check boot, paths and results, then confirm on the
console.

Result (2026-11-14, run `20261114T034539`): the log matches the host
`amr_world` scenario on every count (see the table in `REPORT-G.md`): 86,983
objects linked, 30,160 instantiated, 4,360 config keys, 90 level actors, 5,497
BeginPlay steps, 93 actors live, 112 steps per tick, 0 script error groups,
game time 30.000 s. Three runs gave the same counts; only emulator timings
moved. The host `amr_world` now also starts the game (GameInfo, player
controller, pawn); the Vita program keeps the M2 sequence until `start_game`
is wired in.

## Install on the console (manual)

1. Copy the staging `amr` folder to `ux0:data/amr`, so
   `ux0:data/amr/packages/*.upk`, `ux0:data/amr/Coalesced_INT.bin` and
   `ux0:data/amr/packages.txt` exist. Only missing or changed files need to be
   uploaded (the seven M0 packages are unchanged; the two level packages and
   the coalesced file are new).
2. Back up `ux0:app/AMRV00001/eboot.bin`, then replace it with
   `build/vita/eboot.bin`. The title id and `param.sfo` do not change, so no
   VPK reinstall is needed.
3. Launch (`vitacompanion`, port 1338: `launch AMRV00001`). With no `autoexit`
   marker on the console, the app waits for START after logging.

## Log contents

`ux0:data/amr/amr.log`, created under `ux0:data/amr`, stdio with a flush after
every line, mirrored to stdout (Vita3K copies TTY output into its own log).

- build date/time, requested newlib heap and main stack, log path.
- kernel free memory (`sceKernelGetFreeMemorySize`: user, cdram, phycont)
  before and after; newlib heap (`mallinfo`: arena, used, free) after each
  phase.
- per package: file size, load time (`sceKernelGetProcessTimeWide`, us),
  version/engine/cooker, name/import/export counts, heap used.
- `phase load` total, then link time, object count, `LinkStats` lines
  (exports, imports, unresolved, synthesized, fields, bytecode, native
  indices), the first 20 linker errors.
- `instantiate`: time, objects/CDOs/archetypes/struct defaults, tagged
  property counts and mismatch groups.
- `config load` (files, sections, keys) and `config` (classes, values applied
  or inherited, import failures); a missing file skips the phase with a line.
- `release raw bytes`: heap used before and after the package images are
  freed.
- `adopt levels`, `level actors <n>, WorldInfo <path>`, `begin play`,
  `%d ticks of %.4f s ...`, `tick ms min/median/max`, the actor summary,
  `script error groups`, the VM log lines, VM call counts.
- finally kernel and heap memory again, object/package totals, then the START
  wait (or `autoexit file present`).

Summary lines use the same text as the host `amr_world` so the two logs can be
diffed. Out-of-memory and `VmError` are caught per phase (load, link,
instantiate, config, adopt, BeginPlay, each tick) and logged; the program then
stops before the next phase instead of crashing.

## Memory choices

- `_newlib_heap_size_user = 256 MiB` (`src/vita/main.cpp`). The SDK default is
  128 MiB; the nine packages are 100,881,085 bytes on disk and every package
  is read whole while linking and instantiating. The raw images are released
  after instantiation (`Package::release_bytes`), so only the live graph stays
  in the heap for the world run.
- Measured in Vita3K: heap used 113,859,304 B after load, 142,148,664 B after
  link, 153,784,744 B after instantiate (peak), 49,843,888 B after the release,
  50,943,072 B at the end. The 256 MiB reservation leaves about 100 MB of
  headroom. Not a Vita measurement.
- `sceUserMainThreadStackSize = 1 MiB`, above the SDK default, because linking
  and instantiation recurse.
- `ATTRIBUTE2=12` in the generated `param.sfo` (read back from the VPK), the
  community convention for the extended-memory budget (365 MiB instead of the
  normal 256 MiB). The SDK headers do not document this field; its meaning and
  the real budget are unverified.

## Not tested

The whole M2 run on hardware: heap reservation, malloc behaviour at 154 MB
used, `ux0:data` I/O, timings, log flushing, START polling,
`sceKernelExitProcess` and the eboot replacement were not exercised on a
console. No rendering; no VPK reinstall is needed for this update.
