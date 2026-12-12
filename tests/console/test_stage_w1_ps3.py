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
        dialogue = b"".join(
            f"audio f{i} start cue=Chapter1_W1_Cin_121b.example wave={name} spatial=0\n".encode("ascii")
            for i, name in ((118, "VO_Cat.1_2_1_K_Cat"), (462, "VO_Alice.1_2_1_L_Alice"),
                            (538, "VO_Cat.1_2_1_M_Cat")))
        data = (frame + pose + meeting + dialogue + b"audio f2 start cue=example\n" * 369 +
                b"audio cues 1 nodes 1 assets 3265; requests 1 errors 0;\n"
                b"particle visual: workers 1 commands 4 peak_live 1 quads 1\n")
        with patch.object(staging, "COMBAT", expected):
            events = staging.check_render_inputs(data, "first")
            with self.assertRaisesRegex(ValueError, "dialogue"):
                staging.check_render_inputs(data.replace(b"audio f462 ", b"audio f460 "), "mistimed")
            self.assertEqual(staging.check_render_inputs(data, "second", events), events)
            shared = (data.replace(b"assets 3265", b"assets 3286") +
                      b"audio f2 start cue=AliceGame.foo\n" * 83 + b"audio f3 stop cue=foo\n" * 87)
            self.assertEqual(len(staging.check_render_inputs(shared, "plus", shared=True)), 542)
            for bad in (data, shared.replace(b"3286;", b"3265;"),
                        shared.replace(b"start cue=AliceGame.", b"empty cue=AliceGame.", 1),
                        shared.replace(b"stop cue=foo", b"empty cue=AliceGame.foo", 1)):
                with self.assertRaises(ValueError):
                    staging.check_render_inputs(bad, "incomplete", shared=True)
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
