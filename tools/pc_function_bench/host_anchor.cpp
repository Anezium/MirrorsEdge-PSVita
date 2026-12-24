// The search of a node, by the master of a shield wall. The search itself is answered: only the width he has then counts.
#include "core/me_navigation.h"

namespace amr { void noted_search(World& w, Object* controller); }
#define me_find_bot_anchor noted_search
#include "core/me_sp01.cpp"
#undef me_find_bot_anchor
#include "host.h"

void amr::noted_search(World& w, Object*) {
    pcbench::current->event("search");
    if (pcbench::current->objects.count("cylinder"))
        pcbench::current->number("width") = w.get_float(pcbench::current->object("cylinder"), "CollisionRadius");
}

namespace {
using namespace amr;
using namespace amr::sp01;
using pcbench::Bench;

// The clip that a slot of the body can play: child 1 of the slot.
void give_clip(Bench& b, Object* slot, Object* clip) {
    auto* p = b.world.prop_of(slot, "Children");
    auto& children = *reinterpret_cast<ScriptArray*>(slot->props + p->offset);
    const int stride = prop_element_stride(prop_inner(p));
    if (children.num != 2) array_resize(children, 2, stride);
    auto* anim = struct_field(prop_struct_type(prop_inner(p)), "Anim", PropKind::Object);
    std::memcpy(static_cast<uint8_t*>(children.data) + stride + anim->offset, &clip, sizeof clip);
}
const pcbench::Register legs("bot_legs", [](Bench& b) {
    return [&b] {
        give_clip(b, b.object("slot"), b.object("clip"));
        tick_bot_legs(b.world, b.object("pawn"));
    };
});
// The names of the case are numbers. Ours need the true ones.
const pcbench::Register crouch("busy_crouching", [](Bench& b) {
    return [&b] {
        for (const char* n : {"1", "3"}) {
            auto* clip = b.object(std::string("clip") + n);
            const uint32_t which = b.loose(std::string("name") + n);
            Name name = names().make(which == 0x1020 ? "CrouchIntoStand" : which == 0x1021 ? "StandIntoCrouch" : "Walk");
            name.number += int32_t(b.loose(std::string("number") + n));
            auto* p = b.world.prop_of(clip, "AnimSeqName");
            std::memcpy(clip->props + p->offset, &name, sizeof name);
            give_clip(b, b.object(std::string("slot") + n), clip);
        }
        b.loose("ret") = busy_crouching(b.world, b.object("pawn"));
    };
});
}  // namespace
