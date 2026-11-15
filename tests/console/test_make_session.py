#!/usr/bin/env python3
"""Tests for `driver.py make-session`.

The command is the work the AW tasks did by hand: copy the staging tool, stage
from the candidate, copy the candidate archive, and pin what was actually
staged.  These tests use a synthetic pack and a stub staging tool, never a
console and never game data.
"""

import json
import struct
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

TEMPLATE = REPO / "tools" / "console" / "sessions" / "att16.json"


class MakeSessionTemplateTest(unittest.TestCase):
    """`make-session --template` on the att16 slot template, offline."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-att16-session."))
        self.tree = support.Tree(self.root)
        self.out = self.tree.out

    def make(self, *extra, template=True):
        args = ["make-session", "--base", str(self.root), "--out", str(self.out),
                "--session-name", "att16", "--archive", str(self.out / "build"),
                "--tree", "london=london:london-manifest.json",
                "--tree", "npc=npc:npc-manifest.json"] + list(extra)
        if template:
            args += ["--template", str(TEMPLATE)]
        return driver.main(args)

    def test_the_att16_template_pins_the_three_arms_in_slot_order(self):
        self.make()
        data = json.loads((self.out / "att16.json").read_text())
        self.assertEqual([a["name"] for a in data["arms"]],
                         ["fixed", "nomips", "attended"])
        self.assertEqual(data["stills"][2]["min_frame"], 750)
        self.assertEqual(data["stills"][2]["max_frame"], 860)
        # The mip A/B is one key on the same paced arm.
        nomips = [a for a in data["arms"] if a["name"] == "nomips"][0]
        fixed = [a for a in data["arms"] if a["name"] == "fixed"][0]
        self.assertEqual(nomips["keys"], [["scene_mips", "0"]])
        self.assertEqual(fixed["keys"], [])
        self.assertEqual(nomips["bit_match"], "fixed")
        self.assertEqual(nomips["expect"]["scene_mips"], 0)
        self.assertEqual(fixed["expect"]["scene_mips"], 1)
        self.assertEqual(nomips["expect"]["bisect"], {"scene_mips": "0"})
        # The pins are derived from the staged tree, not from the template.
        self.assertEqual(data["pack"]["pack_id"], self.tree.pack_id)
        self.assertEqual(data["candidate"]["revision"], "c" * 40)
        self.assertEqual(len(data["trees"]), 2)

    def test_the_session_binds_and_writes_ready(self):
        self.make()
        bindings = json.loads((self.out / "bindings.json").read_text())
        self.assertEqual(bindings["fixed"]["config_text"], support.DEFAULT_CFG)
        self.assertEqual(bindings["nomips"]["config_text"],
                         support.DEFAULT_CFG + "scene_mips 0\n")
        self.assertEqual(bindings["nomips"]["expected_shader_sizes"]["tex_lit_f_post"],
                         872)
        # The attended config is the live-pad block with pad_record (att15's
        # attended-run.cfg byte for byte).
        self.assertEqual(bindings["attended"]["config_text"],
                         "mode game\nautopilot 0\nstart checkpoint\nticks 40000\n"
                         "every 30\nprofile 0\nbitdump 0\npad_record 1\n"
                         "grade_mode post\nrender_scale 0.85\n")
        self.assertEqual(bindings["attended"]["pad_record"], "1")
        for name in ("fixed", "nomips", "attended"):
            self.assertTrue((self.out / (name + "-run.cfg")).exists(), name)
        ready = json.loads((self.out / "READY.json").read_text())
        self.assertEqual(ready["arm_order"], ["fixed", "nomips", "attended"])
        sequence = ready["one_slot"]["sequence"]
        self.assertIn("bind", sequence[0])
        self.assertIn("install nomips", " ".join(sequence))
        self.assertTrue(sequence[-1].endswith("summary"))
        self.assertIn("restore", sequence[-2])
        # The fixture has no build logs, so READY says so rather than claiming.
        self.assertFalse(ready["ready"])

    def test_a_template_shader_size_that_disagrees_is_refused(self):
        data = json.loads(TEMPLATE.read_text())
        for arm in data["arms"]:
            if arm["name"] == "fixed":
                arm["expect"]["expected_shader_sizes"]["tex_lit_f_post"] = 999
        bad = self.root / "bad-template.json"
        bad.write_text(json.dumps(data))
        with self.assertRaises(SystemExit) as caught:
            self.make("--template", str(bad), template=False)
        self.assertIn("999", str(caught.exception))

    def test_no_candidate_and_no_archive_is_refused(self):
        with self.assertRaises(SystemExit):
            driver.main(["make-session", "--base", str(self.root), "--out",
                         str(self.root / "elsewhere"), "--session-name", "x"])


class StageTreeTest(unittest.TestCase):
    """The London and NPC sets are staged here because the pack tool has no role
    for them (docs/DEPLOYMENT.md)."""

    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-stage-tree."))
        self.base = self.root
        self.out = self.root / "session"
        self.out.mkdir()
        self.src = self.root / "amr-data" / "vita-skel-london"
        (self.src / "textures").mkdir(parents=True)
        for name in driver.LONDON_MESHES + driver.LONDON_ANIMS:
            (self.src / name).write_bytes(vsk(b"AliceL_Skin_DM" if name == "alice.vsk"
                                              else b"") + name.encode())
        for name in ("AliceL_Skin_DM.vtex", "Noise_Clouds_A.vtex"):
            (self.src / "textures" / name).write_bytes(b"vtex-" + name.encode())

    def test_stage_london_carries_the_meshes_clips_and_named_textures(self):
        manifest = driver.stage_tree(self.out, self.base, "london", "abc123")
        self.assertEqual(manifest["destination"], "ux0:/data/amr/alice-london")
        names = sorted(e["path"].rsplit("/", 1)[1] for e in manifest["entries"])
        self.assertEqual(names, sorted(list(driver.LONDON_MESHES) +
                                       list(driver.LONDON_ANIMS) +
                                       ["AliceL_Skin_DM.vtex"]))
        # An unreferenced texture is recorded as omitted, never copied.
        self.assertEqual(manifest["omitted"], ["Noise_Clouds_A.vtex"])
        self.assertFalse((self.out / "london/data/amr/alice-london/textures/"
                          "Noise_Clouds_A.vtex").exists())
        self.assertEqual(manifest["files"], 9)
        self.assertEqual(manifest["bytes"],
                         sum(e["size"] for e in manifest["entries"]))
        self.assertEqual(manifest["set_id"], driver._set_id(manifest["entries"]))
        self.assertEqual(manifest["source"]["revision"], "abc123")

    def test_stage_npc_copies_the_converter_output_whole(self):
        src = self.base / "amr-data" / "vita-npc"
        (src / "textures").mkdir(parents=True)
        (src / "npc.manifest").write_bytes(b"rows\n")
        (src / "SK_Orphan_BoyA.vsk").write_bytes(b"mesh")
        (src / "SK_Orphan_BoyA_Idle.van").write_bytes(b"clip")
        (src / "textures" / "CH_Boy_HeadA_DM.vtex").write_bytes(b"tex")
        manifest = driver.stage_tree(self.out, self.base, "npc", "abc123")
        self.assertEqual(manifest["destination"], "ux0:/data/amr/vita-npc")
        self.assertEqual(manifest["files"], 4)
        roles = {e["path"].rsplit("/", 1)[1]: e["role"] for e in manifest["entries"]}
        self.assertEqual(roles["SK_Orphan_BoyA.vsk"], "npc.mesh.vsk")
        self.assertEqual(roles["SK_Orphan_BoyA_Idle.van"], "npc.anim.van")
        self.assertEqual(roles["CH_Boy_HeadA_DM.vtex"], "npc.texture.vtex")
        self.assertEqual(roles["npc.manifest"], "npc.manifest")


def vsk(texture: bytes) -> bytes:
    """The smallest VSK1 header _vsk_textures reads: one texture name."""
    data = bytearray(128)
    data[0:4] = b"VSK1"
    struct.pack_into("<I", data, 32, 1 if texture else 0)   # texture count
    struct.pack_into("<I", data, 80, 96)                    # offset table
    struct.pack_into("<I", data, 84, 100)                   # string pool
    if texture:
        struct.pack_into("<I", data, 96, 0)
        data[100:100 + len(texture) + 1] = texture + b"\0"
    return bytes(data)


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
