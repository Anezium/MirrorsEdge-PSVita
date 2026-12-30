"""Regression for slightly rounded ffprobe output on macOS."""
from fractions import Fraction
from pathlib import Path
import sys
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
import me_cook_films as films


class FilmRate(unittest.TestCase):
    def test_rounding(self):
        rate = Fraction(30000, 1001)
        for actual, expected in [("30000/1001", True), ("2997003/100000", True),
                                 (str(rate + Fraction(1, 100000)), True),
                                 (str(rate - Fraction(1, 100000)), True),
                                 ("2997/100", False), ("30/1", False), ("0/0", False)]:
            picture = dict(codec_type="video", codec_name="h264", profile="Main", level=31,
                           width=960, height=544, pix_fmt="yuv420p", duration="10",
                           nb_read_packets="300", nb_frames="300", r_frame_rate=actual)
            with self.subTest(actual=actual), patch.object(films, "probe", return_value=[picture]):
                self.assertEqual(films.usable("probe", "video", 10, rate, False), expected)


if __name__ == "__main__":
    unittest.main()
