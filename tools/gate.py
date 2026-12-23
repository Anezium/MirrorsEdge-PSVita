#!/usr/bin/env python3
"""One command for every gate of a game. The game file holds the names; this tool holds none.

    gate.py list   --game games/G.json [--src TREE] [--out expected.tsv]
    gate.py commit --game games/G.json --config CONFIG.json [--work DIR] [--src TREE]
    gate.py play   --game games/G.json --build DIR --data DIR --stage DIR --cook KEY --out RUN [--src TREE]
    gate.py night  --game games/G.json --run RUN --pc DIR --cook KEY [--src TREE] [--commit SHA] [--recordings DIR...]

`list` writes what a build must prove, before anything runs. `commit` compares the outputs of a built
work folder with that list. `play` makes the runs of a night and stamps them, `night` judges them. Exit code 0 is green, 1 is red with the reason codes, 2 is an input error.
Grey means not run, unknown or unproved: it is printed, and it is never green.
"""
import argparse
import json
import subprocess
import sys
from pathlib import Path

from gates import commit, plan, scenes

ROOT = Path(__file__).resolve().parents[1]


def load(path):
    return json.loads(Path(path).read_text(encoding="utf-8"))


def head(src):
    done = subprocess.run(["git", "-C", str(src), "rev-parse", "HEAD"], capture_output=True, text=True)
    return done.stdout.strip() or "unknown"


def do_list(a):
    rows = plan.make(a.src, load(a.game))
    plan.write(a.out, rows, head(a.src))
    print(f"{len(rows)} items planned in {a.out}")
    return 0


def do_commit(a):
    config = load(a.config)
    work = a.work or Path(config["work"]).expanduser()
    verdict = commit.check(load(a.game), work, a.src or work / "src", config)
    verdict.show()
    other = ROOT / "tools/gate_work.py"
    if other.is_file():
        code = subprocess.run([sys.executable, str(other), "commit", "--game", str(a.game), "--work", str(work)]).returncode
        return max(verdict.code, code)
    return verdict.code


def do_play(a):
    for name, code in scenes.run(load(a.game), a.src, a.build, a.data, a.stage, a.cook, a.out, a.jobs):
        print(f"{name}: player exit {code}")
    return 0


def do_night(a):
    verdict = scenes.check(load(a.game), a.run_dir, a.pc, a.commit or head(a.src), a.cook, a.src, a.recordings)
    verdict.show()
    return verdict.code


def main(argv=None):
    ap = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    mode = ap.add_subparsers(dest="mode", required=True)
    p = mode.add_parser("list")
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--out", type=Path, default=Path("expected.tsv"))
    p.set_defaults(run=do_list)
    p = mode.add_parser("commit")
    p.add_argument("--config", type=Path, required=True)
    p.add_argument("--work", type=Path)
    p.add_argument("--src", type=Path)
    p.set_defaults(run=do_commit)
    p = mode.add_parser("play")
    p.add_argument("--src", type=Path, default=ROOT)
    for name in ("--build", "--data", "--stage", "--out"):
        p.add_argument(name, type=Path, required=True)
    p.add_argument("--cook", required=True, help="the key of the cook in --stage")
    p.add_argument("--jobs", type=int, default=2)
    p.set_defaults(run=do_play)
    p = mode.add_parser("night")
    p.add_argument("--src", type=Path, default=ROOT)
    p.add_argument("--run", dest="run_dir", type=Path, required=True)
    p.add_argument("--pc", type=Path, required=True, help="tables of the PC game, MAP.CHECKPOINT.census.tsv")
    p.add_argument("--cook", required=True)
    p.add_argument("--commit", help="the candidate; the head of --src when absent")
    p.add_argument("--recordings", type=Path, nargs="*", default=[], help="folders of PC recordings to check for a manifest")
    p.set_defaults(run=do_night)
    for p in mode.choices.values():
        p.add_argument("--game", type=Path, required=True)
    a = ap.parse_args(argv)
    try:
        return a.run(a)
    except (OSError, ValueError, KeyError) as e:
        print("gate:", repr(e), file=sys.stderr)
        return 2


if __name__ == "__main__":
    sys.exit(main())
