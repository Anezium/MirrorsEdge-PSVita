// The colour curve of the PC game at a camera: tone mapping, desaturation and the curve of the volume that holds it.
#pragma once

#include <filesystem>
#include <stdexcept>
#include <string>
#include <vector>

#include "core/me_campaign.h"
#include "core/me_post.h"
#include "core/me_runtime.h"
#include "core/me_sp01.h"
#include "core/world.h"
#include "vita/pc_post_math.h"

namespace amr::me {

// Grade of the PC game at each camera, read from the volumes of the zone, and the fog of its levels.
struct Grade : MePostSettings {
    MeHeightFog fog;
    Grade(const MePostSettings& s, const MeHeightFog& f = {}) : MePostSettings(s), fog(f) {}
};
template<class View> std::vector<Grade> grades(const std::string& data, const std::string& plain, const std::string& chapter,
                                               const std::vector<View>& views, size_t first, size_t last) {
    const auto fail = [](const std::string& why) { throw std::runtime_error(why); };
    // The tutorial is no chapter of the story: the settings of its persistent map, without the volumes.
    if (chapter == "tutorial") {
        MeRuntime rt;
        if (!rt.boot(data, "INT", [](const std::string&) {}, MeRuntime::Use::OfflineCook)) fail("tutorial: no boot");
        MePost post;
        std::string why;
        if (!read_me_post(rt.linker, "Tutorial_p", post, why)) fail(why);
        return std::vector<Grade>(last - first, Grade(post));
    }
    const auto* spec = campaign::chapter_for_id(chapter);
    if (!spec) fail("unknown chapter " + chapter);
    const auto& levels = spec->zones.at(std::stoul(views[first].zone.substr(1)));
    MeRuntime rt;
    // Per-zone installs keep plain under E<n>. An offline chapter cook
    // shares one plain directory across all zones.
    const auto local = std::filesystem::path(plain) / views[first].zone / "plain";
    const auto packages = std::filesystem::is_directory(local) ? local : std::filesystem::path(plain) / "plain";
    sp01::boot(rt, data, packages.string(), levels, "INT");
    MePost post;
    std::string why;
    if (!read_me_post(rt.linker, spec->persistent, post, why)) fail(why);
    World world(rt.linker, *rt.vm);
    if (!world.adopt_levels(levels, &why)) fail(why);
    world.capture_volume_model_bounds(world.actors());
    MePostVolumeEvaluator at;
    at.reset(post);
    std::vector<Grade> out;
    for (size_t i = first; i < last; ++i) {
        for (int n = 0; n < 2; ++n) at.update_camera(views[i].eye[0], views[i].eye[1], views[i].eye[2], 1000);
        out.emplace_back(at.settings(), at.fog());
    }
    return out;
}

// `linear`: the light of the scene. `exposure`: that of the capture.
inline void graded(const MePostSettings& s, const float linear[3], float exposure, float gamma, float out[3]) {
    float x[3];
    for (int k = 0; k < 3; ++k) x[k] = std::max(0.f, linear[k]) * exposure;
    vita::me_grade(s, x, out, gamma);
}

}  // namespace amr::me
