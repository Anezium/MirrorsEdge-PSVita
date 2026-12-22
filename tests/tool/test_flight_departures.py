"""Compare the two collectors through the first batch of sliced departures."""
import csv
import os
from pathlib import Path
import re
import subprocess
import sys
import tempfile
import unittest


@unittest.skipUnless(all(os.getenv(k) for k in ("ME_PLAYER_EXE", "ME_SP01_DATA", "ME_FLIGHT_STAGE")),
                     "requires the host runner, retail data and cooked stage")
class FlightDepartures(unittest.TestCase):
    def test_first_lift(self):
        with tempfile.TemporaryDirectory() as root:
            route = Path(root) / "lift.route"
            source = Path(__file__).resolve().parents[2] / "tools/routes/flight.route"
            sys.path.insert(0, str(source.parents[1]))
            from flight_stream_route import trial
            prefix, marker, _ = trial(source.read_text(encoding="utf-8")).partition("check Office_AfterCS 150\n")
            self.assertTrue(marker)
            route.write_text(prefix + marker, encoding="utf-8")

            def run(mode):
                output = Path(root) / (mode + ".tsv")
                env = dict(os.environ, ME_GC=mode, AMR_STREAM_UNITS="8192", AMR_TRACE_ARRIVALS="1")
                env["ME_STREAM_WATCH"] = str(source.with_suffix(".watch"))
                result = subprocess.run([env["ME_PLAYER_EXE"], env["ME_SP01_DATA"],
                                         env["ME_FLIGHT_STAGE"], route, output],
                                        env=env, capture_output=True, text=True, timeout=180)
                self.assertEqual(result.returncode, 0, result.stderr[-500:])
                with output.open(encoding="utf-8") as file:
                    rows = list(csv.DictReader(file, delimiter="\t"))
                for row in rows:
                    del row["memory_bytes"]
                self.assertEqual(rows[-1]["checkpoint"], "Office_AfterCS")
                clear = re.findall(r"^stream slice f(\d+) (\S+) clear ", result.stderr, re.M)
                gc = re.findall(r"^unload GC f(\d+) packages=1 removed=(\d+) ", result.stderr, re.M)
                owners = re.findall(r"^stream owner f(\d+) (\S+) departure .*longest=\S+ longest_us=\d+ read_us=\d+ ", result.stderr, re.M)
                self.assertEqual(owners, clear)
                arrivals = re.findall(r"^stream owner f(\d+) (\S+) arrival ", result.stderr, re.M)
                self.assertEqual(arrivals, re.findall(r"^stream slice f(\d+) (\S+) publication ", result.stderr, re.M))
                self.assertTrue(arrivals)
                bound = re.findall(r"^stream collision (\S+) bound$", result.stderr, re.M)
                self.assertEqual(bound, [name for _, name in arrivals])
                self.assertEqual(len(clear), 7)
                self.assertEqual([frame for frame, _ in clear], [frame for frame, _ in gc])
                return rows, clear, gc

            self.assertEqual(run("full"), run("indexed"))


if __name__ == "__main__":
    unittest.main()
