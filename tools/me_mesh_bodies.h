#pragma once
// The bodies that Kismet can give to the actors of a level: SeqAct_SetStaticMesh, most of them behind a
// SeqAct_RandomSwitch. The scene cook adds each one once, and the live scene shows it for every actor that wears it.
#include <algorithm>
#include <vector>

#include "core/linker.h"
#include "core/me_placement.h"
#include "core/particle_source.h"
#include "core/props.h"

namespace amr::me {

// The placed actors that an op of this class names, in the order of its links.
inline std::vector<Object*> kismet_targets(Object* op, const char* kind) {
    std::vector<Object*> out;
    if (!op || !op->cls || !op->props || (op->flags & RF_ArchetypeObject) || !apt::is_a(op, kind))
        return out;
    const auto links = apt::property(op, "VariableLinks");
    for (int i = 0; i < links.array().num; ++i) {
        const auto variables = links.element(i).field("LinkedVariables");
        for (int j = 0; j < variables.array().num; ++j) {
            auto* actor = apt::property(variables.element(j).object(), "ObjValue").object();
            if (me_placed_actor(actor) && std::find(out.begin(), out.end(), actor) == out.end()) out.push_back(actor);
        }
    }
    return out;
}
inline std::vector<Object*> mesh_targets(Object* op) { return kismet_targets(op, "SeqAct_SetStaticMesh"); }

}  // namespace amr::me
