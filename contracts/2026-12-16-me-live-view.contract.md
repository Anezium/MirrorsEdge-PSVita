---
task: me-live-view
date: 2026-12-16
status: active
scope_globs: ["CMakeLists.txt", "src/core/anim.*", "src/core/skelmesh.*", "src/core/animtree.*", "src/core/me_*", "src/core/player.cpp", "src/core/natives_anim.cpp", "src/vita/me_main.cpp", "src/vita/scene_app.*", "tools/me_*", "tests/unit/test_me_*", "docs/ME*.md", "contracts/2026-12-16-me-live-view.contract.md"]
forbidden_globs: ["src/run/**", "**/*.upk", "**/*.vsc", "**/*.alc", "**/*.vpk"]
test_commands:
  - "git diff --check 4fe9b30"
  - "cmake --build $D/host-me --target me_world amr_unit_tests"
  - "(cd $D/host-me && D=$D ./amr_unit_tests)"
  - "$D/host-me/me_world $D $OUT/collision $OUT/scene/SP00.vsc --play"
  - "python3 tools/me_check_input.py $D/host-me/me_world $D $OUT"
  - "cmake --build $D/vita-me --target me_vita.vpk-vpk"
---

# Goal
Connect the real SP00 session to the Vita renderer. Integrate the local
v536 animation decoder and its retail tests through 4e50498. Stage required
animation bodies before releasing package streams. Check the view using
the same input path on host. D and OUT are as in the input contract.

# Constraints
- Preserve the existing benchmark and other profiles. Live mode must
  not fly the benchmark camera, hardcode a start, or drive pawn transforms.
- Surface a failed camera callback, missing pose or missing native as a
  dependency. Do not report the stationary headless cache as a scripted POV.
- Check possession, view motion, FOV, scene bindings and VM errors.
  Cross-compilation does not demonstrate a running title or FPS.
- No console actions in this build step. Device qualification requires
  the separate shared-slot reservation and FTP check.
