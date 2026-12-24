# PC function bench

Runs one function of `MirrorsEdge.exe` alone, in an x86 emulator, on an object memory that we fill, and gives the same
inputs to our function. Compares every value that the PC function writes, and its return value, bit for bit.

The recordings of the PC game cover what was played. This covers one function, on inputs that nobody plays.
The executable is read, never launched and never changed. This folder holds addresses, field names and constants only.

| File | Holds |
|---|---|
| `pcfn.py` | the executable in memory, the strict access checks, the branches, the answers to calls |
| `bench.py` | the inputs, the comparison, the table |
| `cases.py` | one entry per function |
| `host.cpp`, `host_*.cpp` | our side; `host_*.cpp` includes a source file of the runtime to reach its local functions |
| `selftest.py` | the proof that the bench can go red |
| `survey.py` | reads a list of functions and says which ones call nothing |

## Use

    python -m venv VENV && VENV/Scripts/python -m pip install unicorn capstone numpy
    gcc -O2 -shared -o WORK/estimate.dll estimate.c          # on the reference processor, 64 bits
    ninja -C build -j4 pc_function_host                      # on Linux or WSL
    PC_BENCH_WORK=WORK PC_BENCH_HOST="wsl -d DISTRO -- /path/pc_function_host" VENV/Scripts/python selftest.py
    VENV/Scripts/python bench.py [case ...] --tsv OUT.tsv    # exit code 1 when a case differs or cannot run
    VENV/Scripts/python bench.py trace_for_blocking --expect red

`PC_BENCH_DATA` names the packages of the game for the host program. The field offsets come from UE3-RE.
`PC_BENCH_EXE` and `PC_BENCH_CLASSES` name the program and the class list when they are not at their usual place.

On a Mac the host program builds with the same target. The estimate library is needed only by a function that uses
`rcpss` or `rsqrtss`, and those cases must run on the reference processor. `cases_anim.py` has the animation nodes.

## What stops a run

The case fails, with the address or the field, when the PC function enters code that is neither allowed (`code`) nor
answered (`stubs`), reads a field, an argument or a global variable that the case did not give, or writes one that the
case does not compare. The flags that share a word with a named flag get random values, and must not change.

## The arithmetic

x87 at 53 bits, to nearest, as the recorder read it in the game (`_controlfp` 0x0009001f). `rcpss` and `rsqrtss` are asked
of the real processor, the Ryzen 7 5800X of the recordings.

## What it does not prove

- Our side is not watched: a field that ours reads and the case does not name keeps its default, in silence.
- `fsin`, `fcos` and the other x87 library instructions are computed by the emulator. The report names them.
- A choice made without a branch (`setcc`, `cmov`, `sbb`) is not in the count of branches.
- A stub is our idea of the other function. The function behind it needs its own case.
- Green means the same on these inputs, not that our game calls the function at the right time.
