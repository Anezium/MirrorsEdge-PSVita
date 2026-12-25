#!/usr/bin/env python3
"""Play a chapter to its end on the host, with its level pack and the reading speed of the console, and judge the play.

    python chapter_play.py GAME.json CHAPTER PLAYER DATA STAGE OUT [--judge | --menus DIR --stops 1000,2000]

GAME.json: "packs" / CHAPTER / "play" holds the route, the reading times of the console, the first checkpoint, the one
that the last step reaches, and the seed. DATA and STAGE (the staged folder of the chapter) are those of the package.
OUT gets the route, play.tsv and play.log. --judge: read an OUT that is there already. --menus: also write the heap of
every tick, and of the pause with each of its pages at the ticks of --stops, for tools/menu_memory/menu_table.py.

The exit code of the player proves nothing here: a death that the route does not plan gives 1. The end is proven when
the last row stands at the last checkpoint with no step left and no fault, no level was waited for, and the display
drew no frame without one of its levels.
"""
import argparse
import csv
import json
import os
import re
import subprocess
import sys
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parent))
from flight_stream_route import patient  # noqa: E402

CLEAN = ("order_errors", "scripts", "natives", "actions", "streaming", "missing_draws", "hull_sinks", "hull_held")
POOLS = "display pools: elsewhere=0 hidden=0 reloaded=0 waited=0 too_big=0 frames that lack a level=0"


def command(info, src, player, data, stage, out):
    """(environment, command line) of the play. The doors open later at the speed of the console: every step has twice its time."""
    play, table = info["play"], stage / "chapter.tsv"
    route = out / "patient.route"
    route.write_text(patient((src / play["route"]).read_text(encoding="utf-8")), encoding="utf-8", newline="\n")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ME_", "AMR_")) or k in ("ME_GC",)}
    env.update(AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1", ME_ROUTE_SEED=str(play["seed"]), ME_LEVEL_PACK=str(stage / "levels.vlp"),
               ME_STREAM_CONSOLE=str(src / play["console"]))
    chapters = ["--chapters", table, "--chapter", info["id"]] if table.is_file() else []
    return env, [player, *chapters, data, stage, route, out / "play.tsv", play["from"]]


def faults(out, end):
    table, log = out / "play.tsv", out / "play.log"
    text = log.read_text(encoding="utf-8", errors="replace") if log.is_file() else ""
    rows = []
    if table.is_file():
        with open(table, encoding="utf-8", newline="") as f:
            rows = list(csv.DictReader(f, delimiter="\t"))
    if not rows:
        return ["the play wrote no table: " + (text.strip().splitlines() or ["no log"])[-1][:200]]
    last, found = rows[-1], []
    if last.get("checkpoint") != end or last.get("line") != "0":
        found.append(f"the play stopped at {last.get('checkpoint')}, line {last.get('line')} of the route, not at {end} with every step done")
    found += [f"{name} = {last.get(name)}" for name in CLEAN if last.get(name) != "0"]
    waits = text.count("level wait begins")
    if waits:
        found.append(f"the game waited {waits} times for a level")
    pools = re.findall(r"display pools:.*", text)
    if not pools or pools[-1].strip() != POOLS:
        found.append((pools or ["no line of the display pools"])[-1])
    return found


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("game", type=Path)
    parser.add_argument("chapter")
    for name in ("player", "data", "stage", "out"):
        parser.add_argument(name, type=Path)
    parser.add_argument("--judge", action="store_true")
    parser.add_argument("--menus", type=Path)
    parser.add_argument("--stops", default="")
    a = parser.parse_args()
    info = json.loads(a.game.read_text(encoding="utf-8"))["packs"][a.chapter]
    a.out.mkdir(parents=True, exist_ok=True)
    if not a.judge:
        for name in ("play.tsv", "play.log"):
            (a.out / name).unlink(missing_ok=True)
        env, line = command(info, a.game.resolve().parents[1], a.player, a.data, a.stage, a.out)
        if a.menus:  # the last stop comes after the end: the route is played whole
            env.update(ME_GC="indexed", ME_ROUTE_HEAP="1", ME_ROUTE_PAUSE_REFUSED="1", ME_ROUTE_PAUSE=a.stops + ",999999", ME_ROUTE_MENUS=str(a.menus))
        with open(a.out / "play.log", "wb") as log:
            code = subprocess.run(line, env=env, stdout=log, stderr=subprocess.STDOUT).returncode
        print(f"the player left with {code}")
    red = faults(a.out, info["play"]["end"])
    for line in red:
        print("RED:", line)
    if not red:
        with open(a.out / "play.tsv", encoding="utf-8", newline="") as f:
            last = list(csv.DictReader(f, delimiter="\t"))[-1]
        print(f"GREEN: {a.chapter} from {info['play']['from']} to {last['checkpoint']}, {last['frame']} frames, {last.get('deaths', '?')} deaths")
    return 1 if red else 0


if __name__ == "__main__":
    sys.exit(main())
