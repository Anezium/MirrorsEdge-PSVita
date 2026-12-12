"""Synthetic gates for the W1 fixture. No private inputs or hardware."""
import hashlib
from pathlib import Path
import sys
import tempfile
import unittest
from unittest.mock import patch

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools/console"))
import stage_w1_ps3 as staging


class W1Staging(unittest.TestCase):
    def test_combat_audio_and_particles_are_independent_gates(self):
        frame = b"combat frame f0 example\n"
        pose = b"combat pose f0 example\n"
        expected = {b"frame": (1, hashlib.sha256(frame).hexdigest()),
                    b"pose": (1, hashlib.sha256(pose).hexdigest())}
        meeting = b"".join(
            f"meeting {who} f{i} time=0 bones={count} hash={i:016x}\n".encode("ascii")
            for who, count, frames in (("Alice", 104, range(42, 781)), ("Cat", 63, range(88, 730)))
            for i in frames)
        data = (frame + pose + meeting + b"audio f2 start cue=example\n" * 325 +
                b"audio cues 1 nodes 1 assets 3265; requests 1 errors 0;\n"
                b"particle visual: workers 1 commands 4 peak_live 1 quads 1\n")
        with patch.object(staging, "COMBAT", expected):
            events = staging.check_render_inputs(data, "first")
            self.assertEqual(staging.check_render_inputs(data, "second", events), events)
            for before, after in ((frame, b""), (pose, pose + pose), (b"audio f2", b"audio f3"),
                                  (b"Cat f88 ", b"Cat f89 "), (b"bones=104", b"bones=100"),
                                  (b"errors 0", b"errors 1"), (b"quads 1", b"quads 0")):
                with self.subTest(before=before), self.assertRaises(ValueError):
                    staging.check_render_inputs(data.replace(before, after), "bad", events)
            with self.assertRaisesRegex(ValueError, "frozen"):
                frozen = b"\n".join(line.partition(b"hash=")[0] + b"hash=0"
                                    for line in meeting.splitlines()) + b"\n"
                staging.check_render_inputs(data.replace(meeting, frozen), "frozen", events)

    def test_payloads_must_match_manifest_and_stay_under_files(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "audio-manifest.txt").write_text("test", encoding="ascii")
            (root / "files").mkdir()
            (root / "files/test.ima").write_bytes(b"wave")
            info = {"waves": 3265, "rows": [{"file": "files/test.ima", "bytes": 4}]}
            with patch.object(staging, "parse_audio_manifest", return_value=info):
                staging.copy_audio(root, root / "ok")
                self.assertEqual((root / "ok/files/test.ima").read_bytes(), b"wave")
                info["rows"][0]["bytes"] = 5
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "truncated")
                info["rows"][0]["file"] = "audio-manifest.txt"
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "wrong")
                info["waves"] -= 1
                with self.assertRaises(ValueError):
                    staging.copy_audio(root, root / "partial")

    def test_inventory_changes_when_contents_change_at_the_same_length(self):
        with tempfile.TemporaryDirectory() as temp:
            root = Path(temp)
            (root / "data").write_bytes(b"one")
            original = staging._set_id(staging.inventory(root))
            (root / "data").write_bytes(b"two")
            self.assertNotEqual(staging._set_id(staging.inventory(root)), original)
