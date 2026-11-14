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

## Package loader: whole image or streamed bodies

`Package` has two loaders (`src/core/package.h`):

- `Mode::kWhole` keeps the file image in memory, as all earlier builds did. It
  is the comparison path and what `Package::load(name, bytes)` uses for
  packages built in memory.
- `Mode::kStream` reads the summary and the name, import and export tables at
  open, then an export body the first time a parser asks for it
  (`Package::export_reader`). This is the default and what the Vita app asks
  for explicitly.

In stream mode a field body (class, function, state, script struct, enum,
const, property) is read whole: `Linker::parse_field` parses it from the first
byte to the last and requires that nothing is left. An instance body is read
only up to the end of its tagged property list. A small scan walks the tag
headers (name, type, size, array index, and the struct or enum type name a
struct or byte tag carries), steps over each value by its declared Size, and
stops on the terminating None; the cooked native data after the list (texture
pixels, sound data, mesh data, animation curves) stays on disk. For an export
whose outer is another export the scan also tries the 4, 8, 12 and 16-byte
subobject template-record offsets the instancer probes, and accepts one only
if it ends on None with every tag type a property kind. Readers report the full
serial size but only the bytes loaded are readable; a parse that reaches past
them fails instead of touching stale bytes. `amr_inspect ... --read-stats`
counts the overruns, and the nine packages report 0.

```cpp
pkg = amr::Package::load_file(path, amr::Package::Mode::kStream, &err);
```

Host tools keep calling `Package::load_file(path, &err)`; that uses the default
mode, which `AMR_PACKAGE_MODE=whole|stream` selects, so any tool can be run both
ways without a rebuild. Bodies are cached per export in 256 KiB arena blocks and
dropped by `Package::release_bytes()`, which also closes the file.

Measured on the host (`amr_inspect ../amr-data/packages <9 names> --read-stats`,
export data = the serialised bodies of all exports):

| package | file B | export data B | read, whole B | read, stream B | never read B |
| --- | ---: | ---: | ---: | ---: | ---: |
| Core | 191,236 | 68,147 | 191,236 | 189,411 | 0 |
| Engine | 10,818,961 | 7,729,500 | 10,818,961 | 5,505,059 | 4,711,310 |
| GameFramework | 557,234 | 329,489 | 557,234 | 391,595 | 69 |
| IpDrv | 167,280 | 63,488 | 167,280 | 167,010 | 33 |
| GFxUI | 86,521 | 30,452 | 86,521 | 88,071 | 33 |
| Kynapse | 292,071 | 116,499 | 292,071 | 291,355 | 69 |
| AliceGame | 77,112,250 | 73,314,753 | 77,112,250 | 15,716,291 | 1,651,458 |
| Chapter1_L1_P | 3,245,692 | 3,218,666 | 3,245,692 | 194,507 | 2,953,228 |
| Chapter1_L1_Doctor_Ins | 12,036,821 | 11,881,428 | 12,036,821 | 1,308,417 | 5,696,637 |
| total | 104,508,066 | 96,752,422 | 104,508,066 | 23,851,716 | 15,012,837 |

Stream reads are 7,442,855 B of summary and tables plus 16,408,861 B of body
reads, of which 15,443,970 B are kept (the rest is read-ahead and layout-probe
windows); the parsers reach 15,442,698 B of the kept bodies. 86,178 of 86,903
exports are opened; the 725 never opened are exports whose class is intrinsic or
not linked (ShaderCache 5,976,471 B, StaticMesh 4,091,593 B, Level 3,121,832 B,
LightMapTexture2D 1,510,122 B, ...). The large instance classes are opened but
their native tails are not read: Texture2D is 38,661,525 B of bodies with a
345,589 B tag prefix, AnimSequence 16,180,733 B with 965,201 B, SoundNodeWave
7,382,355 B with 77,651 B.

Host load and parse times, nine packages, warm file cache (median of three):
`load` 16.9 ms whole against 6.0 ms stream; `link` 33.9 ms against 40.3 ms;
`instantiate` 65.2 ms against 85.3 ms. Stream trades about 26 ms of extra small
reads on the host for 80.7 MB fewer bytes. Console estimate at the M0 read rate
of 3.06 MB/s: 104,508,066 B is 34 s, 23,851,716 B is 7.8 s, so about 26 s less
before the first object exists. That is an estimate from bytes read, not a
console measurement; per-read overhead on `ux0` is unknown.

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

Result (2026-11-14, run `20261114T045245`, streamed loader): the log matches the
host `amr_world` scenario on every count (see the table in `REPORT-H.md`):
86,983 objects linked, 30,160 instantiated, 295,555 tagged values, 4,360 config
keys, 90 level actors, 5,497 BeginPlay steps, 93 actors live, 112 steps per
tick, 0 script error groups, game time 30.000 s. Three runs gave the same
counts; only emulator timings moved. The previous whole-image run
(`20261114T034539`, `REPORT-G.md`) produced the same counts.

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
- `package reads`: loader mode, total file bytes, bytes read (summary+tables
  and bodies separately), then bodies resident against the export data size and
  exports opened against the export count.
- `config load` (files, sections, keys) and `config` (classes, values applied
  or inherited, import failures); a missing file skips the phase with a line.
- `release package bodies`: heap used before and after the bodies are freed and
  the package files closed.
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
  128 MiB. The streamed loader reads 23,851,716 B of the 104,508,066 B on disk
  and keeps 15,443,970 B of bodies, so the load phase no longer needs the whole
  set resident. The bodies are released after instantiation
  (`Package::release_bytes`), and only the live graph stays in the heap.
- Measured in Vita3K (run `20261114T045245`, 900 ticks): heap used 19,944 B at
  start, 10,145,360 B after load, 43,176,184 B after link, 67,536,136 B after
  instantiate, 68,101,040 B after config (peak, 68.1 MB), 49,930,336 B after
  the release, 51,029,472 B at the end. The whole-image run of `REPORT-G.md`
  peaked at 153,784,744 B, so the peak drops by 85.7 MB. The 256 MiB
  reservation now leaves about 188 MB of headroom. Not a Vita measurement.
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
