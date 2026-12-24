// The rules of the scripted sounds. The fields of the component go through our own small structures.
#include "core/scripted_sound.h"
#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
std::function<void()> ramp(Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* self = b.object("self");
        const auto get = [&](const char* name) { return w.get_float(self, name); };
        VolumeRamp r{get("AdjustVolumeStartTime"), get("AdjustVolumeStopTime"), get("AdjustVolumeTargetVolume"),
                     get("CurrAdjustVolumeTargetVolume")};
        b.number("ret") = r.at(get("PlaybackTime"));
        w.set_float(self, "CurrAdjustVolumeTargetVolume", r.from);
    };
}

std::function<void()> test(Bench& b) {
    return [&b] {
        auto& w = b.world;
        auto* self = b.object("self");
        SoundOcclusion o;
        o.interval = w.get_float(self, "OcclusionCheckInterval");
        o.checked = w.get_float(self, "LastOcclusionCheckTime");
        o.occluded = w.get_bool(self, "bWasOccluded");
        if (!o.due(b.number("now"), w.get_float(b.object("cue"), "MaxAudibleDistance"))) return;
        w.set_float(self, "LastOcclusionCheckTime", o.checked);
        if (!o.saw(!b.loose("clear"))) return;
        w.set_bool(self, "bWasOccluded", o.occluded);
        b.event("OcclusionChanged");
        b.loose("changed_to") = o.occluded;
    };
}

std::function<void()> longest(Bench& b) {
    return [&b] { b.number("ret") = longest_wave(b.object("cue")); };
}

pcbench::Register ramps("sound_ramp", ramp), tests("sound_occlusion", test), waves("longest_wave", longest);
}  // namespace
