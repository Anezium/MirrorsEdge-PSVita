"""Run the release route through the same MPK1 paths the game opens."""
import json
import os
from pathlib import Path
import subprocess
import sys
import tempfile

import mepak

SRC = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(SRC / "tools"))
import chapter_play  # noqa: E402
import flight_check  # noqa: E402


def flight(player, root, report):
    stage, route = root / "sp01b", root / "flight.route"
    table = report / "flight.tsv"
    if not (root / "base.mepak").is_file():
        raise ValueError("the Flight gate needs the packed base")
    env = {k: v for k, v in os.environ.items() if not k.startswith(("ME_", "AMR_"))}
    env.update(AMR_STREAM_UNITS="8192", ME_GC="indexed", ME_STREAM_WATCH=str(SRC / "tools/routes/flight.watch"),
               ME_SP01_DATA=str(root), ME_LEVEL_PACK=str(stage / "levels.vlp"), ME_FLIGHT_STAGE=str(stage),
               ME_FLIGHT_AUDIO_BANKS=str(stage / "audio"), ME_CAST_CHARACTERS=str(stage / "characters"),
               ME_MATERIAL_FLIGHT=str(stage))
    subprocess.run([player, root, stage, route, table], env=env, check=True)
    rows = flight_check.load(table)
    errors = flight_check.check(rows, flight_check.expected(route.read_text(encoding="utf-8").splitlines()))
    if not rows or rows[-1]["checkpoint"] != "Plaza":
        errors.append("Flight did not reach Plaza")
    return errors


def story(player, work, stage, info, report):
    # The player parses --chapters before mounting the archive. Supply the
    # identical table from the verified cook, outside the game's search path.
    table = Path(os.environ["OUT"]) / stage.name / "chapter.tsv"
    if not table.is_file():
        raise ValueError(f"missing chapter table for {stage.name}")
    env, line = chapter_play.command(info, SRC, player, work / "stage/data", stage, report, table=table)
    # As in chapter_play.py a planned death may return 1. The end checkpoint,
    # fault counters and display report decide whether the route completed.
    with (report / "play.out").open("wb") as out, (report / "play.log").open("wb") as log:
        code = subprocess.run(line, env=env, stdout=out, stderr=log).returncode
    print(f"{stage.name} player exited {code}")
    if code not in (0, 1):
        return [f"player exited {code}"]
    return chapter_play.faults(report, info["play"]["end"])


def main():
    work = Path(os.environ["WORK"])
    root, player = work / "mepak", work / "host/me_auto_player"
    game = json.loads((SRC / os.environ["ME_PACK_GAME"]).read_text(encoding="utf-8"))
    chapters = sorted(p.stem for p in root.glob("*.mepak") if mepak.STORY.fullmatch(p.stem))
    if not chapters or (root / "loose_files.flag").exists():
        raise ValueError("no playable packed chapter")
    for chapter in chapters:
        print(f"playing {root / chapter}.mepak", flush=True)
        with tempfile.TemporaryDirectory(dir=work, prefix="packed-route-") as tmp:
            if chapter == "sp01b":
                errors = flight(player, root, Path(tmp))
            else:
                errors = story(player, work, root / chapter, game["packs"][chapter], Path(tmp))
            if errors:
                sys.exit("; ".join(errors))
        print(f"verified route through {chapter}.mepak")


if __name__ == "__main__":
    main()
