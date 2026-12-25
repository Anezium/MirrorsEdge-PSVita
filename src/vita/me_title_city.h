// The map behind the main menu, drawn as a scene (docs/engine/format-backdrop-map.md). Only the title has one: everything it
// takes goes back with its renderer, before a chapter loads.
#pragma once

#include <memory>
#include <string>

#include "core/me_post.h"
#include "vita/me_scene_material.h"
#include "vita/render.h"
#include "vita/scene_file.h"

namespace amr {
class MeTitle;
}

namespace amr::vita {

class TitleCity {
public:
    // `scene`: the cooked map without its extension, its textures beside it. Reads it and the light of the packages of `title`.
    bool read(const std::string& scene, MeTitle& title, std::string& why);
    // Starts `renderer` with it, over the loading picture. False: the caller ends this renderer and takes one without a scene.
    bool open(Renderer& renderer, LoadingFrame& loading, LogFn log, std::string& why);
    // In place of Renderer::present_me_hud_frame. The camera and the moving objects are those of the title.
    void draw(Renderer& renderer, MeTitle& title);

private:
    std::string path_, folder_;
    SceneData scene_;
    MePost post_;
    std::unique_ptr<SceneBindingPlan> movers_;
    std::unique_ptr<MeMaterialStates> looks_;  // the building of the chosen chapter is red
    Camera camera_;
    float low_[3] = {}, high_[3] = {};
    bool seen_ = false;
};

}  // namespace amr::vita
