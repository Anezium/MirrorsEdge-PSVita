// What a guard does with his body: the file is included with other names for what the case answers.
#include "core/me_navigation.h"
#include "core/animtree.h"
#include "core/world.h"
#include "core/me_sp01.h"
#include "host.h"

namespace amr {
void noted_search(World& w, Object* controller);  // the search of a node: only the width he has then counts
struct GivenBody {
    bool bone_transform(Name, int, Vec3* at, void*) {
        auto& b = *pcbench::current;
        *at = {b.number("bone+0"), b.number("bone+4"), b.number("bone+8")};
        return true;
    }
};
inline GivenBody* given_body(World&, Object*) { static GivenBody body; return &body; }
}
#define me_find_bot_anchor noted_search
#define animtree_runtime given_body
#define call_with_object(object, name, argument, text) event(object, text)  // the script behind an event does not run
#include "core/me_sp01.cpp"
#undef call_with_object
#undef me_find_bot_anchor
#undef animtree_runtime

void amr::noted_search(World& w, Object*) {
    pcbench::current->event("search");
    if (pcbench::current->objects.count("cylinder"))
        pcbench::current->number("width") = w.get_float(pcbench::current->object("cylinder"), "CollisionRadius");
}

namespace {
const pcbench::Register focus("bot_focus", [](pcbench::Bench& b) {
    return [&b] { amr::sp01::tick_bot_focus(b.world, b.object("self")); };
});
}  // namespace
