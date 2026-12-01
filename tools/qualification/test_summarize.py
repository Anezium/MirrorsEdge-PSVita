"""Offline checks for the qualification receipt validator (summarize.py)."""
from pathlib import Path
import sys
import tempfile
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parent))
import summarize  # noqa: E402

RUN_CONFIG = ("run config ux0:data/amr/run.cfg: ticks 240, dt 0.033333, every 0, "
              "input {}, route , start playerstart")


class InputTests(unittest.TestCase):
    def setUp(self):
        self.kit = tempfile.TemporaryDirectory()
        (Path(self.kit.name) / "expected").mkdir()
        self.saved_kit = summarize.KIT
        summarize.KIT = Path(self.kit.name)

    def tearDown(self):
        summarize.KIT = self.saved_kit
        self.kit.cleanup()

    def seal(self, text):
        (summarize.KIT / "expected" / "ee-overlap.input").write_text(text + "\n")

    def issues(self, config, device_input="forward:30-150"):
        return summarize.input_issues("ee-overlap-raw", RUN_CONFIG.format(device_input), config)

    def test_effective_input_reads_the_run_config_line(self):
        self.assertEqual(summarize.effective_input(RUN_CONFIG.format("forward:30-150")), "forward:30-150")
        self.assertIsNone(summarize.effective_input("no config line"))

    def test_overlap_config_must_name_its_input(self):
        self.seal("forward:30-150")
        self.assertIn("overlap config does not set its input", self.issues({"bitdump": "1"}))
        self.assertEqual(self.issues({"bitdump": "1", "input": "forward:30-150"}), [])

    def test_device_input_must_match_config_and_sealed_reference(self):
        self.seal("forward:30-150")
        config = {"bitdump": "1", "input": "forward:30-150"}
        self.assertEqual(self.issues(config, "forward:30-149"),
                         ["device input differs from the config",
                          "device input differs from the sealed reference input"])
        self.seal("forward:40-150")
        self.assertEqual(self.issues(config), ["device input differs from the sealed reference input"])

    def test_overlap_reference_input_must_be_sealed(self):
        self.assertEqual(self.issues({"bitdump": "1", "input": "forward:30-150"}),
                         ["overlap reference input is not sealed"])


if __name__ == "__main__":
    unittest.main(verbosity=2)
