"""The file of gpu_measure.flag, made up here."""
import struct
import sys
import tempfile
import unittest
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[1] / "tools"))
import gpu_scenes


def frame(number, scenes, waited):
    pad = [0] * (11 - len(scenes))
    column = lambda k: [s[k] for s in scenes] + pad
    return gpu_scenes.FRAME.pack(5000000, number, sum(1 << s[0] for s in scenes), *column(1), *column(2), *column(3), waited,
                                 *column(0), len(scenes))


def chunk(*frames, lost=0, version=1):
    names = b"".join(n.ljust(16, b"\0") for n in (b"world", b"haze", b"last")).ljust(512, b"\0")
    return gpu_scenes.HEADER.pack(b"MEGS", version, gpu_scenes.FRAME.size, len(frames), lost, 3, b"E1", b"Avenue", names) + b"".join(frames)


class SceneTest(unittest.TestCase):
    def read(self, data):
        with tempfile.TemporaryDirectory() as d:
            path = Path(d) / "run.gpu"
            path.write_bytes(data)
            return gpu_scenes.read(path)

    def test_work_of_each_scene(self):
        self.assertEqual(gpu_scenes.FRAME.size, 168)
        self.assertEqual(gpu_scenes.HEADER.size, 640)
        # id, submit, vertex, fragment. The vertices of the last scene end after the haze: they are no work of its pixels.
        one = frame(7, [(0, 9000, 4000, 20000), (1, 9100, 20000, 23000), (2, 9500, 24000, 25000)], 0b101 << 16 | 0b101)
        first, second = self.read(chunk(one) + chunk(one, one, lost=3))
        self.assertEqual((first["scene"], first["checkpoint"], second["lost"], len(second["frames"])), ("E1", "Avenue", 3, 2))
        got = first["frames"][0]
        self.assertEqual((got["frame"], [s["work"] for s in got["scenes"]]), (7, [16000, 3000, 1000]))
        self.assertEqual([s["fragment_waited"] for s in got["scenes"]], [True, False, True])
        rows = {r[0]: r for r in gpu_scenes.summary(second["frames"])}
        self.assertEqual((rows["all"][2], rows["haze"][5]), (20., 1.))

    def test_a_broken_file_is_refused(self):
        whole = chunk(frame(1, [(0, 1, 2, 3)], 0))
        for bad in (whole[:-1], whole[:100], chunk(version=2), b"MEFP" + whole[4:]):
            with self.assertRaises(ValueError):
                self.read(bad)


if __name__ == "__main__":
    unittest.main()
