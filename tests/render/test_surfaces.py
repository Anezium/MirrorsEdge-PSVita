"""Public checks. Run with python3 -B tests/render/test_surfaces.py."""
import os
from pathlib import Path
import struct
import subprocess
import sys
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(ROOT / "tools"))
from gxp_cost import inspect


class SurfaceTests(unittest.TestCase):
    def test_state_transitions(self):
        with tempfile.TemporaryDirectory() as work:
            exe = Path(work) / "surfaces"
            subprocess.run([os.environ.get("CXX", "c++"), "-std=c++17", "-Isrc",
                            "tests/render/surfaces.cpp", "-o", str(exe)], cwd=ROOT, check=True)
            subprocess.run([str(exe)], check=True)

    def test_reflection_programs(self):
        # Bytes, temporary registers, nondependent reads. The sky alone
        # depends on the projected eye. Vertex lighting has no atlas.
        limits = {
            "v": (632, 0, 0), "f": (776, 4, 2), "fresnel_f": (884, 5, 2),
            "srgb_f": (888, 5, 2), "srgb_fresnel_f": (996, 4, 2),
            "vc_f": (772, 7, 1), "vc_fresnel_f": (868, 0, 1),
        }
        for variant, (size, temps, reads) in limits.items():
            with self.subTest(variant=variant):
                path = ROOT / "shaders" / ("tex_reflection_" + variant + ".gxp")
                info = inspect(path)
                self.assertEqual(info["nondependent_texture_reads"], reads)
                self.assertEqual(info["explicit_smp_instructions"], int(variant != "v"))
                self.assertEqual(info["secondary_instructions"], 0)
                data = path.read_bytes()
                # SceGxmProgram flags and four-bit texture unit modes in
                # declaration order (tex, texSky, optional texLm).
                self.assertFalse(data[20] & 8, "discard disables opaque HSR")
                self.assertEqual(struct.unpack_from("<Q", data, 28)[0], (0, 0x21, 0x121)[reads])
                self.assertLessEqual(struct.unpack_from("<I", data, 52)[0], temps)
                self.assertLessEqual(info["bytes"], size)

    def test_shader_budget(self):
        # Compiled instruction words across both phases, and texture reads.
        # This is a static ceiling. A word count cannot predict a GPU time.
        limits = {
            "tex_move_lit_v": (13, 0), "tex_move_vc_v": (36, 0),
            "distort_add_f": (22, 1), "distort_apply_f": (5, 2),
            "tex_mirror_f": (51, 3), "tex_reflection_v": (32, 0),
            "tex_reflection_f": (32, 3), "tex_reflection_fresnel_f": (41, 3),
            "tex_reflection_srgb_f": (40, 3), "tex_reflection_srgb_fresnel_f": (49, 3),
            "tex_reflection_vc_f": (39, 2), "tex_reflection_vc_fresnel_f": (47, 2),
        }
        for name, (words, reads) in limits.items():
            with self.subTest(program=name):
                info = inspect(ROOT / "shaders" / (name + ".gxp"))
                self.assertGreater(info["primary_instructions"], 0)
                self.assertLessEqual(info["primary_instructions"] + info["secondary_instructions"], words)
                self.assertLessEqual(info["total_texture_reads"], reads)


if __name__ == "__main__":
    unittest.main()
