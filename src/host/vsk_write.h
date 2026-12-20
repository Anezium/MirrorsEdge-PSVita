// Writers for the Vita character files (`docs/SKELETAL.md`, "Vita files").
//
// `amr_skel` (Alice) and `amr_npc` (the level's skeletal actors) share these so
// the VSK1/VAN1 layouts have a single implementation. Values are little-endian.
#pragma once

#include <string>
#include <vector>

#include "core/anim.h"
#include "core/skelmesh.h"

namespace amr {

// One row of the VSK1 material table: the cooked material name (diagnostics),
// the diffuse texture base name (the Vita looks for "<name>.vtex"), and the
// render state the file carries.
struct VitaMeshMaterial {
    std::string name;
    std::string texture;
    bool two_sided = false;
    bool masked = false;
    bool translucent = false;
    uint32_t surface_flags = 0;
};

// Writes `mesh` and `materials` as VSK1. `materials` is indexed like
// `SkelMesh::sections::material_index`.
bool write_vita_mesh(const SkelMesh& mesh, const std::vector<VitaMeshMaterial>& materials,
                     const std::string& path, std::string* error);

// Writes one AnimSequence from `set` as VAN1, mapping its tracks to `mesh`'s
// skeleton by bone name.
bool write_vita_anim(const SkelMesh& mesh, const AnimSet& set, const AnimSequence& sequence,
                     const std::string& path, std::string* error);

}  // namespace amr
