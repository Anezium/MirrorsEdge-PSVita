// Render-only batching. The VSC stays lossless v3; draw constants become a
// second vertex stream at upload, so components sharing atlas pages can batch.
#pragma once
#include "vita/scene_file.h"
namespace amr { namespace vita {
struct SceneLightScale {
    float color[3] = {1,1,1};
    float direction[3] = {1.0f/3,1.0f/3,1.0f/3};
};
// Retains blended draw boundaries/order and binding ownership; never crosses
// an atlas/material/state boundary or the uint16 local-index vertex limit.
bool batch_lit_scene(const SceneData& input, SceneData* output,
                     std::vector<SceneLightScale>* scales, std::string* error);
}}
