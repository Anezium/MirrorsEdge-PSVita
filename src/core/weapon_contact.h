#pragma once

#include <cstdint>
#include <vector>

#include "vm.h"

namespace amr {
struct Object;
class Vm;
class World;

struct MeleeBounds {
    Vec3 min{}, max{};
    bool valid = false;
    void include(Vec3 point);
};
MeleeBounds physics_asset_pose_bounds(World& world, Object* mesh, Object* asset);
Object* physics_asset_first_body_material(Object* asset);
bool weapon_melee_bounds(World& world, Object* mesh_owner, Object* mesh, Object* asset,
                         std::vector<MeleeBounds>& out, Object* attached_pawn = nullptr);

// Returns true for the native melee notify class, which has no cooked Notify
// body to dispatch at the ordinary AnimNotify script entry point.
bool weapon_melee_notify(World& world, Object* pawn, Object* notify);
// AliceAnimNotify_ComboInputAcceptStart / ComboInputAcceptFinish /
// ComboBlendingStart (SPEC-W1-vorpal-combo-notifies): one event on the
// owner pawn's Weapon, or with bAffectDodge on its AlicePlayerController.
// Returns whether the notify was one of these.
bool alice_combo_notify(World& world, Object* owner, Object* notify);
// AliceAnimNotify_AllowFacingTarget: copies the notify's flag to the Alice
// pawn's bAllowFacingTargetInSpeicalMove; no rotation happens here.
bool alice_allow_facing_notify(World& world, Object* owner, Object* notify);
void weapon_melee_tick(World& world, Object* weapon, float dt = 0.f);
void register_weapon_melee_natives(Vm& vm);
bool weapon_melee_damage(World& world, Object* weapon, Object* owner, Object* target,
                         bool npc_attack, int32_t* damage);
}  // namespace amr
