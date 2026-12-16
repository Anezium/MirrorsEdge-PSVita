---
task: me-audio-startup
date: 2026-12-16
status: active
scope_globs: ["src/core/audio_runtime.h", "src/core/me_world.cpp", "tools/me_world.cpp", "contracts/2026-12-16-me-audio-startup.contract.md"]
forbidden_globs: ["src/run/**", "**/*.upk", "**/*.vsc", "**/*.alc", "**/*.vpk"]
test_commands:
  - "git diff --check"
  - "cmake --build $D/host-me --target amr_unit_tests me_world"
  - "(cd $D/host-me && ./amr_unit_tests)"
  - "$D/host-me/me_world $D $OUT/collision $OUT/scene/SP00.vsc --play"
---

# Goal
Connect the audio calls reached by the supplied PC tutorial before the first
player movement. This is a J4 dependency of the J3 startup check, not an audio
playback qualification. D and OUT are as in the tutorial-world contract.

# Constraints and acceptance
- Reuse the existing audio registration and mixer. No fake audio device, cue
  or successful playback when the external audio manifest is absent.
- Forward group gain to the owning mixer only. Exercise the PC wrapper with
  a named group and check the gain independently of output availability.
- The play report must distinguish audio readiness, and no longer report
  missing SetAudioGroupVolume or CreateAudioComponent. Keep the overall
  failure if any other script event still fails. Preserve other profiles.
- No console operations, new codecs or generated files in this step.
