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
