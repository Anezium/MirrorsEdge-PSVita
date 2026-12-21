# PC oracle

Records what the retail PC game (GOG build 41238) does on every engine tick for
a fixed input tape, and writes the same CSV from our engine so the two can be
compared. A `pc_*.csv` trace is read out of the running `MirrorsEdge.exe`; a
`ours_*.csv` trace comes from our engine. Never relabel one as the other.

Game files, traces and saves stay outside the repository.

## Data directory

`--data` points at a directory you prepare once:

| Path | Content |
| --- | --- |
| `game/` | A copy of the installed game. `Binaries/MirrorsEdge.exe` must have SHA-256 `58de3df2...60a3dd`; every hook address belongs to that build. `Engine/Shaders/*.usf` must be present, even without rendering, or the boot hangs. |
| `docs-template/EA Games/` | A copy of `Documents\EA Games`. Each run gets a fresh copy in `docs-run/`; the real folder is never opened. |
| `bin/` | Output of `build.bat <data>\bin` (MSVC 2019, x86). |

## Record the PC game

    python launch.py --data <data> --tape tapes/sp00_stairs.tape --out <traces>/pc.csv
    python launch.py --data <data> --tape tapes/sp00_stairs.tape --out <traces>/pc_d3d.csv --mode d3d

Always use `launch.py`. It starts the game suspended and resumes it only when
every guard is in place:

- the default null-RHI run lives on a private desktop that is never shown;
- `--mode d3d` renders. D3D9 has no device on a hidden desktop, so the 640x360
  window sits on the current desktop, outside every monitor;
- windowed mode is forced in `CreateDevice` and `Reset`, and the display mode
  calls are blocked;
- the process is killed on timeout, on a display mode change, or when one of
  its windows touches a monitor;
- focus, cursor, hotkeys, registry writes and sockets are stubbed.

The retail game throws its command line away. The recorder puts ours back where
`appInit` reads it; without that, no switch has any effect.

## How a run is made repeatable

- **Time step:** `-BENCHMARK` makes the game use a constant 1/30 s.
- **Pose:** native `AActor::SetLocation`, plus direct writes of rotation,
  velocity and acceleration. A segment settles 45 ticks, then returns to the
  resting position with zero velocity.
- **Input:** the stick axes are written into `PlayerInput` just before the
  controller receives `PlayerTick`. `sp00_stairs_pad.tape` ends with a segment
  driven through `XInputGetState` instead.
- **Random seed:** `srand` always gets 1.
- **Sample:** taken when `UTdGameEngine::Tick` returns.

The tape format is described at the top of `tapes/sp00_stairs.tape`. Keep a pad
segment last: the pawn stopped ticking shortly after one, for a reason that was
not established.

## Record our engine

Build the `pc_oracle_host_trace` target, set `ME_SP00_DATA` and `ME_SP00_ALC` as
for the collision tests, then replay the same tape:

    pc_oracle_host_trace tapes/sp00_rest_starts.tape ours.csv
    pc_oracle_host_trace tapes/sp00_rest_starts.tape ours.csv --write-pose

`place` runs the native `SetLocation`, as the recorder does. `--write-pose`
writes `Location` directly, as the unit test harness does.

A teleport is not a neutral start: on PC it clears `Base` and sets `Floor` to
(0,0,1). `sp00_rest_starts.tape` walks straight out of the settle, so use it to
judge movement from rest.

## Compare

    python diff.py pc.csv ours.csv --a-label walk_r --b-label walk_r

Prints the first diverging tick and field, then the largest delta per field.
Default tolerance 0.01; `--exact` compares the printed values. Exit code 1 means
the traces diverge.
