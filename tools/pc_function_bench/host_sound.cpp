// The breath of a clip, called without a mixer: what stays is the flag that chooses between in and out.
#include "core/audio_runtime.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
const pcbench::Register breath("breath", [](Bench& b) {
    return [&b] {
        if (!audio_anim_notify(b.world, b.object("self"), nullptr, b.object("notify"), nullptr)) throw std::runtime_error("not a breath");
    };
});
}  // namespace
