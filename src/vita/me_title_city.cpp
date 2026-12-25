#include "vita/me_title_city.h"

#include <algorithm>
#include <cmath>
#include <new>
#include <utility>

#include "core/me_title.h"
#include "core/me_world.h"
#include "core/player.h"
#include "core/world.h"

namespace amr::vita {

bool TitleCity::read(const std::string& scene, MeTitle& title, std::string& why) try {
    path_ = scene + ".vsc";
    const auto slash = scene.rfind('/');
    folder_ = scene.substr(0, slash);
    if (!load_scene_file(path_, &scene_, &why)) return false;
    auto& linker = title.runtime().linker;
    restore_me_opacity(scene_, linker);
    if (!read_me_post(linker, scene.substr(slash + 1), post_, why)) return false;
    movers_ = std::make_unique<SceneBindingPlan>(scene_.bindings);
    looks_ = std::make_unique<MeMaterialStates>(scene_);
    std::copy_n(scene_.bounds_min, 3, low_);
    std::copy_n(scene_.bounds_max, 3, high_);
    return true;
} catch (const std::bad_alloc&) {
    why = "no memory for the scene";
    return false;
}

bool TitleCity::open(Renderer& renderer, LoadingFrame& loading, LogFn log, std::string& why) try {
    SceneLodOptions lod;
    lod.enabled = lod.index16 = lod.index_cdram = lod.vertex_cdram = true;
    renderer.set_me_post(post_);
    renderer.set_presentation(true, 3, 1u);
    const bool ok = renderer.init(960, 544, log, &loading) && renderer.configure_lod(lod, path_, scene_) &&
                    renderer.upload_scene(std::move(scene_), folder_, log);
    scene_ = {};
    if (!ok) why = renderer.error();
    return ok;
} catch (const std::bad_alloc&) {
    scene_ = {};
    why = "no memory for the upload";
    return false;
}

void TitleCity::draw(Renderer& renderer, MeTitle& title) {
    PlayerCameraPOV view;
    if (title.camera(view)) {
        camera_set_view(camera_, view.location, view.rotation, view.fov, 960.f / 544.f);
        // The far corner of the map: nothing of it is cut away.
        const float at[3] = {camera_.x, camera_.y, camera_.z};
        float far2 = 0.f;
        for (int i = 0; i < 3; ++i) {
            const float side = std::max(std::fabs(low_[i] - at[i]), std::fabs(high_[i] - at[i]));
            far2 += side * side;
        }
        camera_.zfar = std::max(std::sqrt(far2), camera_.znear * 2.f);
        seen_ = true;
    }
    if (!seen_) return renderer.present_me_hud_frame();
    if (const auto* state = title.world().vm().me_state)
        looks_->capture(state->material_params, title.world().get_float(title.world().world_info(), "TimeSeconds"),
                        [&](size_t material, size_t look) { renderer.set_material_look(material, look); });
    renderer.select_me_post(camera_);
    renderer.apply_scene_snapshot(movers_->sync(title.world(), nullptr));
    renderer.draw_frame(camera_, nullptr);
}

}  // namespace amr::vita
