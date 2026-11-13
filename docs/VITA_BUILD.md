# PS Vita build (M0 probe)

Status: build only. Nothing here was run on a console, deployed or installed by
this repository; the VPK was produced on the host and not launched.

## Prerequisites

VitaSDK at `/Users/anezium/vitasdk` (GCC 15.2), CMake 3.16+, Ninja.

    export VITASDK=/Users/anezium/vitasdk
    export PATH=$VITASDK/bin:$PATH

## Build

    cmake -S . -B build/vita -G Ninja -DAMR_VITA=ON -DCMAKE_BUILD_TYPE=Release
    cmake --build build/vita

Output: `build/vita/amr_vita.vpk` (about 168 KiB, 171,525 bytes as built);
`build/vita/eboot.bin` and `build/vita/amr_vita.velf` are intermediates.
The Vita target builds `amr_core_vita` from `src/core/package.cpp`,
`linker.cpp` and `script.cpp` only. `amr_core` is `EXCLUDE_FROM_ALL` there
because other core files are still being written and `src/core/vm.cpp` does not
compile with `arm-vita-eabi-g++`; nothing in the Vita branch links it.

## Stage the data

    tools/stage_vita_data.sh [destination]

Default destination: `.../amr-data/vita-stage/data/amr`. The script copies
every `*.upk` from `amr-data/packages` into `packages/` and writes
`packages.txt` with the seven M0 names (Core, Engine, GameFramework, IpDrv,
GFxUI, Kynapse, AliceGame). It only creates directories and copies files; it
never deletes anything and writes only under the destination.

## Install (manual)

1. Copy the staging `amr` folder to `ux0:data/amr`, so
   `ux0:data/amr/packages/*.upk` and `ux0:data/amr/packages.txt` exist.
2. Install `build/vita/amr_vita.vpk` (title id `AMRV00001`).
3. Launch it. The app writes `ux0:data/amr/amr.log`; press START to exit.

## Log contents

The log is created with `sceIoMkdir` and stdio, and flushed after every line.
It has the build date/time, requested heap and stack sizes, kernel free memory
(`sceKernelGetFreeMemorySize`: user, cdram, phycont) before loading and after
linking (the heap memblock is already reserved when "before" is sampled), per package file size and load time (`sceKernelGetProcessTimeWide`)
plus the summary counts, then the link time in milliseconds, the `LinkStats`
lines from `amr_inspect` (exports, imports, fields, bytecode, native indices),
and the first 20 linker errors. Load failures and out-of-memory exceptions are
logged and the remaining packages continue; if none load, linking is skipped.

## Memory choices

- `_newlib_heap_size_user = 256 MiB` (`src/vita/main.cpp`). The SDK default is
  128 MiB; AliceGame.upk alone is 77,112,250 bytes and all seven packages stay
  resident while linking. Newlib allocates one fixed memblock before `main` and
  never grows it; 256 MiB matches published Vita ports. If that memblock cannot
  be allocated, every later `malloc` fails (`sbrk` returns `ENOMEM`); not
  checked on hardware.
- `sceUserMainThreadStackSize = 1 MiB`, above the SDK default, because linking
  recurses through struct layouts.
- `ATTRIBUTE2=12` in the generated `param.sfo` (read back from the VPK), the
  community convention for the extended-memory budget (365 MiB instead of the
  normal 256 MiB). The SDK headers do not document this field; its meaning and
  the real budget are unverified.
- Sizing estimate: host `amr_inspect` on the same packages peaked at
  138,428,416 bytes resident (macOS `/usr/bin/time -l`). Not a Vita
  measurement; the 32-bit layout should use less, unverified.

## Not tested

The heap reservation, extended-memory attribute, `ux0:data` I/O, timings, log
flushing, START polling, `sceKernelExitProcess`, VPK install and launch were
not exercised on a console. No rendering or script execution is implemented.

## Functional check in Vita3K

`tools/vita3k_run.py build/vita/amr_vita.vpk` installs the VPK into an isolated Vita3K copy
(`../amr-vita3k`: `app/Vita3K.app` 0.2.1 with its `portable/` firmware storage, restored from the
P.T. archive), hard-links the packages into its `ux0:data/amr`, creates `ux0:data/amr/autoexit`
so the probe exits after logging, and copies the log to `../amr-data/vita3k-runs/<time>/`.
The whole cycle takes about 14 s. Vita3K writes a guest file to the host only when the guest
closes it, which is why the probe needs the autoexit file there. Timings and memory figures from
Vita3K do not measure a PS Vita: use it to check boot, file paths and logic, then confirm on the
console.

First run (2026-11-13): same results as the console (7 packages, 56,018 fields, 10,866 exact
bytecode bodies, 0 errors).
