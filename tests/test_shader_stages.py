"""Check the GXM program type before a wrong-stage shader reaches the console."""
from pathlib import Path
import re
import struct
import unittest

ROOT = Path(__file__).resolve().parents[1]
SHADERS = ROOT / "shaders"
# The opaque and grading variants keep the stage before the variant suffix.
STAGE = re.compile(r"_([vf])(?:_|$)")
CALL = re.compile(r'\bload_program\s*\(\s*([^,]+),\s*"app0:shaders"\s*,\s*([^,]+),\s*&([^,]+),')
# Indirect loads use these output slots. A new expression needs a review.
VERTEX = {"vertex", "out.program", "kind.vertex"}
FRAGMENT = {"p.fragment", "fragment", "step.fragment", "prog_grade_post_", "h.program",
            "death_.fragment", "kind.fragment", "f.program", "flares_.fragment[i]", "p"}


class ShaderStages(unittest.TestCase):
    def stage(self, name):
        match = STAGE.search(name)
        self.assertIsNotNone(match, name)
        return match[1] == "v"

    def test_gxp_headers(self):
        files = list(SHADERS.glob("*.gxp"))
        self.assertTrue(files)
        for path in files:
            with self.subTest(shader=path.stem):
                data = path.read_bytes()
                self.assertEqual(data[:4], b"GXP\0")
                self.assertGreaterEqual(len(data), 132)
                size, = struct.unpack_from("<I", data, 8)
                self.assertEqual((size + 3) & ~3, len(data))
                # SceGxmProgram flags at 0x14, bit zero set for a fragment program.
                self.assertEqual(self.stage(path.stem), not (data[20] & 1))

    def test_load_program_stages(self):
        checked = 0
        for path in (ROOT / "src/vita").rglob("*.cpp"):
            text = path.read_text(encoding="utf-8")
            calls = list(CALL.finditer(text))
            self.assertEqual(len(calls), len(re.findall(r"(?<!::)\bload_program\s*\(", text)), path)
            for call in calls:
                expr, flag, slot = (arg.strip() for arg in call.groups())
                checked += 1
                with self.subTest(file=path.name, line=text.count("\n", 0, call.start()) + 1, shader=expr):
                    names = [s for s in re.findall(r'"([^"]+)"', expr) if STAGE.search(s)]
                    if expr == "programs[i]":
                        table = re.search(r'const char\* programs\[\] = \{([^}]+)\}', text)
                        stages = [self.stage(n) for n in re.findall(r'"([^"]+)"', table[1])]
                        self.assertEqual(stages, [True] + [False] * (len(stages) - 1))
                        self.assertEqual(flag.replace(" ", ""), "i==0")
                        continue
                    self.assertIn(flag, ("true", "false"))
                    if names:
                        for name in names:
                            self.assertTrue((SHADERS / (name + ".gxp")).is_file(), name)
                            self.assertEqual(flag == "true", self.stage(name), name)
                    elif slot == "program":
                        self.assertIn(expr, ("name", "names[two][light]"))
                        self.assertEqual(flag == "true", expr == "name")
                    else:
                        self.assertIn(slot, VERTEX | FRAGMENT)
                        self.assertEqual(flag == "true", slot in VERTEX)
        self.assertGreater(checked, 0)


if __name__ == "__main__":
    unittest.main()
