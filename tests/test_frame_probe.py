"""Multiple frame probe formats can occur in an appended file."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import frame_probe


class ProbeTest(unittest.TestCase):
    def test_display_intervals(self):
        lines = ["other 1,1,1", "render cadence 1,10,10000 2,12,43000",
                 "render cadence 3,16,110000 5,22,210000", "render cadence 1,30,310000"]
        self.assertEqual(frame_probe.cadence(lines),
                         dict(frames=2, missed=1, percent=50., lost=2, fps=20.))
        self.assertIsNone(frame_probe.cadence(lines[-1:]))

    def test_mixed_versions(self):
        def chunk(version, tail):
            record = struct.pack("<Q16I3fI2HI", 42, 33333, *range(1, 16), 1., 2., 3., 9, 8, 0, 7) + tail
            return struct.pack("<4sIIII64s44s", b"MEFP", version, len(record), 1, 0, b"E3", b"Office") + record

        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "probe.bin"
            path.write_bytes(chunk(1, b"") + chunk(2, struct.pack("<8I", *range(100, 107), 81000))
                             + chunk(3, struct.pack("<18I", *range(18))))
            first, second, third = frame_probe.read(path)
            self.assertEqual(third["rows"][0]["path"], 8)
            self.assertEqual(third["rows"][0]["lane_wait"], 17)
            self.assertNotIn("path", second["rows"][0])
            a, b = first["rows"][0], second["rows"][0]
            self.assertEqual(a["frame"], 7)
            self.assertNotIn("props", a)
            self.assertEqual(b["props"], 103)
            self.assertEqual(b["skinned_vertices"], 81000)
            self.assertEqual(frame_probe.summary([a, b])["stages"]["bindings"], .1)
            path.write_bytes(chunk(2, b""))
            with self.assertRaises(ValueError):
                frame_probe.read(path)


if __name__ == "__main__":
    unittest.main()
