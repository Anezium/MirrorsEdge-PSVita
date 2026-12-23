"""The gate of the table of needs on small made-up tables: each fault is red for its own reason."""
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gates import needs  # noqa: E402

HIDDEN = """class\tpackage\troot\tslot\tname\tuse\taddress\tbytes\tbody\tquoted\tnamed
Flyer\tGame\tActor\t0x01\tTickSpecial\tplay\t000000a1\t90\treal\t0\t2
Flyer\tGame\tActor\t0x02\tvf_008\tplay\t000000a2\t6\tempty\t0\t0
Flyer\tGame\tActor\t0x03\tCheckForErrors\tedit\t000000a3\t80\treal\t0\t0
Voice\tGame\tObject\t0x04\tvf_010\tplay\t000000a4\t80\treal\t0\t0
"""
CALLS = """group\tstate\tfunction\taddress\tstarts\tper_second\tloading\tfirst\tobjects\tmissing
red\tpart\tFlyer.TickSpecial\t000000a1\t7\t30.5\t0\t1\tFlyer\t-
red\t-\tFlyer.vf_008\t000000a2\t7\t2\t0\t1\tFlyer\t-
"""
ENGINE = 'void fly() { Thrust += Speed; note_once("wing " + name + " missing"); }\n'


def git(folder, *words):
    subprocess.run(["git", "-c", "user.name=t", "-c", "user.email=t@t", "-C", str(folder), *words], check=True, capture_output=True)


