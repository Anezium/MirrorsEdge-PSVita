// World-to-render bindings for the console door and PC InterpActors.
#pragma once
#include <cstddef>
#include <string>
#include <vector>
#include "host_checks.h"
#include "names.h"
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

// Resolve every binding by its path after each new draw list and each change of the
// packages, as before. mover_bind_slow.flag on the console, ME_MOVER_BIND_SLOW on the host.
extern bool mover_bind_slow;

// Compiled against one immutable draw list. Retain slots and names. The
// packages may be detached between rendered frames, so the pointer of an actor
// is only compared with the actor list, never followed.
class SceneBindingPlan {
public:
    explicit SceneBindingPlan(const std::vector<SceneBinding>& bindings);
    // Another draw list for the same world. A binding that was there stays resolved.
    void replace(const std::vector<SceneBinding>& bindings);
    const std::vector<SceneBindingState>& sync(World& world, const StreamingState* streaming);

    // While character capture owns the property caches, only use bound
    // fields. On a miss the caller must join and run sync on the game thread.
    const std::vector<SceneBindingState>* sync_bound(World& world, const StreamingState* streaming);

    // ME_CHECK_MOVER_BIND=1: compare the last states with those of a search by path. Game thread only.
#if ME_HOST_CHECKS
    void check(World& world, const StreamingState* streaming) const;
#else
    void check(World&, const StreamingState*) const {}
#endif
    size_t questions() const { return questions_; }  // bindings searched by path so far

private:
    bool sync_impl(World& world, const StreamingState* streaming, bool bound_only);
    struct Flag {
        int32_t offset = 0;
        uint32_t mask = 0;
        bool get(const Object* o) const;
    };
    struct Target {
        // Layout is valid only for this class pair and linker revision.
        uint32_t actor_class = 0, component_class = 0;
        int32_t mesh = -1;
        int32_t location = 0, rotation = 0, scale = 0, scale3d = 0;
        Flag hidden, deleted, hidden_game;
        size_t level = size_t(-1);
        uint8_t transform[40] = {};
        bool valid = false;
        void bind(Object* actor, Object* component, const Target* like);
        void update(const SceneBinding& binding, Object* actor, Object* component,
                    const StreamingState* stream, SceneBindingState& state);
        size_t slot = 0;
        const Object* actor = nullptr;  // for comparison only
        std::vector<Name> component_path;
        uint64_t miss_revision = ~uint64_t(0);
    };
    std::vector<SceneBinding> bindings_;
    std::vector<Target> targets_;
    std::vector<SceneBindingState> states_;
    uint64_t revision_ = 0;
    uint32_t generation_ = 0;
    size_t questions_ = 0;
};
}
