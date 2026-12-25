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
// Baked conversion keeps original half UV2 in the VSC; upload remaps to
// float32 at offsets 16/20 of the same 24-byte stream (normals are unused).
void irradiance_vertex_uv(const SceneVertex& v,float* u,float* w);
// Pass an rvalue after sidecar validation to reuse the source vertex buffer.
bool batch_irradiance_scene(SceneData input,SceneData* output,std::string* error, bool preserve_draws = false);
// Of vertices that went through batch_irradiance_scene: the place in the light map in 16 bits per axis, at offset 20, and
// before it `first`, the four bytes that this sets free. A level pack of version 4 holds such vertices. Vertex lights stay.
void small_light_place(SceneVertex& v, const void* first);
bool batch_lit_scene(const SceneData& input, SceneData* output,
                     std::vector<SceneLightScale>* scales, std::string* error);
}}
