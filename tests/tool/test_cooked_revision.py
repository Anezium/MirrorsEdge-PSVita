"""Exercise the actual CMake configuration in a disposable source tree."""
import hashlib
from pathlib import Path
import re
import shutil
import subprocess
import tempfile
import unittest

ROOT = Path(__file__).resolve().parents[2]
FORMAT_003 = "d9bf790a7c9bb3cae3548113d98d67d64ba92249aaafffc325a7530b22f21dca"
REVISION_003 = "b6ccb7521dc31c44a1e5b564dfb0df7f024695b9fc10913ebd7d51d679c15f71"

# These names overlap the format families but do not define the cached bytes.
EXCLUDED = {
    # Runtime contacts, poses, rigid bodies, particles and shadows.
    "src/core/actor_collision.cpp", "src/core/actor_collision.h",
    "src/core/me_body.cpp", "src/core/me_body.h",
    "src/core/me_body_pairs.cpp", "src/core/me_body_pairs.h",
    "src/core/me_rigid_body.cpp", "src/core/me_rigid_body.h",
    "src/core/particle_collision.cpp", "src/core/particle_collision.h",
    "src/vita/body_shadow.cpp", "src/vita/body_shadow.h",
    # Other formats. Native retention has its own additional CMake input.
    "src/host/amr_bundle_cook.cpp", "src/host/amr_native_retention_cook.cpp",
    "src/host/amr_particle_cook.cpp", "src/host/particle_cook.cpp", "src/host/particle_cook.h",
    "tools/amr_uicook.py", "tools/cook_activation_bundles.py",
    "tools/me_cook_audio.cpp", "tools/me_cook_captions.cpp", "tools/me_cook_films.py",
    "tools/me_cook_loading_film.cpp", "tools/me_cook_menus.cpp", "tools/me_cook_particles.cpp",
    "tools/me_cook_ui.cpp", "tools/me_flare_cook.h", "tools/me_mark_cook.h",
    # Drivers, probes and reports. The invoked serializers are tracked separately.
    "src/host/amr_collision.cpp", "tools/bsp_judge/alc_cases.cpp",
    "tools/console/compare_console_cooks.py", "tools/cook_check/cook_check.py",
    "tools/cook_level_collision.py", "tools/cook_w1_combat_scene.py", "tools/cook_w1_spawn_scene.py",
    "tools/deploy/level_pack.py", "tools/deploy/recipes/chapter-cook.sh",
    "tools/deploy/recipes/cook.sh", "tools/deploy/trial_cook.py",
    "tools/level_collision_probe.cpp", "tools/me_run_cook.py", "tools/pc_function_bench/host_collision.cpp",
    "tools/pc_function_bench/cases_bodies.py", "tools/pc_function_bench/host_bodies.cpp",
    "tools/me_sp01_audit.cpp", "tools/pc_function_bench/sweep/host_scene.cpp",
    "tools/cook_check/README.md", "tools/cook_check/known.tsv",
    *(f"tools/cook_check/known-sp0{i}.tsv" for i in range(2, 10)),
    # Callers and validators. These use the key without specifying the layout.
    "src/core/checkpoint_runtime.cpp", "src/core/scenario.cpp", "src/core/movement.cpp",
    "src/vita/me_main.cpp", "src/vita/updater/CMakeLists.txt", "tools/deploy/recipes/signed.py",
    # VTX1 upload paths and host diagnostics. The format is defined in core/texture.*.
    "src/vita/me_hud_gxm.cpp", "src/vita/render.cpp", "tools/cw_face_render.cpp",
    "tools/amr_stage_pack.py", "tools/console/driver.py", "tools/console/session.py",
    "tools/console/headless.py", "tools/console/scene_session.py",
    "tools/deploy/quick_console.py", "tools/deploy/recipes/complete.py",
    "tools/me_sp01_graph.py", "tools/scene_cull.py", "tools/vtex2png.py",
}


def candidates(root):
    family = re.compile(r"collision|body|bodies|physics|cook|(?:^|[/_])(?:alc|amb)(?:[0-9_./]|$)"
                        r"|vsc|vtx|vlp|level_pack|scene_file|texture_pack")
    # Catch new entry points even when the file has an unrelated name.
    contract = re.compile(
        rb"""["'](?:ACC1|ALC[13]|AMB1|ANP1|VSC1|VTX1|VLP[123])["']|"""
        rb"AMR_COLLISION_REVISION|\b(?:body_blob_revision|body_cook_package|"
        rb"sealed_stream_core_revision|save_level_instanced|cook_level_instanced|"
        rb"save_level_cooked|save_cooked|LevelCollisionSourceHashes::append_sample)\s*\(")
    for folder in ("src", "tools"):
        for path in (root / folder).rglob("*"):
            name = path.relative_to(root).as_posix()
            if not path.is_file() or "__pycache__" in path.parts:
                continue
            if family.search(name.lower()) or contract.search(path.read_bytes()):
                yield name


