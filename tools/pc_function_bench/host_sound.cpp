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
const pcbench::Register speaker("speaker", [](Bench& b) {
    return [&b] {
        std::vector<Object*> list;
        for (auto* c = b.object("info"); (c = b.world.get_object(c, c == b.object("info") ? "ControllerList" : "NextController"));) list.push_back(c);
        auto* chosen = me_sound_speaker(b.world, b.object("self"), list);
        for (const char* label : {"guard1", "guard2"}) b.loose(std::string("spoke.") + label) = chosen == b.object(label);
    };
});
}  // namespace
