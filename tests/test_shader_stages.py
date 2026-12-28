"""Check the GXM program type before a wrong-stage shader reaches the console."""
from pathlib import Path
import re
import struct
import sys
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
    def test_diffuse_transfer(self):
        render = (ROOT / "src/vita/render.cpp").read_text()
        self.assertIn("SCE_GXM_TEXTURE_GAMMA_BGR", render)
        self.assertIn("tex.srgb = (flags & 5) == 1", render)
        self.assertEqual(render.count("set_transfer(tex, t.flags)"), 2)
        for shader in SHADERS.glob("tex_lit_f*.cg"):
            with self.subTest(shader=shader.name):
                source = shader.read_text()
                self.assertIn("uLmTint.w", source)
                self.assertIn("decodeXbox", source)
        self.assertIn('srgb ? "tex_lit_half_srgb_f" : "tex_lit_half_f"', render)
        self.assertNotIn("decodeXbox", (SHADERS / "tex_lit_half_f.cg").read_text())
        self.assertIn("decodeXbox", (SHADERS / "tex_lit_half_srgb_f.cg").read_text())

    def test_masked_planes(self):
        sys.path.insert(0, str(ROOT / "tools"))
        try:
            from gxp_cost import inspect
        finally:
            sys.path.pop(0)
        cost = inspect(SHADERS / "tex_beam_plane_f.gxp")
        self.assertLess(cost["primary_instructions"], 69)
        self.assertEqual(cost["explicit_smp_instructions"], 0)
        # gxp_cost counts sampler slots. All three reads share one sampler.
        # SceGxmProgramVaryings has a separate descriptor for each read.
        data = (SHADERS / "tex_beam_plane_f.gxp").read_bytes()
        varyings = 44 + struct.unpack_from("<I", data, 44)[0]
        self.assertEqual(struct.unpack_from("<H", data, varyings + 14)[0], 3)
        renderer = (ROOT / "src/vita/render.cpp").read_text(encoding="utf-8")
        self.assertIn('{"tex_beam_noise_v", "tex_beam_plane_f", 0x3f}', renderer)
        shader = (SHADERS / "tex_beam_plane_f.cg").read_text(encoding="utf-8")
        # Both exits preserve the incoming alpha, for all 256 codes.
        self.assertEqual(re.findall(r"\breturn ([^;]+);", shader[shader.index("__nativecolor"):]),
                         ["frame", "unsigned char4(unsigned char3(sum), frame.a)"])
        self.assertEqual(re.findall(r"tex2D\(tex, (\S+)\)\.(\w)", shader),
                         [("vOne.xy", "g"), ("vNoise0", "a"), ("vNoise1", "a")])
        for name, symbols in (("tex_beam_noise_v", ("aPosition", "aRoom", "aFrame", "aWalls",
                                                   "wvp", "uCamera", "uFade", "uScroll", "uGain")),
                              ("tex_beam_plane_f", ("tex", "uLight"))):
            program = (SHADERS / (name + ".gxp")).read_bytes()
            for symbol in symbols:
                self.assertIn(symbol.encode() + b"\0", program, (name, symbol))

    def test_plane_benchmark_is_opt_in(self):
        vita = ROOT / "src/vita"
        self.assertIn("bool beam_planes_off = false", (vita / "render.h").read_text(encoding="utf-8"))
        boot = (vita / "me_main.cpp").read_text(encoding="utf-8")
        self.assertIn('beam_planes_off = flags.has("beam_planes_off.flag")', boot)
        self.assertIn('beam_planes_off ? " [BENCH-ONLY]"', boot)
        draw = (vita / "render.cpp").read_text(encoding="utf-8")
        bind = draw[draw.index("bool Renderer::bind_added_light"):].split("sceGxmSetVertexProgram", 1)[0]
        self.assertIn("plane = beam && me::beam::plane(light.kind)", bind)
        self.assertIn("if (beam_planes_off && plane) return false", bind)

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
