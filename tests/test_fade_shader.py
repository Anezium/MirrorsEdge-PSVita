"""The text of grade_w1_lut_fade_f.cg gives the FadeInEffect material of the PC.

The unit test me_fade_material_is_the_one_of_the_pc holds MeScreenFade::apply to the same formula. The shader
has its own copy of it, which no host program runs, so its last lines are evaluated here.
"""
import itertools
import re
import unittest
from pathlib import Path

SHADER = Path(__file__).resolve().parent.parent / "shaders" / "grade_w1_lut_fade_f.cg"


class Vec(tuple):
    def __add__(self, o):
        return Vec(a + b for a, b in zip(self, o))

    def __sub__(self, o):
        return Vec(a - b for a, b in zip(self, o))

    def __mul__(self, k):
        return Vec(a * k for a in self)


def clamp(v):
    return min(1.0, max(0.0, v))


def shader(scene, color, amount):
    text = SHADER.read_text(encoding="utf-8")
    lines = text[text.index("float3 d ="):text.index("return c;")].strip().split(";")
    space = {"c": Vec(scene), "fade": Vec(color), "power": amount ** 1.5, "uFadeGain": 2.5 * amount,
             "saturate": clamp, "dot": lambda a, b: sum(x * y for x, y in zip(a, b))}
    for line in filter(None, map(str.strip, lines)):
        line = re.sub(r"^float3? ", "", line)
        for old, new in (("uFade.rgb", "fade"), ("uFade.a", "power"), ("c.rgb", "c")):
            line = line.replace(old, new)
        exec(line, space)
    return space["c"]


def material(scene, color, amount):
    """Node by node: a lerp keyed by the distance of the colours, then a lerp of a plain one by the power."""
    d = [c - s for c, s in zip(color, scene)]
    p, m = amount ** 1.5, clamp((1 - clamp(.577 * sum(x * x for x in d))) * 2.5 * amount)
    keyed, plain = ([s + x * k for s, x in zip(scene, d)] for k in (m, p))
    return [k + p * (q - k) for k, q in zip(keyed, plain)]


class FadeShader(unittest.TestCase):
    def test_same_colour_as_the_pc_material(self):
        steps = [i / 4 for i in range(5)]
        for color in ((1, 1, 1), (0, 0, 0), (.8, .1, .05)):
            for amount in (0, .1, .25, .5, .75, .9, 1):
                for scene in itertools.product(steps, repeat=3):
                    for got, want in zip(shader(scene, color, amount), material(scene, color, amount)):
                        self.assertAlmostEqual(got, want, places=9)

    def test_ends(self):
        self.assertEqual(shader((.2, .5, .9), (1, 1, 1), 0), (.2, .5, .9))
        for got in shader((.2, .5, .9), (1, 1, 1), 1):
            self.assertAlmostEqual(got, 1)


if __name__ == "__main__":
    unittest.main()
