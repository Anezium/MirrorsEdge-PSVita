"""The ways of a player through the real menus, one test for each: title, new game, pause, options, quit, death, ends.

It needs the player's files, so it is skipped without them:
  ME_MENUS_PROGRAM   the built me_menus_play
  ME_MENUS_PACKAGES  a folder with the expanded menu packages, also the data root of the title
  ME_MENUS_FRONT     a folder with TdMainMenu.upk
  ME_MENUS_STAGE     the data of the prologue with its collision `sp01_z0`, and the training in `sp00` with `collision`
  ME_GAME            the folder of the game
"""
import concurrent.futures
import os
import subprocess
import tempfile
import unittest

PROGRAM, PACKAGES, FRONT, STAGE = (os.environ.get("ME_MENUS_" + n) for n in ("PROGRAM", "PACKAGES", "FRONT", "STAGE"))
STORY = "?AllowCPSaving=TRUE?AllowLevelAchievements=TRUE"
END = "op:SeqAct_TdTutorialCompleted"
WALKS = {  # the place, a save, and what the player does: buttons and numbers of frames
    "new game": ("title", "", "150 cross 90 cross 60 cross 60"),
    "continue": ("title", "SP01a:News_Chopper", "150 cross 90 cross 60"),
    "pause": ("story", "", "60 start 30 circle 30 start 30"),
    "options": ("story", "", "60 start 30 down 20 cross 60 cross 60 down 20 circle 40 circle 40 circle 60 30 start 40"),
    "quit": ("story", "", "60 start 30 up 20 cross 40 cross 40 cross 40"),
    "death": ("story", "", "60 event:pawn:Suicide 60 120 120 120 start 30 circle 30"),
    "last checkpoint": ("story", "", "60 event:game:RestartFromLastCheckpoint 60 120 120 start 30"),
    "end of chapter": ("story", "", "60 op:SeqAct_TdLevelCompleted 120 60"),
    "stay in training": ("training", "", f"60 {END} 90 circle 60 60 start 30 circle 30"),
    "leave training": ("training", "", f"60 {END} 90 cross 60 60"),
}
runs = {}


def walk(name):
    place, save, steps = WALKS[name]
    with tempfile.TemporaryDirectory() as folder:
        given = {"title": [PACKAGES, folder, f"{PACKAGES}:{FRONT}"],
                 "story": [STAGE, folder, f"{STAGE}/sp01_z0", PACKAGES, STORY],
                 "training": [f"{STAGE}/sp00", folder, f"{STAGE}/sp00/collision", PACKAGES, "?Game=TdGame.TdSPTutorialGame"]}[place]
        run = subprocess.run([PROGRAM, place, *given, *steps.split()], text=True, encoding="utf-8", errors="replace",
                             capture_output=True, env={**os.environ, "ME_SAVE": save} if save else dict(os.environ), timeout=300)
    rows = [line.split("\t") for line in run.stdout.splitlines()
            if "\t" in line and not line.startswith(("log", "startup"))]
    first = next((i for i, r in enumerate(rows) if r[0] == "start"), len(rows))
    return run, rows[first:]


def setUpModule():
    if not all((PROGRAM, PACKAGES, FRONT, STAGE)):
        raise unittest.SkipTest("the player's files are not given")
    with concurrent.futures.ThreadPoolExecutor(3) as pool:
        runs.update(zip(WALKS, pool.map(walk, WALKS)))


class Menus(unittest.TestCase):
    def rows(self, name):
        run, rows = runs[name]
        self.assertEqual(run.returncode, 0, run.stderr[-2000:])
        return rows

    def order(self, name):
        last = self.rows(name)[-1]
        self.assertEqual(last[0], "order", last)
        return last[1:]

    def scenes(self, name):
        return [(r[1], r[2], r[3]) for r in self.rows(name) if len(r) > 3 and r[0] not in ("op", "order")]

    def test_new_game_starts_the_training(self):
        self.assertIn(("tdstart>TdMainMenu", "NewGameButton", "runs"), self.scenes("new game"))
        go, chapter, _, options = self.order("new game")
        self.assertEqual((go, chapter), ("play", "SP00"))
        self.assertIn("Game=TdGame.TdSPTutorialGame", options)

    def test_continue_starts_at_the_saved_checkpoint(self):
        self.assertIn(("tdstart>TdMainMenu", "LoadGameButton", "runs"), self.scenes("continue"))
        self.assertEqual(self.order("continue")[:3], ["play", "SP01a", "News_Chopper"])

    def test_pause_stops_the_game_and_resume_gives_it_back(self):
        seen = self.scenes("pause")
        self.assertEqual(seen[3], ("TdSPPause", "ResumeGameButton", "paused"))
        self.assertEqual(seen[5], ("", "-", "runs"))
        self.assertEqual(seen[-1], ("TdSPPause", "ResumeGameButton", "paused"))

    def test_options_open_over_the_pause_and_go_back(self):
        seen = self.scenes("options")
        self.assertTrue(any(">" in scene for scene, _, _ in seen), seen)
        self.assertIn(("", "-", "runs"), seen[4:])
        self.assertEqual(seen[-1][::2], ("TdSPPause", "paused"))

    def test_quit_asks_and_goes_to_the_main_menu(self):
        self.assertTrue(any("TdMessageBox" in scene for scene, _, _ in self.scenes("quit")))
        self.assertEqual(self.order("quit")[0], "main menu")

    def test_death_brings_the_player_back(self):
        health = [r[4].split()[-1] for r in self.rows("death") if len(r) > 4 and "health" in r[4]]
        self.assertIn("0", health)
        self.assertEqual(health[-1], "100")
        self.assertEqual(self.scenes("death")[-1], ("", "-", "runs"))

    def test_the_pause_opens_after_the_last_checkpoint(self):
        self.assertEqual(self.scenes("last checkpoint")[-1][::2], ("TdSPPause", "paused"))

    def test_the_end_of_a_chapter_starts_the_next(self):
        self.assertEqual(self.order("end of chapter")[:3], ["play", "SP01b", "Start"])

    def test_the_player_may_stay_in_the_training(self):
        seen = self.scenes("stay in training")
        self.assertIn("TdMessageBox", [scene for scene, _, _ in seen])
        self.assertIn("TdTutorialPause", [scene for scene, _, _ in seen])
        self.assertEqual(seen[-1], ("", "-", "runs"))

    def test_the_end_of_the_training_goes_to_the_main_menu(self):
        self.assertIn("TdMessageBox", [scene for scene, _, _ in self.scenes("leave training")])
        self.assertEqual(self.order("leave training")[0], "main menu")


if __name__ == "__main__":
    unittest.main()
