---
task: me-tutorial-world
date: 2026-12-16
status: active
scope_globs: ["CMakeLists.txt", "src/core/me_*", "src/core/world.cpp", "src/core/game.*", "src/core/kismet.cpp", "src/core/natives_engine.cpp", "tools/me_*", "tests/unit/test_me_*", "docs/ME*.md", "contracts/2026-12-16-me-tutorial-world.contract.md"]
forbidden_globs: ["src/run/**", "**/*.upk", "**/*.vsc", "**/*.alc", "**/*.vpk"]
test_commands:
  - "git diff --check"
  - "cmake --build $D/host-me --target me_world amr_unit_tests me_smoke"
  - "(cd $D/host-me && ./amr_unit_tests)"
  - "$D/host-me/me_smoke $D/plain"
  - "$D/host-me/me_world $D $D/sp00-alc-1 $D/sp00-scene-9/SP00.vsc"
  - "$D/host-me/me_world $D $D/sp00-alc-1 $D/sp00-scene-9/SP00.vsc --play"
---

# Goal
Activate the seven supplied SP00 levels in cooked order in the same VM as
the GOG loader. Separate an offline world integrity check from running the
actual TrainingArea game startup. D is the external MirrorsEdge-Data root.

# Constraints and acceptance
- Decode the owner and all 3746 native actor slots before release. Do not
  substitute export order, a demo pawn, guessed script callbacks or no-ops.
- Verify source-bound ALC3 images, a spawn floor query and all 27 scene
  bindings after release. Exclude trigger hulls from blocking sweeps.
- Use the configured GameMode and preserve v536 bytecode. For --play require
  the real controller and pawn, Kismet activation, and no missing natives
  or event failures. Report the first actual dependency if startup fails.
- Preserve other profiles. No device operations for this host gate; a host
  pass does not validate parkour, animation, replay or campaign progression.