class Needs(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        """git is slow to start, so the clean sample is made once and each test takes a copy."""
        cls.tmp = tempfile.TemporaryDirectory(ignore_cleanup_errors=True)
        cls.addClassCleanup(cls.tmp.cleanup)
        cls.make(cls("make"))

    def setUp(self):
        self.dir = Path(self.tmp.name) / self.id()
        shutil.copytree(Path(self.tmp.name) / "clean", self.dir)
        self.places()
        self.rows = {r["id"]: r for r in needs.read_table(self.table / "states.tsv")}

    def places(self):
        self.table, self.finder, self.src = (self.dir / n for n in ("needs", "finder", "src"))

    def make(self):
        self.dir = Path(self.tmp.name) / "clean"
        self.places()
        for d in (self.table, self.finder, self.src / "src/core", self.src / "docs/engine"):
            d.mkdir(parents=True)
        for name, text in {"hidden": HIDDEN, "calls": CALLS, "natives": "native\tuses\n", "gaps": "native\tMap\tGame.Flyer.Land\t-\n"}.items():
            (self.finder / f"{name}.tsv").write_text(text)
        (self.src / "docs/KNOWN_DIVERGENCES.md").write_text("| Topic | Now |\n|---|---|\n| **Fog** | none |\n")
        (self.src / "docs/engine/one.md").write_text("---\ntitle: One\nstatus: kept\n---\ntext\n")
        self.engine(ENGINE)
        git(self.src, "init", "-q")
        self.commit(self.src)
        git(self.table, "init", "-q")
        self.rows = {r["id"]: r for r in (
            dict(id="pc/000000a1", name="Flyer.TickSpecial", state="named", touches="Speed Thrust"),
            dict(id="note/wing * missing", name="src/core/engine.cpp", state="open"))}
        self.save()
        self.commit(self.table)

    def commit(self, folder):
        git(folder, "add", "-A")
        git(folder, "commit", "-qm", "x")

    def engine(self, text):
        (self.src / "src/core/engine.cpp").write_text(text)

    def save(self):
        needs.write_states(self.table / "states.tsv", self.rows.values())

    def check(self, parent="HEAD"):
        return needs.check(self.table, needs.Data(self.finder, self.finder), self.src, parent, ["fight"], self.dir / "joined.tsv")

    def reds(self, *codes):
        v = self.check()
        self.assertEqual(sorted(v.reds), sorted(codes), v.reds)
        self.assertEqual(v.code, 1)
        return v

    def test_clean_sample_has_no_red_and_what_nobody_compared_is_grey(self):
        v = self.check()
        self.assertEqual((v.reds, v.code), ({}, 0))
        self.assertIn("pc/000000a1", v.greys["called-not-compared"])
        self.assertIn("pc/000000a4", v.greys["never-called-in-our-runs"])
        self.assertLessEqual({"native/Game.Flyer.Land", "divergence/Fog"}, set(v.greys["open"]))

    def test_the_most_called_need_comes_first(self):
        self.rows["pc/000000a1"]["state"] = "part"
        self.save()
        self.commit(self.table)
        self.check()
        self.assertIn("pc/000000a1", (self.dir / "joined.tsv").read_text().split("\n")[1])

    def test_a_note_without_a_row_is_red(self):
        self.engine(ENGINE + 'void land() { note_once("wheels are not drawn"); }\n')
        self.assertIn("note/wheels are not drawn", self.reds("note-without-row").reds["note-without-row"])

    def test_a_stop_string_without_a_row_is_red(self):
        self.engine(ENGINE + 'void land() { stop(action, "cannot (yet) land " + where); }\n')
        self.assertIn("note/cannot (yet) land *", self.reds("note-without-row").reds["note-without-row"])

    def test_a_state_that_falls_in_the_table_is_red(self):
        self.rows["pc/000000a1"]["state"] = "part"
        self.save()
        self.reds("state-falls")

    def test_a_state_falls_when_its_code_goes(self):
        self.engine(ENGINE.replace("Thrust += Speed; ", ""))
        self.assertIn("Speed Thrust", self.reds("state-falls").reds["state-falls"]["pc/000000a1"])

    def test_a_row_that_disappears_is_red_even_when_committed(self):
        del self.rows["pc/000000a1"]
        self.save()
        self.reds("id-gone")
        self.commit(self.table)
        self.reds("id-gone")

    def test_one_more_vita_conditional_is_red_until_accepted(self):
        self.engine("#ifdef __vita__\n#endif\n" + ENGINE)
        self.reds("vita-conditionals")
        self.rows["v"] = dict(id="vita/src/core/engine.cpp", name="cores", state="accepted", proof="owner:23 Dec", note="1")
        self.save()
        self.assertEqual(self.check().reds, {})

    def test_a_host_check_needs_its_header(self):
        check = "#if ME_HOST_CHECKS\n#endif\n" + ENGINE
        self.engine(check)
        self.reds("host-checks-header")
        self.engine('#include "host_checks.h"\n' + check)
        self.assertEqual(self.check().reds, {})

    def test_without_a_parent_the_conditionals_are_grey(self):
        self.assertIn("no-parent", self.check(parent=None).greys)

    def test_not_needed_is_verified(self):
        for address, reason, bad in (("a2", "empty-body", {"not-needed-but-called"}), ("a3", "editor", set()), ("a4", "empty-body", {"reason-not-verified"}),
                                     ("a4", "never called", {"reason-not-verified"}), ("a4", "stripped", {"reason-not-verified"}), ("ff", "stripped", set()),
                                     ("a1", "editor", {"reason-not-verified", "not-needed-but-called", })):
            with self.subTest(address=address, reason=reason):
                key, old = "pc/000000" + address, dict(self.rows)
                self.rows[key] = dict(id=key, name="x", state="not-needed", reason=reason)
                self.save()
                self.assertEqual(set(self.check().reds), bad)
                self.rows = old

    def test_a_comparison_must_name_a_scene_that_runs(self):
        self.rows["pc/000000a1"].update(state="compared", proof="compare:fight")
        self.save()
        self.assertEqual(self.check().reds, {})
        self.rows["pc/000000a1"]["proof"] = "compare:other"
        self.save()
        self.reds("proof-unknown", "state-without-proof")

    def test_the_table_has_no_remote_no_double_and_no_unknown_state(self):
        git(self.table, "remote", "add", "origin", "https://example.org/x")
        self.reds("needs-remote")
        git(self.table, "remote", "remove", "origin")
        self.rows["b"] = dict(self.rows["note/wing * missing"])
        self.rows["c"] = dict(id="case/x", state="fine")
        self.save()
        self.reds("id-twice", "state-unknown")


if __name__ == "__main__":
    unittest.main()
