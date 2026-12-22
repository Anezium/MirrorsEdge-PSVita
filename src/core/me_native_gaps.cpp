// The native tick and move overrides of the PC executable (GOG 41238) that are missing here. The
// list comes from its virtual tables: every actor class that overrides AActor::Tick, TickSpecial,
// performPhysics or APawn::moveToward, less what this runtime implements. Remove a row with the
// commit that implements it.
#include "me_native_gaps.h"

#include "world.h"

#include <cstdio>
#include <iterator>
#include <string>

namespace amr {
namespace {
struct Gap {
    const char* cls;
    const char* function;
    unsigned address;
    const char* effect;
};

constexpr Gap kTicks[] = {
    {"Vehicle", "TickSpecial", 0x00B52D80, "the move timer of a vehicle without physics"},
    {"TdVehicle_Helicopter", "TickSpecial", 0x0122FB80, "the flight"},
    {"TdAI_HeliController", "Tick", 0x012300D0, "seeing and losing the player"},
    {"TdAIManager", "Tick", 0x01248110, "grenades and the slower turns near a melee"},
    {"TdAIVoiceOverManager", "TickSpecial", 0x012491C0, "the queue of the policemen's voice lines"},
    {"TdBotPawn", "TickSpecial", 0x01233B30, "the leg yaw and the root of a turn animation"},
    {"TdWeapon", "TickSpecial", 0x0120C990, "delayed impact effects"},
    {"TdDirectionalFlareEmitter", "TickSpecial", 0x011B3270, "the brightness of the flare"},
    {"TdGhostManager", "Tick", 0x011BC890, "the recording of a time trial ghost"},
    {"InterpActor", "TickSpecial", 0x00E3C010, "MoverFinished for a waiting controller"},
    {"SkeletalMeshActor", "TickSpecial", 0x00D255D0, "the position of a moving object of interest"},
    {"KActor", "TickSpecial", 0x00EA0C10, "the position of a moving object of interest"},
    {"EmitterPool", "TickSpecial", 0x00B542B0, "emitters that follow an actor"},
    {"DecalManager", "TickSpecial", 0x00FC3940, "the lifetime of decals"},
    {"DynamicAnchor", "TickSpecial", 0x00FB1DA0, "the end of an unused anchor"},
    {"PortalTeleporter", "TickSpecial", 0x00F9A9D0, "sight through the portal"},
    {"CrowdAgent", "performPhysics", 0x00FC0240, "the walk of a crowd member"},
    {"RB_Thruster", "Tick", 0x00EA0DF0, "the thrust on a rigid body"},
    {"RB_RadialForceActor", "TickSpecial", 0x00EA7360, "the force on rigid bodies"},
    {"RB_CylindricalForceActor", "TickSpecial", 0x00EA8250, "the force on rigid bodies"},
};
constexpr Gap kMoves[] = {
    {"TdVehicle_Helicopter", "moveToward", 0x0122F8A0, "the route through the air nodes"},
    {"Vehicle", "moveToward", 0x01025A40, "the steering of a vehicle"},
};

std::string name_of(const Class* cls) { return names().str(cls->name); }

void note(World& w, const Gap& gap, const std::string& seen) {
    char address[16];
    std::snprintf(address, sizeof address, "%08X", gap.address);
    w.note_native_gap(std::string(gap.cls) + "." + gap.function, "PC " + std::string(address) + ", " + gap.effect, seen);
}
}  // namespace

void me_note_tick_gaps(World& w, const Class* cls) {
    const auto seen = name_of(cls);
    for (auto* base = cls; base; base = base->super_class()) {
        const auto name = name_of(base);
        for (const auto& gap : kTicks)
            if (name == gap.cls) note(w, gap, seen);
    }
    // A vehicle starts as a rigid body and its script can choose another mode before the first tick.
    if (cls->cdo && !cls->cdo->is_a(w.pawn_class())) me_note_physics_gap(w, cls->cdo, w.get_byte(cls->cdo, "Physics"));
}

void me_note_move_gap(World& w, const Class* cls) {
    const auto seen = name_of(cls);
    for (auto* base = cls; base; base = base->super_class()) {
        const auto name = name_of(base);
        for (const auto& gap : kMoves)
            if (name == gap.cls) return note(w, gap, seen);
    }
    w.note_native_gap(seen + ".moveToward", "PC address unknown, moved in a straight line", seen);
}

void me_note_physics_gap(World& w, const Object* actor, int physics) {
    // A pawn has its own integrators, and Matinee drives PHYS_Interpolating.
    static constexpr struct { int mode; const char* name; unsigned address; } modes[] = {
        {2, "PHYS_Falling", 0x00EFE430}, {5, "PHYS_Rotating", 0x00EFABB0}, {6, "PHYS_Projectile", 0x00F01C50},
        {8, "PHYS_Spider", 0x00EFABB0}, {10, "PHYS_RigidBody", 0x00EA3E60}, {11, "PHYS_SoftBody", 0x00EFABB0},
    };
    if (!actor || (actor->is_a(w.pawn_class()) &&
                   !(physics == 10 && actor->is_a(w.linker().find_class("Engine.Vehicle"))))) return;
    for (const auto& mode : modes)
        if (mode.mode == physics) note(w, {name_of(actor->cls).c_str(), mode.name, mode.address, "its movement"},
                                       name_of(actor->cls));
}
}  // namespace amr
