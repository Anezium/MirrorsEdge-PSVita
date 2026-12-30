"""The handoff must reject changes even outside the three sample windows."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/deploy"))
import mepak


def digest(data):
    return hashlib.sha256(data).hexdigest()


class Delivery(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.stage = Path(tmp.name) / "stripped"
        self.source = Path(tmp.name) / "source"
        self.name = "E0/plain/Map.upk"
        original = b"original expanded package"
        self.files = {"sp02/" + self.name: digest(original), "sp03/" + self.name: digest(b"other")}
        src = self.source / self.name
        src.parent.mkdir(parents=True)
        src.write_bytes(original)
        self.lines = []
        for name, data in {
            self.name: bytes(65536),
            "E0/plain/Map.amb": b"AMB1",
            "E0/plain/me-boot.id": b"a" * 64 + b"\n",
            "E0/plain/animations.anp": b"ANP1",
            "E0/collision/Map.alc": b"ALC3",
            "E0/alc3.sources": b"index",
        }.items():
            if name != self.name:
                self.files["sp02/" + name] = digest(data)
            path = self.stage / name
            path.parent.mkdir(parents=True, exist_ok=True)
            path.write_bytes(data)
            origin = f"{len(original)}\t{digest(original)}" if name == self.name else "0\t-"
            self.lines.append(f"MEUPK1\t{name}\t{origin}\t{len(data)}\t{digest(data)}")
        self.verify()

    def verify(self, lines=None, chapter="sp02"):
        mepak.verify_delivery(self.stage, chapter, self.files,
                              "\n".join(self.lines if lines is None else lines), self.source)

    def test_delivery_bytes(self):
        for line in self.lines:
            name = line.split("\t")[1]
            path = self.stage / name
            data = path.read_bytes()
            for at in ([0, 17000, 30720, 65535] if name == self.name else [0]):
                with self.subTest(path=name, at=at):
                    bad = bytearray(data)
                    bad[at] ^= 1
                    path.write_bytes(bad)
                    with self.assertRaisesRegex(ValueError, "delivery mismatch"):
                        self.verify()
                    path.write_bytes(data)

    def test_source_and_length(self):
        with self.assertRaisesRegex(ValueError, "wrong UPK source"):
            self.verify(chapter="sp03")
        path = self.source / self.name
        path.write_bytes(path.read_bytes() + b"x")
        with self.assertRaisesRegex(ValueError, "wrong UPK source"):
            self.verify()

    def test_inventory(self):
        for lines in (self.lines[1:], self.lines[:-1], self.lines + self.lines[:1],
                      [self.lines[0].replace("65536", "65535"), *self.lines[1:]]):
            with self.subTest(rows=len(lines)), self.assertRaises(ValueError):
                self.verify(lines)
        (self.stage / "E0/plain/Map.amb").unlink()
        with self.assertRaises(ValueError):
            self.verify(self.lines[:1] + self.lines[2:])

    def test_missing_collision(self):
        (self.stage / "E0/collision/Map.alc").unlink()
        with self.assertRaisesRegex(ValueError, "incomplete chapter delivery"):
            self.verify([line for line in self.lines if "Map.alc" not in line])

    def test_copied_scene(self):
        path = self.stage / "E0/scene/Map.vsc"
        path.parent.mkdir()
        path.write_bytes(b"scene")
        self.files["sp02/E0/scene/Map.vsc"] = digest(b"scene")
        self.verify()
        path.write_bytes(b"Scene")
        with self.assertRaisesRegex(ValueError, "delivery mismatch"):
            self.verify()

    def test_base(self):
        with self.assertRaisesRegex(ValueError, "unexpected stripped chapter"):
            self.verify(chapter="sp00")


if __name__ == "__main__":
    unittest.main()
