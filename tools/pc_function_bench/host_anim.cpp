// The nodes of the animation trees. The file is included, not linked, to reach its local functions.
#include "core/animtree.cpp"

#include "host.h"

using namespace amr;
using pcbench::Bench;

namespace {
// A tree of one node, with the fields that AnimTreeRuntime binds for the owner of a tree.
struct OneNode {
    Bench& b;
    AnimTreeRuntime::Impl im;
    AnimTreeRuntime::Impl::TickProps fields;

    OneNode(Bench& bench, SelectorKind kind, int children) : b(bench), fields(bench.object("self")) {
        im.world = &b.world;
        im.owner = b.object("pawn");
        im.nodes = {b.object("self")};
        im.children.resize(1);
        im.children[0].resize(size_t(children));
        im.selector_kinds = {kind};
        im.node_props.resize(1);
        im.node_props[0].tick = &fields;
        im.blends.resize(1);
        im.has_blend = {1};
        im.blends[0].reset(children, 0);
        im.owner_moves = prop(im.owner, "Moves");
        im.owner_weapon = prop(im.owner, "MyWeapon");
        im.owner_controller = prop(im.owner, "myController");
        im.pawn_controller = prop(im.owner, "Controller");
        im.owner_anim_controller = prop(im.owner, "myAnimationController");
        im.owner_forward = prop(im.owner, "bGoingForward");
        im.old_movement = prop(im.owner, "OldMovementState");
        im.walking_state = prop(im.owner, "CurrentWalkingState");
        im.weapon_state = prop(im.owner, "WeaponAnimState");
        im.against_wall = prop(im.owner, "AgainstWallState");
        im.dying_from_cover = prop(im.owner, "bDyingFromCover");
    }
};

const pcbench::Register scale("scale_play_rate", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b, SelectorKind::Script, 0);
    return [&b, tree] {
        const bool owned = tree->fields.pawn.read(b.object("self"), nullptr) != nullptr;
        b.number("ret") = me_td_scale_rate(&tree->im, b.object("self"), owned ? b.object("pawn") : nullptr, tree->fields);
    };
});

const pcbench::Register movement("movement_child", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b, SelectorKind::TdMovement, 5);
    return [&b, tree] {
        // As in update_owner_state.
        tree->im.movement = b.world.get_byte(b.object("pawn"), "AnimationMovementState");
        if (!tree->im.movement) tree->im.movement = b.world.get_byte(b.object("pawn"), "MovementState");
        b.loose("ret") = uint32_t(td_child(&tree->im, 0));
    };
});

const pcbench::Register active("set_active_move", [](Bench& b) {
    auto tree = std::make_shared<OneNode>(b, SelectorKind::Script, 5);
    return [&b, tree] {
        auto& blend = tree->im.blends[0];
        auto* node = b.object("self");
        const auto& f = tree->fields;
        blend.reset(5, int(b.loose("self.ActiveChildIndex")));
        blend.target = read_int(node, f.active_child);
        blend.blend_left = blend.blend_time = read_float(node, f.blend_left);
        const int before = read_int(node, f.active_child);
        set_td_active(&tree->im, 0, int(b.loose("child")));
        me_sync_blend_targets(node, blend, f.targets);
        write_float(node, f.blend_left, blend.blend_left);
        b.loose("ret") = read_int(node, f.active_child) != before;
    };
});

// The arms of Faith in first person: which one follows the view, how much, and where to.
struct Arms {
    AnimTreeRuntime::Impl im;
    explicit Arms(Bench& b) {
        auto* pawn = b.object("pawn");
        im.world = &b.world;
        im.owner = pawn;
        im.owner_moves = prop(pawn, "Moves");
        im.owner_weapon = prop(pawn, "MyWeapon");
        im.walking_state = prop(pawn, "CurrentWalkingState");
        im.weapon_state = prop(pawn, "WeaponAnimState");
        im.against_wall = prop(pawn, "AgainstWallState");
    }
};
const pcbench::Register aim_mode("aim_mode", [](Bench& b) {
    auto arms = std::make_shared<Arms>(b);
    return [&b, arms] { b.loose("ret") = uint32_t(b.loose("looks") ? td_view_mode(&arms->im) : td_aim_mode(&arms->im, false)); };
});
const pcbench::Register arm_strength("arm_strength", [](Bench& b) {
    auto arms = std::make_shared<Arms>(b);
    auto& fields = arms->im.control_fields;
    auto* control = b.object("self");
    fields.strength = prop(control, "ControlStrength");
    fields.target = prop(control, "StrengthTarget");
    fields.left = prop(control, "BlendTimeToGo");
    return [&b, arms, control] {
        arms->im.arm_controls = {{control, 1, b.world.get_byte(control, "AimingType") == 2}};
        tick_arms(&arms->im, b.number("dt"));
    };
});
const pcbench::Register arm_way("arm_way", [](Bench& b) {
    return [&b] {
        const auto order = arm_order(b.world, b.object("pawn"), b.object("view"));
        auto* control = b.object("self");
        auto turn = b.world.get_rot(control, "BoneRotation");
        turn.pitch = order.turn.pitch, turn.roll = order.turn.roll;
        b.world.set_rot(control, "BoneRotation", turn);
        b.world.set_vec(control, "BoneTranslation", order.reach);
    };
});
}  // namespace
