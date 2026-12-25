#pragma once
// What the actions of a level can create: the one list for the cooks and their checks.
#include <vector>

#include "linker.h"
#include "particle_source.h"

namespace amr {

struct MeLevelFactory {
    Object* action = nullptr;   // the SeqAct_ActorFactory
    Object* factory = nullptr;  // its Factory, an ActorFactory of any kind
    Object* mesh = nullptr;     // that the factory itself names, skeletal or static. None for a bot: see td_factory_template
};

// Every action of one package that has a factory, in the order of the package.
inline std::vector<MeLevelFactory> me_level_factories(const Linker& lk, size_t package) {
    std::vector<MeLevelFactory> out;
    for (auto* action : lk.package_exports(package)) {
        if (!action || !action->props || (action->flags & (RF_ClassDefaultObject | RF_ArchetypeObject)) || !apt::is_a(action, "SeqAct_ActorFactory")) continue;
        auto* factory = apt::property(action, "Factory").object();
        if (!factory) continue;
        auto* mesh = apt::property(factory, "SkeletalMesh").object();
        if (!mesh) mesh = apt::property(factory, "StaticMesh").object();
        out.push_back({action, factory, mesh});
    }
    return out;
}

}  // namespace amr
