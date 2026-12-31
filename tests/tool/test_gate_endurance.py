"""Synthetic log mutations for the reader. Only a hardware run can qualify a VPK."""
import hashlib
import json
import sys
import tempfile
import unittest
import zipfile
from pathlib import Path

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from gates import endurance  # noqa: E402


def sample():
    title = ("real title before renderer\nmemory rc=0 user_free=80740352 cdram_free=115343360\n"
             "title menu real menu page open: TdMainMenu\n")
    gpu = "clock gpu step 111 rc 0 actual 111 MHz\nclock gpu before 111 target 222 rc 0 actual 222 MHz\n"
    change = "clock gpu restore rc 0 actual 111 MHz\n" + gpu
    log = ("MEDGE0001 boot v536/43 log=bounded\nframe probe: frames/test.bin\nreal menus: on\n"
           "save folder: ux0:data/MirrorsEdge/test-save\nclock gpu inherited 222 rc 0 actual 222 MHz\n")
    log += gpu.replace("before 111", "before 222") + title
    for chapter in "SP00 SP01a SP01b SP02 SP03 SP04 SP05".split() * 2:
        log += f"Real title order go=1 chapter={chapter} checkpoint=\n" + change
        if chapter == "SP05":
            log += ("stream_memory phase=before_pools rc=0 cdram_free=83886080 user_free=55574528\n"
                    "stream_memory phase=published rc=0 cdram_free=4194304 user_free=2097152\n")
        log += "SP00 live challenge frame=1 track=0\n" if chapter == "SP00" else "SP01 live checkpoint frame=1 name=Start\n"
        log += "real menu page open: TdPause\ndisplay handed to title\nscript errors at the end: 0\n"
        log += "clock gpu restore rc 0 actual 111 MHz\nSP01 renderer finished\n" + gpu + title
    return log


class Endurance(unittest.TestCase):
    def test_incomplete_or_broken_play(self):
        log = sample()
        self.assertEqual(endurance.check_log(log).code, 0)
        for old, new, code in [
            ("80740352", "79691776", "vita-title-memory"),
            ("115343360", "113246208", "vita-display-memory"),
            ("115343360", "117440512", "vita-display-memory"),
            ("display handed to title", "display lost", "vita-return"),
            ("2097152", "-2097152", "vita-pools"),
            ("SP01b", "SP01a", "vita-order"),
            ("before 222", "before 111", "vita-gpu"),
            ("inherited 222 rc 0", "inherited 222 rc -1", "vita-gpu"),
            ("step 111", "step 166", "vita-gpu"),
            ("actual 222", "actual 111", "vita-gpu"),
            ("restore rc 0", "restore rc -1", "vita-gpu"),
            ("renderer finished", "renderer failed", "vita-return"),
            ("TdPause", "TdMainMenu", "vita-return"),
            ("frame=1 ", "frame=10 ", "vita-return"),
            ("script errors at the end: 0", "script errors at the end: 1", "vita-runtime"),
            ("chapter=SP04", "chapter=SP04\nMEDGE0001 boot", "vita-session"),
        ]:
            with self.subTest(new=new):
                self.assertIn(code, endurance.check_log(log.replace(old, new, 1)).reds)
        for error in ("ERROR clock gpu: 111 MHz refused", "chapter exception: pipeline thread unavailable",
                      "render: unmap amr_patch_v uid=7 rc=0x80024703", "render: free amr_fusse uid=8 rc=0x80024703"):
            self.assertIn("vita-runtime", endurance.check_log(log + error).reds)
        self.assertTrue(endurance.check_log(log[:log.rfind("chapter=SP05")]).code)

    def test_direct_boot_must_itself_return_before_the_two_passes(self):
        prefix = ("SP00 live stick mode\nclock gpu inherited 222 rc 0 actual 222 MHz\n"
                  "clock gpu step 111 rc 0 actual 111 MHz\nclock gpu before 222 target 222 rc 0 actual 222 MHz\n"
                  "SP00 live challenge frame=1 track=0\nSP00 menu real menu page open: TdTutorialPause\n"
                  "display handed to title\nscript errors at the end: 0\nclock gpu restore rc 0 actual 111 MHz\nSP00 renderer finished\n")
        log = sample().replace("before 222", "before 111").replace("clock gpu inherited 222 rc 0 actual 222 MHz\n", prefix)
        self.assertEqual(endurance.check_log(log).code, 0)
        held = log.replace("115343360", "113246208", 1)
        self.assertIn("vita-display-memory", endurance.check_log(held).reds)
        self.assertIn("vita-return", endurance.check_log(log.replace("SP00 renderer finished", "")).reds)
        refused = log.replace("step 111 rc 0 actual 111", "step 111 rc 0 actual 222", 1)
        self.assertIn("vita-gpu", endurance.check_log(refused).reds)

    def test_evidence_belongs_to_this_program(self):
        with tempfile.TemporaryDirectory() as path:
            run = Path(path)
            vpk = run / "test.vpk"
            with zipfile.ZipFile(vpk, "w") as archive:
                archive.writestr("eboot.bin", b"test")
                archive.writestr("cooked.rev", "rev")
            receipt = dict(commit="tip", vpk_sha256=hashlib.sha256(vpk.read_bytes()).hexdigest(),
                           eboot_sha256=hashlib.sha256(b"test").hexdigest(), cook="rev", dumps={})
            receipt["id"] = hashlib.sha256(json.dumps(receipt, sort_keys=True).encode()).hexdigest()[:16]
            (run / "build.receipt").write_text(json.dumps(receipt), encoding="utf-8")
            (run / "boot.log").write_text(sample() + "build receipt: " + receipt["id"] + "\n", encoding="utf-8")
            after = dict(receipt=receipt["id"], eboot_sha256=receipt["eboot_sha256"], dumps={})
            (run / "after.json").write_text(json.dumps(after), encoding="utf-8")
            self.assertEqual(endurance.check(run, vpk, "tip").code, 0)
            self.assertTrue(endurance.check(run, vpk, "other").code)
            after["dumps"]["new.psp2dmp"] = 1
            (run / "after.json").write_text(json.dumps(after), encoding="utf-8")
            self.assertTrue(endurance.check(run, vpk, "tip").code)


if __name__ == "__main__":
    unittest.main()
