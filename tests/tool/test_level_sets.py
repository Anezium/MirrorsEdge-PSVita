"""The rows of a level pack, and a chapter that plays with them."""
import json
import os
import re
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
import level_sets  # noqa: E402


class Sets(unittest.TestCase):
    def test_a_part_of_another_set_needs_no_row(self):
        lines = ["held frame=0 E0 Start +A+B", "other +A", "held frame=9 E0 Start +A+B+C", "held frame=12 E1 Next +C+D",
                 "held frame=15 E1 Next "]
        self.assertEqual(level_sets.largest(level_sets.held(lines)), [frozenset("ABC"), frozenset("CD")])


class Jacknife(unittest.TestCase):
    def play(self, folder, name, **more):
        need = ("ME_PLAYER_EXE", "ME_CAMPAIGN_DATA_ROOT", "ME_STORY_STAGE", "ME_STORY_TABLE", "ME_STORY_PACK")
        if not all(os.environ.get(key) for key in need):
            self.skipTest("needs " + ", ".join(need))
        player, data, stage, table, pack = (os.environ[key] for key in need)
        env = dict(os.environ, ME_LEVEL_PACK=pack, AMR_STREAM_UNITS="8192", ME_ROUTE_SEED="2", **more)
        log = open(Path(folder) / (name + ".log"), "w+", encoding="utf-8", errors="replace")
        self.addCleanup(log.close)
        return log, subprocess.Popen([player, "--chapters", table, "--chapter", "SP02", data, stage + "/sp02",
                                      ROOT / "tools/routes/jacknife.route", Path(folder) / (name + ".tsv"), "Canals"],
                                     env=env, stdout=log, stderr=log)

    def test_the_route_never_lacks_room_and_goes_on_without_it(self):
        """The pack as it is, one MiB less for the vertices, and four MiB less."""
        with tempfile.TemporaryDirectory() as folder:
            runs = {name: self.play(folder, name, **more) for name, more in
                    {"whole": {}, "one": {"ME_BANK_CUT": "0:1"}, "four": {"ME_BANK_CUT": "0:4"}}.items()}
            counts = {}
            for name, (log, run) in runs.items():
                run.wait(timeout=600)
                log.seek(0)
                text = log.read()
                last = (Path(folder) / (name + ".tsv")).read_text(encoding="utf-8").splitlines()[-1].split("\t")
                self.assertEqual((last[3], last[4]), ("jk_lastjump", "0"), name + text[-500:])  # every step is done
                line = re.search(r"^display pools: (.*)", text, re.M).group(1)
                counts[name] = {key: int(n) for key, n in re.findall(r"([a-z_]+)=(\d+)", line.replace("a level=", "lack="))}
        self.assertEqual(set(counts["whole"].values()), {0}, counts)
        self.assertGreater(counts["four"]["too_big"], 0, counts)
        self.assertGreater(counts["one"]["reloaded"] + counts["one"]["elsewhere"], 0, counts)
        self.assertEqual(counts["one"]["lack"], 0, counts)



class GameFiles(unittest.TestCase):
    def test_every_file_that_a_pack_names_is_in_the_tree(self):
        """games/mirrors-edge-sp03.json named rows that nobody had added: level_pack.py would have stopped there."""
        packs = 0
        for game in sorted((ROOT / "games").glob("*.json")):
            for chapter, pack in json.loads(game.read_text(encoding="utf-8")).get("packs", {}).items():
                play = pack.get("play", {})
                for name in (pack.get("row_file"), pack.get("ahead"), play.get("route"), play.get("console")):
                    self.assertTrue(name is None or (ROOT / name).is_file(), f"{game.name} {chapter}: {name}")
                packs += 1
        self.assertGreater(packs, 2)

if __name__ == "__main__":
    unittest.main()
