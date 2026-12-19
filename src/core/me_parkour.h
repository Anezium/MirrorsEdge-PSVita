#pragma once

#include <cstdint>
#include <functional>
#include <unordered_map>
#include <vector>

#include "anim.h"
#include "me_ladder.h"

namespace amr {
class MeWorld;
class Vm;
class World;
struct Object;
struct PadSample;

float me_pawn_gravity_z(World& world, Object* pawn);
bool me_jump_at_wall(World& world, Object* pawn);
float me_slide_friction(World& world, Object* pawn);
void me_offset_mesh_xy(World& world, Object* pawn, Vec3 offset, bool world_space);

// ME-only mask; L2 and R2 are logical triggers, not physical Vita key codes.
enum MeButton : uint32_t {
    MeCross = 1 << 0, MeSquare = 1 << 1, MeCircle = 1 << 2, MeTriangle = 1 << 3,
    MeL1 = 1 << 4, MeR1 = 1 << 5, MeL2 = 1 << 6, MeR2 = 1 << 7, MeStart = 1 << 8
};

// Velocity for TdMove's precise flying (0) and arcing (2) vault legs.
Vec3 me_vault_velocity(Vec3 remaining, float speed, float vertical, float gravity,
                       float dt, bool arc);

// TdMovementVolume uses segment units for projection, normalized time for slope.
float me_closest_spline_point(const Vec3* points, int count, Vec3 pos, Vec3& closest, int hint = 0);

class MeParkourInput {
public:
    MeParkourInput() = default;
    // Retain the parkour root tracks before MeWorld::prepare releases package bytes.
    explicit MeParkourInput(Linker& linker);
    void update(uint32_t buttons, const std::function<void(const char*)>& send);
    bool tick(MeWorld& session, const PadSample& sample);

private:
    void apply_root_motion(World& w, Object* pawn);
    void check_traversal(MeWorld& session, Object* pawn, float dt);
    bool check_ledgewalk(World& w, Object* pawn, Vec3 pos, Vec3 extent, float dt);
    bool check_swing(World& w, Object* pawn, uint8_t state, float dt);
    void check_checkpoints(MeWorld& session, Object* pawn);
    struct CheckpointBrush {
        Object* volume;
        Object* brush;
        bool inside;
        bool release_contact = false;
    };
    std::vector<CheckpointBrush> checkpoints_;
    Object* checkpoint_pawn_ = nullptr;
    uint8_t challenge_ = 0;
    MeLadders ladders_;
    std::vector<Object*> swing_volumes_;
    Object* swing_pawn_ = nullptr;
    Object* swing_contact_ = nullptr;
    Object* beam_ = nullptr;
    Object* zip_ = nullptr;
    struct LedgeVolume {
        Object* actor;
        Vec3 center, extent;
        bool on_contact;
    };
    std::vector<LedgeVolume> ledges_;
    Object* ledge_pawn_ = nullptr;
    Object* ledge_contact_ = nullptr;
    bool volumes_ready_ = false;
    struct Clip {
        AnimTrack root;
        float length;
    };
    std::unordered_map<Object*, Clip> roots_;
    Object* last_clip_ = nullptr;
    float last_time_ = 0;
    uint32_t held_ = 0;
};

void register_me_parkour_natives(World& world, Vm& vm);
}  // namespace amr
