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
// The cue of a clip and whether it has a place of its own.
const pcbench::Register character_sound("character_sound", [](Bench& b) {
    return [&b] {
        auto* notify = b.object("self");
        auto* cue = me_character_cue(b.world, b.loose("owned") ? b.object("pawn") : nullptr, notify);
        for (int n = 0; n < 6; ++n)
            if (cue && cue == b.object("cue" + std::to_string(n))) b.loose("cue") = uint32_t(n) + 1;
        if (cue) b.loose("placed") = !me_notify_follows(b.world, notify);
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