def inputs(root):
    cmake = (root / "CMakeLists.txt").read_text(encoding="utf-8")
    match = re.search(r"set\(AMR_CACHE_INPUTS\s+([^)]*)\)", cmake)
    if not match:
        raise AssertionError("expected explicit AMR_CACHE_INPUTS")
    return match[1].split()


def expected(root):
    digest = hashlib.sha256()
    for name in inputs(root):
        content = hashlib.sha256((root / name).read_bytes()).hexdigest()
        digest.update(f"{name}:{content}\n".encode())
    return REVISION_003 if digest.hexdigest() == FORMAT_003 else digest.hexdigest()


class Revision(unittest.TestCase):
    def test_classification(self):
        hashed = inputs(ROOT)
        self.assertEqual(hashed, sorted(set(hashed)))
        self.assertFalse(EXCLUDED.intersection(hashed))
        for name in hashed:
            self.assertFalse(name.startswith(("src/vita/updater/", "src/core/ui/", "src/core/ui_",
                                              "src/core/me_hud", "src/core/me_save", "src/core/me_language",
                                              "src/core/me_menus", "src/core/me_texts")), name)
        found = set(candidates(ROOT))
        self.assertFalse(EXCLUDED - found, sorted(EXCLUDED - found))
        unknown = found - set(hashed) - EXCLUDED
        self.assertFalse(unknown, f"classify in AMR_CACHE_INPUTS or EXCLUDED: {sorted(unknown)}")

    def test_new_files_need_review(self):
        with tempfile.TemporaryDirectory() as work:
            root = Path(work)
            new = {"src/core/collision_new.cpp", "src/core/body/record.h",
                   "src/host/amr_body_cook2.cpp", "tools/me_cook_new.py", "tools/cookers/new/format.inc"}
            for name in new:
                path = root / name
                path.parent.mkdir(parents=True, exist_ok=True)
                path.touch()
            (root / "tools/new_writer.cpp").write_bytes(b"body_cook_package(...);")
            new.add("tools/new_writer.cpp")
            (root / "src/core/card_writer.cpp").write_bytes(b'write("AMB1", 4);')
            new.add("src/core/card_writer.cpp")
            self.assertEqual(set(candidates(root)) - EXCLUDED, new)

    def test_configured_revision(self):
        with tempfile.TemporaryDirectory() as work:
            src, build = Path(work) / "tree", Path(work) / "build"
            for folder in ("src", "tools", "third_party", "tests"):
                shutil.copytree(ROOT / folder, src / folder, ignore=shutil.ignore_patterns("__pycache__"))
            shutil.copyfile(ROOT / "CMakeLists.txt", src / "CMakeLists.txt")
            generator = ["-G", "Ninja"] if shutil.which("ninja") else []

            def configure():
                result = subprocess.run(["cmake", "-S", src, "-B", build, *generator], stdout=subprocess.PIPE,
                                        stderr=subprocess.STDOUT, text=True)
                self.assertEqual(result.returncode, 0, result.stdout)
                header = (build / "generated/collision_revision.h").read_text(encoding="utf-8")
                revision = re.search(r'#define AMR_COLLISION_REVISION "([0-9a-f]{64})"', header)[1]
                self.assertEqual(revision, expected(src))
                return revision

            base = configure()
            stable = ["src/core/" + name for name in (
                "me_hud.cpp", "me_menus.cpp", "ui/base.cpp", "me_language.cpp", "me_save.cpp",
                "card_writer.cpp", "me_parkour.cpp")] + ["src/vita/updater/dialog.c"]
            sensitive = ["src/core/" + name for name in (
                "collision.cpp", "collision_cook.cpp", "collision_instanced.cpp", "collision_solids.cpp",
                "level_collision.cpp", "async_level_loader.cpp", "body_blob.cpp", "body_blob_cook.cpp", "texture.cpp",
                "world_snapshot.cpp", "me_placement.h")] + [
                "src/host/amr_body_cook.cpp", "tools/me_cook_collision.cpp", "tools/me_sp01_cook.cpp",
                "tools/me_scene_writer.h", "src/vita/scene_file.h", "src/vita/level_pack.cpp",
                "tools/me_stream_pack.cpp"]
            for name in stable + sensitive:
                with self.subTest(name=name):
                    path = src / name
                    original = path.read_bytes()
                    try:
                        path.write_bytes(original + b"\n// revision test\n")
                        self.assertEqual(configure() != base, name in sensitive, name)
                    finally:
                        path.write_bytes(original)
            self.assertEqual(configure(), base)


if __name__ == "__main__":
    unittest.main()
