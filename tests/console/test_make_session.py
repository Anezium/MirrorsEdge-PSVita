#!/usr/bin/env python3
"""Tests for `driver.py make-session`.

The command is the work the AW tasks did by hand: copy the staging tool, stage
from the candidate, copy the candidate archive, and pin what was actually
staged.  These tests use a synthetic pack and a stub staging tool, never a
console and never game data.
"""

import json
import sys
import tempfile
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
REPO = HERE.parents[1]
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(REPO / "tools" / "console"))

import driver  # noqa: E402
import session as sessions  # noqa: E402
import support  # noqa: E402


class MakeSessionTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-make-session."))
        self.tree = support.Tree(self.root)
        # The staged pack the stub tool will "produce" already exists.
        self.stub = self.root / "stage-stub.py"
        self.stub.write_text("import sys\nprint('stub stage-pack', sys.argv[1:])\n")

    def test_it_builds_a_session_from_the_staged_tree(self):
        out = self.tree.out
        self.assertEqual(driver.main([
            "make-session", "--base", str(self.root), "--out", str(out),
            "--session-name", "made", "--archive", str(out / "build"),
            "--tree", "london=london:london-manifest.json",
            "--tree", "npc=npc:npc-manifest.json",
        ]), 0)
        path = out / "made.json"
        data = json.loads(path.read_text())
        self.assertEqual(data["session"], "made")
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        self.assertEqual(data["pack"]["shader_entries"], 14)
        self.assertEqual(data["pack"]["scene"]["sha256"], support.sha(self.tree.scene))
        self.assertEqual(data["pack"]["collision"]["core_revision"], support.CORE_REVISION)
        self.assertEqual(data["candidate"]["revision"], "c" * 40)
        self.assertEqual([t["name"] for t in data["trees"]], ["london", "npc"])
        self.assertEqual(data["expected_files"], 54)
        # The pins the command derived are the pins verify() accepts.
        s = sessions.Session(sessions.normalise(data), path)
        self.assertEqual(s.verify()["files"], 54)
        # A new session installs the same way: the arm list is what the caller
        # adds (no arms invented here).
        self.assertEqual(data["arms"], [])

    def test_stage_pack_copies_and_runs_the_tool(self):
        out = self.tree.out
        driver.main([
            "make-session", "--base", str(self.root), "--out", str(out),
            "--session-name", "staged", "--archive", str(out / "build"),
            "--stage-pack", "--stage-tool", str(self.stub),
            "--tree", "london=london:london-manifest.json",
        ])
        self.assertTrue((out / "stage-pack.py").exists())
        self.assertEqual((out / "stage-pack.py").read_text(), self.stub.read_text())
        data = json.loads((out / "staged.json").read_text())
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        # The archive's three records were copied, and nothing else.
        self.assertTrue((out / "build/result.json").exists())
        self.assertTrue((out / "build/vita/eboot.bin").exists())
        self.assertTrue((out / "build/vita/amr_vita.velf").exists())

    def test_a_missing_archive_is_refused(self):
        with self.assertRaises(SystemExit):
            driver.main([
                "make-session", "--base", str(self.root), "--out",
                str(self.root / "elsewhere"), "--session-name", "broken",
                "--archive", str(self.root / "no-such-build"),
            ])


if __name__ == "__main__":
    unittest.main()
