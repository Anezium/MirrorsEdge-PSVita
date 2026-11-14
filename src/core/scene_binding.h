// Bounded world-to-render binding for the Doctor_Ins door. No SDK dependency.
#pragma once
#include <string>
#include <vector>
namespace amr {
class Linker; class World; class StreamingState; struct Object;
struct SceneBinding {
    std::string actor, component, level;
    float baked_actor[16] = {};
};
struct SceneBindingState {
    float delta[16] = {};
    bool visible = false;
    bool resolved = false;
};
const char* scene_door_path();
bool scene_binding_target(Object* component);
bool capture_scene_binding(Object* component, SceneBinding* out);
// Column-major affine matrices, UE centimetres and Z up. Supports actor TRS;
// component local pose stays baked. Singular or non-finite inputs fail closed.
bool scene_binding_delta(const float baked[16], const float live[16], float delta[16]);
void scene_matrix_multiply(const float a[16], const float b[16], float out[16]);
// Call on every rendered frame, after world/streaming updates, even if no VM tick.
// Null streaming state explicitly means an initially adopted level only.
std::vector<SceneBindingState> sync_scene_bindings(const std::vector<SceneBinding>& bindings,
    World& world, const StreamingState* streaming);
}
