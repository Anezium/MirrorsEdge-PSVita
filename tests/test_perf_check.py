import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import perf_check


def log(fps=29.5, p99=38.0, boot=60000, heap=1000, more=""):
    return (f"characters_ms=1.0 total_boot_ms={boot}\nmemory rc=0 heap_used={heap} heap_free=1\n"
            f"scene frames 480 in 16.19 s, frame ms min 19.76 median 33.36 p99 {p99} max 111.84, {fps} fps; pad errors 0\n{more}")


MINIMI = ("SP01 cast not drawn: WP_FNMinimi.SK_FNMinimi TdSharedContent.TdWeapon_Machinegun_FNMinimi: "
          "no cooked weapon")


class PerfCheck(unittest.TestCase):
    def setUp(self):
        self.dir = tempfile.TemporaryDirectory()
        self.addCleanup(self.dir.cleanup)
        self.old, self.new = Path(self.dir.name, "old"), Path(self.dir.name, "new")
        self.old.mkdir()
        self.new.mkdir()
        (self.old / "roof.log").write_text(log())

    def run_check(self, text=None):
        if text is not None:
            (self.new / "roof.log").write_text(text)
        return perf_check.main([str(self.old), str(self.new)])

    def test_same_or_faster_is_green(self):
        self.assertEqual(self.run_check(log()), 0)
        self.assertEqual(self.run_check(log(fps=30, p99=30, boot=1000, heap=10)), 0)

    def test_each_measure_can_be_red(self):
        for change in ({"fps": 28.5}, {"p99": 43}, {"boot": 64000}, {"heap": 1100}):
            with self.subTest(change):
                self.assertEqual(self.run_check(log(**change)), 1)

    def test_skipped_actor_is_red(self):
        self.assertEqual(self.run_check(log(more="SP01 cast not drawn: Office #404 Paper\n")), 1)

    def test_known_gap_is_printed_and_is_not_red(self):
        out = io.StringIO()
        with contextlib.redirect_stdout(out):
            self.assertEqual(self.run_check(log(more=MINIMI + "\n")), 0)
        self.assertIn("KNOWN roof: " + MINIMI, out.getvalue())
        self.assertIn("1.87 MB", out.getvalue())

    def test_only_the_exact_known_line_is_accepted(self):
        for line in (MINIMI.replace("no cooked weapon", "another weapon skeleton"),
                     MINIMI.replace("FNMinimi", "FNSCARL"),
                     "SP01 cast not drawn: WP_Remington870.SK_Remington870 "
                     "TdSharedContent.TdWeapon_Shotgun_Remington870: no cooked weapon",
                     "SP01 cast not drawn: CH_TKY_Cop_Support.SK_TKY_Cop_Support_LowPoly "
                     "TdGame.TdBotPawn_Gunner: no cooked mesh",
                     MINIMI + " and more"):
            with self.subTest(line):
                self.assertEqual(self.run_check(log(more=line + "\n")), 1)
                self.assertEqual(self.run_check(log(more=MINIMI + "\n" + line + "\n")), 1)

    def test_missing_route_or_unfinished_log_is_red(self):
        self.assertEqual(self.run_check(), 1)
        self.assertEqual(self.run_check("SP01 live stick mode\n"), 1)

    def test_no_reference_is_an_error(self):
        (self.old / "roof.log").unlink()
        self.assertEqual(self.run_check(log()), 2)


if __name__ == "__main__":
    unittest.main()
