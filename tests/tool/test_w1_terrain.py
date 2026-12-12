from pathlib import Path
import sys
import unittest

sys.path.insert(0, str(Path(__file__).resolve().parents[2] / "tools"))
from cook_w1_combat_scene import validate_terrain_bake


class W1TerrainTest(unittest.TestCase):
    def test_require_the_combat_layers_and_bounded_albedo(self):
        terrain = "terrain Chapter1_W1_VoT_05.Terrain_0: "
        layers = "".join(f"{terrain}layer {i} sample source mip 0 (512x512)\n" for i in range(3))
        log = layers + terrain + "37x33, 58/72 components drawn, 1856 tris, albedo 2048x2048 (10 mips)\n"
        validate_terrain_bake(log)
        for before, after in (("mip 0", "mip 1"), ("layer 1", "ignored"), ("10 mips", "9 mips"),
                              ("2048x2048", "4096x4096"), ("2048x2048", "2048x1024")):
            with self.subTest(after=after), self.assertRaises(ValueError):
                validate_terrain_bake(log.replace(before, after, 1))


if __name__ == "__main__":
    unittest.main()
