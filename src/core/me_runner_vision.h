#pragma once

#include <cstdint>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "vm.h"

namespace amr {
class World;

// The cooked actions own the target, duration and fade speeds. The native
// part of TdLOIAddOnObject ticks proximity, groups and the material scalar.
class MeRunnerVision {
public:
    void start(World& w, Object* controller);
    void level_added() { dirty_ = true; }
    void remove(const std::unordered_set<Object*>& removed);
    void update(World& w, float dt);

    void add_group_member(Name group, Object* addon);
    void activate_group(World& w, Name group);

    // Rebind after streaming. Renderers copy values, never VM pointers.
    uint64_t revision() const { return revision_; }
    int find(const std::string& path) const;
    float strength(int index) const;

    struct Proximity {
        Vec3 center{}, direction{};
        float distance_squared = 0, angle = 0;
        bool xy = false;
        bool contains(Vec3 point) const;
    };

private:
    struct Entry {
        Object* actor = nullptr;
        Object* addon = nullptr;
        Proximity proximity;
        float strength = 0;
        bool no_delay = false, settled = false;
    };
    void refresh(World& w);
    Object* controller_ = nullptr;
    std::vector<Entry> entries_;
    std::unordered_map<std::string, int> slots_;
    std::unordered_map<uint64_t, std::vector<Object*>> groups_;
    uint64_t revision_ = 0;
    bool dirty_ = true;
};

void register_me_runner_vision(Vm& vm);

}  // namespace amr
