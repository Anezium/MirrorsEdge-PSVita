# tools/console — one console driver, one log parser, one session file

The AW slots between att9 and att14 each copied the previous session's
`driver.py` and edited it. Twice the copy rejected a valid run (`; normal word
on N of M row-frames` on the NPC skin line at att9, `submit_to_vertex_done` in
the GPU window lines at att11) and the coordinator had to patch it mid-slot.
This directory replaces the copies: the driver is shared, and a new slot is a
new JSON file.

| File | What it is |
| --- | --- |
| `driver.py` | bind / prepare / install / run / capture / restore / summary / record / plan / make-session |
| `session.py` | loads and validates a session file; computes the plan, the remote paths, the `run.cfg` text and the bindings |
| `logparse.py` | one tolerant parser for `ux0:data/amr/amr.log` |
| `sessions/att14.json` | att14's six-arm session (plus the attended session) as data |

Host-side only: nothing here opens a session unless a command is run against a
session whose `device` block names a console.

## Session file

```json
{
  "session": "att14",
  "base": "/Users/anezium/vita-j0/madness-spike",
  "out": "amr-data/console-att14-17a25d2",
  "device": {"host": "...", "ftp_port": 1337, "launch_port": 1338,
             "data_root": "ux0:/data/amr", "app_root": "ux0:/app/AMRV00001",
             "log": "ux0:/data/amr/amr.log", "config": "ux0:/data/amr/run.cfg",
             "marker": "ux0:/data/amr/autoexit"},
  "candidate": {"revision": "<sha>", "archive": "build"},
  "pack": {"root": "pack", "manifest": "manifest.json", "revision": "<sha>",
           "pack_id": "<sha>", "verified": 1091, "scene": {...}, "shaders": {...},
           "pack_id_file": {...}, "collision": {...}, "atlas": {...},
           "probes": {...}},
  "trees": [{"name": "london", "root": "london", "manifest": "london-manifest.json",
             "destination": "ux0:/data/amr/alice-london", "set_id": "<sha>",
             "files": 13, "bytes": 1159170}],
  "defaults": {"cfg": "mode game\nautopilot paced\n..."},
  "stills": [{"name": "s1", "witness": "route chapter1_progress stop 4/16 corner",
              "frame": 89}],
  "bit": {"ref_arm": "normal", "rows": 900, "host_ref": "build/bit-run.log"},
  "time_guard": 240,
  "expect": {"still_tolerance": 150, "scene_textures": 57, "submitted_draws": 78,
             "npc_rows": 8, "read_window": 16384},
  "arms": [{"name": "normal", "kind": "paced", "ticks": 900, "bitdump": 1,
            "autopilot": "paced", "route": "chapter1_progress", "dt": "1/30",
            "grade_mode": "post", "scale": 0.85, "audit": ["normal", 1, 0],
            "stills": true, "keys": [], "end_marker": ["game result"],
            "expect": {"expected_shader_sizes": {"tex_lit_f_post": 872}}}]
}
```

A paced arm's `run.cfg` is `defaults.cfg` plus exactly its own `keys`; the
attended arm has no autopilot and no route and carries `pad_record 1`.

## Commands

```
python3 tools/console/driver.py <session.json> bind
python3 tools/console/driver.py <session.json> prepare [--dry-run]
python3 tools/console/driver.py <session.json> install <arm>
python3 tools/console/driver.py <session.json> run <arm>
python3 tools/console/driver.py <session.json> record <arm> [log]
python3 tools/console/driver.py <session.json> capture <label>
python3 tools/console/driver.py <session.json> restore
python3 tools/console/driver.py <session.json> summary
python3 tools/console/driver.py <session.json> plan [--dry-run]

python3 tools/console/driver.py make-session --out amr-data/console-attNN-<rev> \
    --session-name attNN --archive <candidate worktree>/build \
    [--stage-pack --stage-tool tools/amr_stage_pack.py] \
    [--tree london=london:london-manifest.json] [--template old-session.json]
```

`bind` checks every pin (pack id, scene, shaders, cache, trees, candidate) and
writes the arm configs; `prepare` uploads and reads back the pack and trees;
`plan` prints the same list without touching the device, and `plan --dry-run`
walks prepare against the injected session factory with transfers recorded.

## What the driver keeps from att14

- the `slot.json` guard on every device action, and the time guard that refuses
  (does not fail) a launch with less than `time_guard` seconds left;
- a read-back of every upload, one backup per replaced file, and a restore that
  puts the backup back and reads it back;
- autoexit handling: paced arms keep the marker, the attended session acquires
  and removes it, restore puts the original back;
- the after-exit image for every arm that reached its end marker, taken before a
  failed arm raises;
- a recorded non-safety failure does not strand the next arm; an abnormal exit
  does;
- `record` re-applies the live checks to a log already on the host, no session;
- GET-only fetches for logs and pad transcripts.

## Log parser

`logparse.parse_log(text)` returns the records by family, the structured views
(`summary`, `windows`, `gpu`, `npc`, `audio`, `shaders`, `scale`, `audit`,
`result`, ...), the lines no rule matched in `unknown`, and the known lines that
carried a suffix in `extras`. A known line may grow a suffix; an unknown line is
recorded in the row and never fails a run.

## Tests

```
python3 -m unittest discover -s tests/console -v
AMR_DATA=<checkout>/amr-data python3 -m unittest tests.console.test_logparse -v
```

The tests use a fake FTP/1338 device (`tests/console/support.py`) and log
excerpts in `tests/console/fixtures/`; no console, no capture device, no game
data.
