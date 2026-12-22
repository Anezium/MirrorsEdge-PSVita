# Flight automatic player

The same controller reads a route at runtime on the host, Vita and GOG 41238.
It observes the live pawn and checkpoint and supplies pad samples. It never sets
a pose, issues script commands or requests a checkpoint during traversal.
A route ending at the office proves only that prefix. The checked-in route
continues to Plaza with experimental legs. A timeout is a failed attempt.

## Host

Run from the repository root in WSL. Use one configured build and a matching
Flight cook. The variables below come from the release's retail environment.

~~~sh
cmake -S . -B build/host -G Ninja -DCMAKE_BUILD_TYPE=Release
ninja -C build/host -j2 me_auto_player amr_unit_tests
build/host/amr_unit_tests route_
python3 tests/tool/test_flight_check.py
P=build/host/me_auto_player
R=tools/routes/flight.route
mkdir -p build/flight
play_flight() {
  "$P" "$ME_SP01_DATA" "$ME_FLIGHT_STAGE" "$@"
}
time play_flight "$R" build/flight/full.tsv 2>build/flight/full.log
python3 tools/flight_check.py "$R" build/flight/full.tsv
~~~

Simulation runs at 30 Hz with a 60 Hz maximum fall step and the console's
default ledge setting. The host uses the Vita session and loads scene bindings
on zone changes. It does not render. Diagnostics on stderr identify the frame,
zone, last checkpoint, route line, pawn, view yaw, move state and requested pad.
The TSV file is separate from the engine's boot output. Exit 0 means the route
completed with no local check failure, 2 means the player stopped, 1 means a
check, startup or runtime error. A crash or missing terminal row fails validation.
A local pass alone says nothing about PC parity.

For a separate diagnostic start, give a checkpoint as the last argument.
It uses the regular Continue path and never counts as a continuous run.

~~~sh
play_flight "$R" build/flight/office.tsv Office_AfterCS
python3 tools/flight_runs.py build/flight
play_flight build/flight/roofs.route build/flight/roofs.tsv
play_flight build/flight/deaths.route build/flight/deaths.tsv
play_flight "$R" build/flight/continue.tsv --continue Office_AfterCS Office
~~~

The roofs variant waits 600 simulated seconds at the first playable checkpoint.
The death variant attempts one hazard per staged zone. Some zones have no
confirmed fatal path. A surviving pawn times out. Continue destroys the first
story after reaching Office_AfterCS and starts another in the same process at
Office. The first table has the extra suffix `.before`. No save is written.

## Route grammar

One operation per line, whitespace separated. A hash starts a comment. All
time limits are in simulated seconds. The first and last operations must be
`check`. The interpreter evaluates the current point before emitting a sample.

| Operation | Meaning |
| --- | --- |
| `check NAME LIMIT` | Wait for that actual checkpoint. Establish the retry cursor. |
| `event ground LIMIT`, `event hang LIMIT`, `event interact LIMIT` | Wait for movement state 1, 3 or 39. |
| `wait SECONDS`, `use SECONDS`, `attack SECONDS` | Idle or hold the indicated button. |
| `run X Y Z R LIMIT` | Aim at the target, correcting stick and yaw every tick until within a 3D radius R in game units. |
| `jump`, `climb`, `slide`, `barge` with the same five arguments | Apply jump, repeated jump, crouch or repeated attack while steering. Place a run point at the take-off. |
| `die`, `fatal_jump` with the same five arguments | Run or jump towards a hazard. Only observed death completes the step. Waiting within the radius for the hazard does not count as a stall. The deadline still applies. |

The game performs respawns. A planned fatal leg is consumed once. Two retries
are allowed after unexpected deaths, which still count against a pass. A
checkpoint event and a target's capture radius are independent. The usual roof
line does not enter the alternate ChaseFlyby start or activate RPA_Lower.

## Retail PC

Use a private copy of the recorder data layout in
[the recorder guide](../tools/pc_oracle/README.md). Only `launch.py` starts
the game. The example uses the dedicated directory containing copies of
`game` and `docs-template`. Never use the main recorder's mutable docs-run.

~~~powershell
$qa = 'E:\PSVita\Mirrors-Edge\MirrorsEdge-Data\pc-oracle\auto-player'
.\tools\pc_oracle\build.bat "$qa\bin"
python -X utf8 tools/flight_runs.py "$qa\legs" --retail "$qa"
~~~

Use a fresh destination each time. Add `--only Office` for one leg. The script
cuts at checkpoint boundaries and attempts a failed leg at most twice. It
keeps the normal 120 s process cap, private desktop, temporary Documents and
death stop. `reference.tsv` marks unrecorded legs. Each trace has its engine
ticks in CSV, the recorder log and a CSV-adjacent `.csv.tsv` table. For a
matched comparison, run the **same generated leg** from its first checkpoint
on the host, then use `python3 tools/flight_check.py LEG HOST.tsv --pc PC.csv.tsv`.
Never combine cold legs into evidence of a continuous playthrough.

## Console handoff

The option is `-DME_AUTO_PLAYER=ON` on a `-DME_VITA=ON` build. It defaults
off. A QA build without `ux0:data/me/flight.route` follows normal startup.
The file takes precedence over direct boot flags and qa.pad. QA starts a
default profile with no profile reads or writes and keeps START + SELECT
available to stop. Use the existing deployment gates. The following WSL
commands are for the console owner in an exclusive release window. Generate the
configuration once in a new directory, then reuse it. The generator leaves the
original recipe and build directories alone, enables the option on the QA
build and puts the tracked route in the signed-off package before the manifest
is generated.

~~~sh
R=/mnt/e/PSVita/Mirrors-Edge/MirrorsEdge-Data/release
Q="$HOME/flight-qa.json"
python3 tools/deploy/flight_config.py "$R/config-n2.json" "$HOME/flight-qa" "$Q"
python3 tools/deploy/release.py "$Q" "$(git rev-parse HEAD)" &&
python3 tools/deploy/install.py "$Q" plan &&
python3 tools/deploy/install.py "$Q" install &&
python3 tools/deploy/install.py "$Q" verify
~~~

Launch MEDG00001. Look for `Flight route active` in boot.log, then
`Flight route passed` or `Flight route failed`. Read back
`ux0:data/me/flight.tsv`, `flight-Start.ppm`, `flight-Office.ppm` and the
other checkpoint captures, plus the normal frame-probe file. Screenshots are
960 by 544 RGB PPM files from the displayed buffer. Their synchronous I/O is
included in measured frame gaps. Retain the table even on failure. Reinstall
the ordinary release for normal play.

## Interpreting a row

The table records checkpoint and zone transitions, every simulated minute and
the end. Script errors count world event failures, natives count distinct
missing names, actions sum Kismet stops by reason, and streaming counts failed
loads and tags. Kismet stops include failed actions and do not detect a silent
no-op. Enemies are live TdBotPawn instances with positive health. Door and lift
counts are inferred from actor and static mesh names among moving InterpActor
and TdDoor instances. Movers include unclassified ones. Sampling can miss an
excursion completed between polls. The PC uses the reflected level actor
inventory and cannot supply port-specific errors. Unknown fields use -1.

The checker compares counts at the first observation of each checkpoint and
uses a provisional 100-unit position limit. A movement target that gets no
closer by five units for five seconds fails the progress check. Memory is
resident bytes on Linux, working set on the PC and heap usage on Vita. Use
`--max-bytes` for a platform budget. Vita adds free CDRAM, used heap and the
longest interval between successful display callbacks in microseconds per
zone. Frame rate, storage stalls and memory limits require hardware.
