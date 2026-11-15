#!/usr/bin/env python3
"""Offline tests for tools/console/driver.py.

No socket, no ffmpeg, no console: the FTP server is a dict (support.py), the
1338 launch port is a recorder and the log is the fixture format.  Covered: the
full bind/prepare/install/run/restore sequence, restore after a failed arm, the
time guard, resume after a restore, prepare refusing an open arm, and `record`.

Run:
    python3 -m unittest discover -s tests/console -v
"""

import json
import sys
import tempfile
import time
import unittest
from pathlib import Path

HERE = Path(__file__).resolve().parent
sys.path.insert(0, str(HERE))
sys.path.insert(0, str(HERE.parents[1] / "tools" / "console"))

import driver  # noqa: E402
import support  # noqa: E402


class Clock:
    """A monotonic fake clock: every read advances one second."""
    t = 1_000_000.0
    real = time

    @classmethod
    def time(cls):
        cls.t += 1.0
        return cls.t

    @classmethod
    def monotonic(cls):
        cls.t += 1.0
        return cls.t

    @staticmethod
    def sleep(seconds):
        return None


class Video:
    pid = 4242
    returncode = 0

    def poll(self):
        return None

    def send_signal(self, *a):
        pass

    def wait(self, timeout=None):
        return 0


class ConsoleTest(unittest.TestCase):
    def setUp(self):
        self.root = Path(tempfile.mkdtemp(prefix="amr-console-test."))
        self.tree = support.Tree(self.root)
        self.s = self.tree.session
        driver.SESSION = self.s
        driver.SESSION_FACTORY = support.Factory()
        driver.CONNECT = support.FakeSocketModule.create_connection
        driver.time = Clock
        self.captures = []
        driver.capture = self._capture

    def tearDown(self):
        driver.time = time
        driver.SESSION = None
        driver.capture = support.__dict__.get("_unused", driver.capture)

    # -- helpers ----------------------------------------------------------
    def _capture(self, label):
        self.captures.append(label)
        (self.s.out / (label + ".png")).write_bytes(b"png-" + label.encode())

    def slot(self, seconds=7200, owner="AMR", verified=True):
        (self.s.out / "slot.json").write_text(json.dumps(
            {"owner": owner, "alice_return_verified": verified,
             "started_epoch": Clock.t, "deadline_epoch": Clock.t + seconds,
             "note": "test"}))

    def streams(self, arm_name, limits=None, arm_spec=None):
        spec = arm_spec or self.s.arm(arm_name).spec
        text = support.game_log(spec)
        factory = support.StreamingFactory(
            text, limits or [0, 95, 230, 790, 900, 900, 900, 900])
        # The device still holds the previous run's log; install fetches and
        # removes it, then every poll sees the next slice.
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous-log"
        driver.SESSION_FACTORY = factory
        return text

    def leave_stills(self, arm):
        for still in support.STILLS:
            (self.s.out / (arm + "-" + still["name"] + ".png")).write_bytes(b"png")

    def install_and_run(self, arm, limits=None, arm_spec=None):
        self.streams(arm, limits, arm_spec)
        driver.install(arm)
        return driver.run(arm)

    # -- the whole sequence ----------------------------------------------
    def test_bind_prepare_install_run_summary_restore(self):
        self.slot()
        summary = driver.bind()
        self.assertEqual(summary["files"], len(self.s.entries()))
        self.assertEqual(summary["shaders"], 14)
        binding = json.loads((self.s.out / "bindings.json").read_text())
        self.assertEqual(binding["normal"]["config_text"], support.DEFAULT_CFG)
        self.assertEqual(binding["nocull"]["keys"], [["scene_cull", "0"]])
        self.assertEqual(binding["white"]["audit"]["line"],
                         "render: render_audit white scene_cull 1 scene_cull_flip 0")
        for name in self.s.arm_names:
            self.assertTrue((self.s.out / (name + "-run.cfg")).exists())

        self.slot()
        result = driver.prepare()
        self.assertEqual(result["files"], len(self.s.entries()))
        store = driver.SESSION_FACTORY.store
        self.assertEqual(len(store["files"]), len(self.s.entries()))
        # Every upload was read back and the read-back is the staged file.
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/shaders/tex_lit_f.gxp"],
                         (self.s.pack_root() / "app/shaders/tex_lit_f.gxp").read_bytes())
        # The London and NPC trees went to their own destinations.
        self.assertIn("ux0:/data/amr/alice-london/alice.vsk", store["files"])
        self.assertIn("ux0:/data/amr/vita-npc/npc.manifest", store["files"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "assets-verified")
        self.assertEqual(len(st["verified"]), len(self.s.entries()))

        # An installed arm refuses a second prepare; rewind the phase so the
        # rest of the sequence installs normally.
        driver.install("normal")
        with self.assertRaises(AssertionError):
            driver.prepare()
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "assets-verified"
        st["installed"] = None
        driver.save(st)

        row = self.install_and_run("normal")
        self.assertEqual(row["result"], "ok")
        self.assertTrue(row["normal_exit"])
        self.assertEqual(row["bit_match"]["frames"], 900)
        self.assertEqual([st["still"] for st in row["stills"]], ["s1", "s2", "s3"])
        self.assertEqual(row["unknown_lines"], 0)
        self.assertIn("normal-after-exit", self.captures)
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-complete")
        self.assertTrue(st["after_exit_observed"] is False)

        driver.summary()  # host only; must not raise

        # The second paced arm needs normal's normal exit, not its result.
        row2 = self.install_and_run("nocull")
        self.assertTrue(row2["bit_match"]["identical"])
        self.assertEqual(row2["bit_match"]["against"], "normal")
        self.assertEqual(row2["render_audit"]["scene_cull"], 0)

        # Restore puts the original eboot back and reads it back.
        store["files"]["ux0:/app/AMRV00001/eboot.bin"] = b"ORIGINAL-EBOOT"
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(store["files"]["ux0:/app/AMRV00001/eboot.bin"], b"ORIGINAL-EBOOT")
        self.assertEqual(store["files"]["ux0:/data/amr/autoexit"], b"ORIGINAL-MARKER")
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "restored")
        self.assertEqual(st["restored_rounds"], 1)
        with self.assertRaises(AssertionError):
            driver.restore()  # nothing left to restore

    # -- a failed non-safety check does not strand the slot ---------------
    def test_failure_is_recorded_and_next_arm_installs(self):
        self.slot()
        driver.bind()
        driver.prepare()
        # The device reports grade_mode off while the arm expects post.
        bad = dict(self.s.arm("normal").spec)
        bad["grade_mode"] = "off"
        bad["audit"] = ["normal", 1, 0]
        self.streams("normal", arm_spec=bad)
        driver.install("normal")
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("grade_mode", str(caught.exception))
        st = json.loads(driver.state_path().read_text())
        row = st["results"]["normal"]
        self.assertEqual(row["result"], "failed")
        self.assertTrue(row["normal_exit"])
        self.assertEqual(st["phase"], "normal-failed")
        # The after-exit image was still taken before the failure was raised.
        self.assertIn("normal-after-exit", self.captures)
        # And the next arm installs, because the run exited normally.
        self.streams("nocull")
        driver.install("nocull")
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"],
                         "nocull-installed")
        # Restore still works after the failure.
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"], "restored")

    def test_install_refused_after_an_abnormal_exit(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.streams("normal")
        driver.install("normal")
        st = json.loads(driver.state_path().read_text())
        st["results"]["normal"] = {"result": "failed", "normal_exit": False}
        st["phase"] = "normal-failed"
        driver.save(st)
        with self.assertRaises(AssertionError) as caught:
            driver.install("nocull")
        self.assertIn("must exit normally", str(caught.exception))

    # -- the time guard ---------------------------------------------------
    def test_time_guard_refuses_the_launch_and_allows_restore(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        self.slot(seconds=120)  # less than the session's 240 s guard
        result = driver.run("normal")
        self.assertTrue(result["refused"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-refused")
        self.assertEqual(st["time_refusals"][0]["arm"], "normal")
        self.assertNotIn("normal-after-exit", self.captures)
        # Restore is allowed from a refused phase without the coordinator flag.
        driver.restore()
        self.assertEqual(json.loads(driver.state_path().read_text())["phase"], "restored")

    def test_run_refuses_past_the_deadline(self):
        self.slot()
        driver.bind()
        driver.prepare()
        driver.install("normal")
        self.slot(seconds=-5)
        with self.assertRaises(AssertionError) as caught:
            driver.run("normal")
        self.assertIn("deadline", str(caught.exception))

    # -- resume -----------------------------------------------------------
    def test_resume_trusts_the_pack_id_and_rehashes_the_small_files(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        # End the slot the way a completed session leaves it.
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "restored"
        for row in st["changes"]:
            row["restored"] = True
        driver.save(st)
        puts_before = len(store["files"])
        result = driver.prepare()
        self.assertEqual(result["puts"], 0)  # the marker matched and every hash did
        self.assertEqual(len(store["files"]), puts_before)
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "match")

        # A missing pack-id marker means nothing is trusted: every entry is
        # read back and the marker is re-uploaded.
        del store["files"]["ux0:/data/amr/pack-id"]
        st["phase"] = "restored"
        driver.save(st)
        result = driver.prepare()
        self.assertEqual(result["puts"], 1)
        self.assertIn("ux0:/data/amr/pack-id", store["files"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["resume_marker"], "mismatch")

    def test_resume_refuses_a_changed_tree_file(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/data/amr/alice-london/alice.vsk"] = b"changed"
        st = json.loads(driver.state_path().read_text())
        st["phase"] = "restored"
        driver.save(st)
        with self.assertRaises(AssertionError) as caught:
            driver.prepare()
        self.assertIn("changed", str(caught.exception))

    # -- record -----------------------------------------------------------
    def test_record_reapplies_the_checks_without_the_device(self):
        self.slot()
        driver.bind()
        driver.prepare()
        self.streams("normal")
        driver.install("normal")
        # The run finished but the live check rejected it: fetch the valid log
        # is what the coordinator does, then records it.
        text = support.game_log(self.s.arm("normal").spec)
        (self.s.out / "normal.log").write_text(text)
        self.leave_stills("normal")
        st = json.loads(driver.state_path().read_text())
        st["results"]["normal"] = {"result": "failed", "failure": "parser",
                                   "normal_exit": True}
        st["phase"] = "normal-failed"
        driver.save(st)
        row = driver.record("normal")
        self.assertEqual(row["result"], "ok")
        self.assertIsNotNone(row["recorded_by"])
        st = json.loads(driver.state_path().read_text())
        self.assertEqual(st["phase"], "normal-complete")

    def test_an_unknown_log_line_is_recorded_not_fatal(self):
        self.slot()
        driver.bind()
        driver.prepare()
        text = support.game_log(self.s.arm("normal").spec)
        text = text.replace("game class AliceGame.AliceGameInfo",
                            "render: brand new diagnostic 1 2 3\n"
                            "game class AliceGame.AliceGameInfo")
        factory = support.StreamingFactory(text, [0, 95, 230, 790, 900, 900])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        driver.SESSION_FACTORY = factory
        driver.install("normal")
        row = driver.run("normal")
        self.assertEqual(row["result"], "ok")
        self.assertEqual(row["unknown_lines"], 1)
        self.assertIn("brand new diagnostic", row["unknown_samples"][0])

    def test_attended_session_acquires_the_marker_and_restores_it(self):
        self.slot()
        driver.bind()
        driver.prepare()
        store = driver.SESSION_FACTORY.store
        store["files"]["ux0:/data/amr/autoexit"] = b"ORIGINAL-MARKER"
        text = support.game_log(self.s.arm("attended").spec)
        factory = support.StreamingFactory(text, [900, 900])
        factory.store["files"].update(store["files"])
        factory.store["files"]["ux0:/data/amr/amr.log"] = b"previous"
        driver.SESSION_FACTORY = factory
        original_popen = driver.subprocess.Popen
        driver.subprocess.Popen = lambda *a, **k: Video()
        try:
            driver.install("attended")
            self.assertNotIn("ux0:/data/amr/autoexit", factory.store["files"])
            row = driver.run("attended")
        finally:
            driver.subprocess.Popen = original_popen
        self.assertEqual(row["result"], "ok")
        self.assertIsNone(row.get("bit_match"))  # no bit dump on the attended arm
        self.assertIn("attended-after-exit", self.captures)
        st = json.loads(driver.state_path().read_text())
        st["after_exit_observed"] = True
        driver.save(st)
        driver.restore()
        self.assertEqual(factory.store["files"]["ux0:/data/amr/autoexit"],
                         b"ORIGINAL-MARKER")

    # -- dry run ----------------------------------------------------------
    def test_dry_run_walks_the_plan_without_transferring(self):
        self.slot()
        driver.bind()
        factory = support.Factory()
        driver.SESSION_FACTORY = factory
        plan = driver.plan(dry_run=True)
        self.assertEqual(plan["dry_run"]["puts"], len(self.s.entries()))
        self.assertEqual(factory.store["files"], {})  # nothing was written
        puts = [o["remote"] for o in plan["dry_run_ops"] if o["op"] == "put"]
        self.assertEqual(puts, [e["remote"] for e in plan["entries"]])


if __name__ == "__main__":
    unittest.main()
