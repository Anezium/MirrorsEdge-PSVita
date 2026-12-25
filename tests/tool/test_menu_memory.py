"""The menu-memory gate on made plays: green, red for too much memory, and red for each number that is missing."""
import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools" / "menu_memory"))
import menu_table  # noqa: E402

REFERENCE = "# a comment\npart\tconsole_bytes\thost_bytes\nStart\t200000000\t210000000\nAvenue\t260000000\t280000000\nPlaza\t200000000\t210000000\n"


class MenuMemory(unittest.TestCase):
    def play(self, avenue=280_000_000, page=1_000_000, static=0, exit="0", end="Plaza\tpass", live=None, pause=None, reference=REFERENCE):
        """(exit code, text, table) of the gate on a play that holds `avenue` bytes for one tick in the Avenue, far from every stop."""
        with tempfile.TemporaryDirectory() as d:
            run = Path(d)
            (run / "on.exit").write_text(exit)
            (run / "on.err").write_text("the last message\n")
            (run / "on.tsv").write_text(f"frame\tcheckpoint\tresult\n0\tStart\trunning\n100\tAvenue\trunning\n300\t{end}\n")
            (run / "on.tsv.live.tsv").write_text(live if live is not None else
                "last_frame\tcheckpoint\tsamples\tleast_bytes\tmost_bytes\n"
                f"99\tStart\t100\t1\t210000000\n150\tAvenue\t50\t1\t{avenue}\n160\tPlaza\t10\t1\t200000000\n290\tAvenue\t130\t1\t270000000\n300\tPlaza\t10\t1\t200000000\n")
            (run / "on.out").write_text(pause if pause is not None else
                "noise\npause\t50\tplay\t209000000\npause\t50\tTdSPPause\t209500000\npause\t50\tno scene\t209000000\n"
                f"pause\t200\tplay\t270000000\npause\t200\tTdPause\t{270000000 + page}\npause\t200\tno scene\t270000000\n")
            (run / "reference.tsv").write_text(reference)
            text = io.StringIO()
            with contextlib.redirect_stdout(text):
                code = menu_table.main(run, "50,200", run / "table.tsv", "272", str(static), run / "reference.tsv")
            return code, text.getvalue(), (run / "table.tsv").read_text() if (run / "table.tsv").is_file() else ""

    def test_the_peak_of_all_ticks_and_the_dearest_page_count(self):
        code, text, table = self.play()
        self.assertEqual(code, 0, text)
        row = next(line.split("\t") for line in table.splitlines() if line.startswith("Avenue"))
        # 272 MiB - 260,000,000 - 0.844 x (280,000,000 + 1,000,000 - 280,000,000)
        self.assertEqual(row[1:4] + row[-1:], ["180", "280000000", "1000000", str(272 * 1048576 - 260_000_000 - 844_000)])
        self.assertIn("GREEN: lowest 24.37 MB free, Avenue", text)

    def test_red_when_one_tick_between_the_stops_holds_too_much(self):
        self.assertIn("RED: lowest 7.49 MB free, Avenue", self.play(avenue=300_000_000)[1])
        self.assertEqual(self.play(avenue=300_000_000)[0], 1)

    def test_red_when_the_pages_or_the_program_are_too_big(self):
        self.assertEqual(self.play(page=21_000_000)[0], 1)
        self.assertEqual(self.play(static=17_000_000)[0], 1)

    def test_a_part_without_a_pause_gets_the_dearest_pages(self):
        code, text, _ = self.play()
        self.assertIn("no pause opened here", next(line for line in text.splitlines() if line.startswith("Plaza")))

    def test_a_refused_pause_is_named(self):
        text = self.play(pause="pause\t50\tplay\t1\npause\t50\tA\t2\npause\t50\tno scene\t1\npause\t200\tplay\t1\npause\t200\tA\t1\npause\t200\trefused\t0\n")[1]
        self.assertIn("refused at the ticks [200]", text)

    def test_red_without_a_figure(self):
        head = "last_frame\tcheckpoint\tsamples\tleast_bytes\tmost_bytes\n"
        for name, change, why in (
            ("ended early", dict(end="Avenue\tpass"), "not with pass at Plaza"),
            ("failed", dict(exit="1"), "the last message"),
            ("an old program", dict(live=head), "older than this gate"),
            ("a part is missing", dict(live=head + "99\tStart\t100\t1\t2\n300\tPlaza\t1\t1\t2\n"), "the play has no part Avenue"),
            ("a part is unknown", dict(reference=REFERENCE.replace("Avenue", "Chase")), "the reference has no part Avenue"),
            ("a stop is missing", dict(pause="pause\t50\tplay\t1\npause\t50\tA\t2\npause\t50\tno scene\t1\n"), "no figure at tick 200"),
            ("no menus", dict(pause="pause\t50\tplay\t1\npause\t200\tplay\t1\n"), "the pause has no pages"),
            ("never opened", dict(pause="pause\t50\trefused\t0\npause\t200\trefused\t0\n"), "the pause never opened")):
            with self.subTest(name):
                code, text, table = self.play(**change)
                self.assertEqual((code, table), (1, ""))
                self.assertIn(why, text)


if __name__ == "__main__":
    unittest.main()
