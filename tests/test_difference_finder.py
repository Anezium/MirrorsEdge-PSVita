import csv
import os
import sys
import tempfile
import unittest
from collections import Counter, defaultdict
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
sys.path.insert(0, str(ROOT / "tools/difference_finder"))
import pc_calls
import pc_states
import rank

HELICOPTER = {"0122fb80", "0122f8a0", "01230990"}
REPORTS = os.environ.get("ME_DIFFERENCE_REPORTS")  # hidden.tsv made on commit ab733d27


def world(**tables):
    w = rank.World.__new__(rank.World)
    w.up, w.placed, w.reach = {}, defaultdict(Counter), defaultdict(set)
    w.missing, w.actions, w.materials = defaultdict(set), defaultdict(Counter), defaultdict(Counter)
    w.hidden, w.states = {}, {}
    vars(w).update(tables)
    return w


def topic(**fields):
    return dict({"topic": "t", "notice": "4", "state": "absent", "basis": "both", "group": "B", "player": "p", "keys": "", "proof": "x"}, **fields)


class Rank(unittest.TestCase):
    def test_a_placed_class_gives_the_chapters_and_a_hidden_function_does_not_widen_them(self):
        w = world(placed=defaultdict(Counter, {"SeqAct_X": Counter({"SP04": 2, "SP06": 1})}),
                  hidden={("Crowd", "performPhysics"): {}}, reach=defaultdict(set, {"Crowd": {"SP01", "SP02", "SP03"}}))
        rows, stale = rank.ranked(w, [topic(keys="action:SeqAct_X hidden:Crowd.performPhysics")])
        self.assertEqual((rows[0]["chapters"], rows[0]["objects"], rows[0]["score"], stale), ({"SP04", "SP06"}, 3, 32, []))

    def test_the_register_says_when_a_native_works_now(self):
        _, stale = rank.ranked(world(), [topic(keys="native:TdAI.Find")])
        self.assertEqual(stale, ["t: native:TdAI.Find has a handler now"])

    def test_a_class_handled_through_its_parent_is_named(self):
        w = world(up={"SeqAct_TdCrowdSpawner": "SeqAct_CrowdSpawner", "SeqAct_CrowdSpawner": "SeqAct_Latent"})
        found = rank.named_in_source(w, [topic(keys="class:SeqAct_TdCrowdSpawner")], ROOT)
        self.assertIn("SeqAct_CrowdSpawner", found["t"])

    def test_an_unclaimed_gap_stays_visible(self):
        w = world(missing=defaultdict(set, {"A.B": {"SP01"}, "C.D": {"SP01"}}))
        self.assertEqual([r[1] for r in rank.unjudged(w, [topic(keys="native:A.B")])], ["C.D"])


class States(unittest.TestCase):
    def test_fields_and_events_of_a_decompiled_function(self):
        text = "{ if (this->LOIDisplayEffectTime < 0.0) { (*this->vtable->vf_0F4)(FName_PlayImpactEffects.Index); } this->Flags_44 = 1; }"
        self.assertEqual(pc_states.touched(text), ({"LOIDisplayEffectTime"}, {"PlayImpactEffects"}))


class Calls(unittest.TestCase):
    def test_a_function_is_red_only_when_the_pc_calls_it_and_we_lack_it(self):
        row = lambda name, address, state: dict(zip(("class", "slot", "name", "address", "state", "missing"), ("A", "0x5b", name, address, state, "")))
        states = [row("quiet", "1", "absent"), row("ours", "2", "named"), row("lacking", "3", "absent")]
        run = [dict(zip(("class", "slot", "function", "loading", "playing", "first", "ticks"), ("B", "0x5b", f, "1", "40", "7", "20"))) for f in "23"]
        out = pc_calls.join(states, {"start": run}, 20)
        self.assertEqual([(r["group"], r["function"], r["per_second"], r["objects"]) for r in out],
                         [("red", "A.lacking", 2, "B"), ("compare", "A.ours", 2, "B"), ("grey", "A.quiet", 0, "")])


class Register(unittest.TestCase):
    def setUp(self):
        self.topics = {t["topic"]: t for t in rank.table(ROOT / "tools/difference_finder/topics.tsv")}

    def test_every_topic_is_complete(self):
        for t in self.topics.values():
            self.assertIn(t["state"], rank.WEIGHT, t["topic"])
            self.assertIn(t["notice"], "12345", t["topic"])
            self.assertIn(t["group"], rank.GROUPS, t["topic"])
            self.assertIn(t["basis"], ("run", "both", "source", "name"), t["topic"])
            self.assertTrue(t["player"] and t["keys"] and t["proof"], t["topic"])

    def test_a_missing_name_alone_is_not_called_absent(self):
        world = type("World", (), {"key": lambda self, key: ({"SP02", "SP08"}, 2)})()
        topic = dict(self.topics["level fail"], state="absent", basis="name")
        self.assertEqual(rank.ranked(world, [topic])[0][0]["state"], "verify")
        self.assertEqual(rank.ranked(world, [dict(topic, basis="run")])[0][0]["state"], "absent")

    def test_the_plastic_strips_are_named_by_their_group(self):
        self.assertIn("PhysXOnly", self.topics["plastic strips and other PhysX objects"]["proof"])

    def test_guards_count_where_they_are_placed_not_where_a_script_names_them(self):
        world = rank.World.__new__(rank.World)
        world.up = {}
        world.placed = {"TdBotPawn": {"SP00": 0}, "TdBotPawn_RiotCop": {"SP04": 1, "SP05": 1}, "TdBotPawnNoPhysics": {"SP09": 1}}
        world.placed = {k: rank.Counter(v) for k, v in world.placed.items()}
        self.assertEqual(world.key("kin:TdBotPawn"), ({"SP04", "SP05"}, 2))
        self.assertTrue(self.topics["riot guards"]["keys"].startswith("class:TdBotPawn_RiotCop"))

    @unittest.skipUnless(REPORTS, "ME_DIFFERENCE_REPORTS is not set")
    def test_the_helicopter_functions_come_out_as_absent(self):
        with open(Path(REPORTS) / "hidden.tsv", encoding="utf-8") as f:
            rows = {r["address"]: r for r in csv.DictReader(f, delimiter="\t") if r["address"] in HELICOPTER}
        self.assertEqual(set(rows), HELICOPTER)
        for r in rows.values():
            self.assertEqual((r["class"], r["use"], r["body"], r["quoted"]), ("TdVehicle_Helicopter", "play", "real", "0"))
        self.assertEqual(self.topics["helicopter flight"]["state"], "absent")


if __name__ == "__main__":
    unittest.main()
