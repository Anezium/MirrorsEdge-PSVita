"""Run bind_water's sampler loop against a recording GXM implementation."""
import hashlib
from pathlib import Path
import os
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]


class WaterTransfer(unittest.TestCase):
    def test_water_programs(self):
        for name, digest in (
            ("tex_water_f", "48b014f1dd1f99453b049ae58d01715231a44263b1d014f62a99543b60289845"),
            ("tex_water_distort_f", "db25d54e22e93f6c76ca6f4a124c2db435a0f0355e1b098e2daa2839e7a8bf40"),
        ):
            with self.subTest(name=name):
                shader = ROOT / "shaders" / name
                self.assertNotIn("linearSample", shader.with_suffix(".cg").read_text(encoding="utf8"))
                self.assertEqual(hashlib.sha256(shader.with_suffix(".gxp").read_bytes()).hexdigest(), digest)

    def test_local_descriptors(self):
        source = (ROOT / "src/vita/render_surfaces.cpp").read_text(encoding="utf8")
        bind = source.split("bool Renderer::bind_water(", 1)[1]
        begin = bind.index("for (int i = int(displace);")
        end = bind.index("for (int i = int(displace)*2;", begin)
        program = r"""
#include <cstddef>
#include <cassert>
using std::size_t;
struct SceGxmTexture { int id, gamma; };
struct Texture { SceGxmTexture gxm; } textures_[5];
struct Sheet { int image[5] = {4,3,2,1,1}; } sheet;
struct Programs { unsigned unit[2][5] = {{0,1,2,3,4},{0,1,2,3,4}}; } p;
constexpr int SCE_GXM_TEXTURE_GAMMA_BGR = 7;
int context_, calls;
int sceGxmTextureSetGammaMode(SceGxmTexture* t, int gamma) {
    for (auto& src : textures_) assert(t != &src.gxm);
    t->gamma = gamma;
    return 0;
}
int sceGxmSetFragmentTexture(int, unsigned unit, const SceGxmTexture* t) {
    assert(unit == unsigned(calls++));
    assert(t->id == sheet.image[unit] && t->gamma == SCE_GXM_TEXTURE_GAMMA_BGR);
    return 0;
}
bool bind(bool displace) {
""" + bind[begin:end] + r"""
    return true;
}
int main() {
    for (int i=0; i<5; ++i) textures_[i].gxm = {i,i};
    for (int pass=0; pass<2; ++pass) {
        calls = pass;
        assert(bind(pass) && calls == 5);
        for (int i=0; i<5; ++i)
            assert(textures_[i].gxm.id == i && textures_[i].gxm.gamma == i);
    }
}
"""
        with tempfile.TemporaryDirectory() as temp:
            path = Path(temp) / "water.cpp"
            path.write_text(program, encoding="utf8")
            exe = path.with_suffix(".exe")
            subprocess.run([os.environ.get("CXX", "g++"), "-std=c++17", "-O2",
                            str(path), "-o", str(exe)], check=True)
            subprocess.run([str(exe)], check=True)


if __name__ == "__main__":
    unittest.main()
