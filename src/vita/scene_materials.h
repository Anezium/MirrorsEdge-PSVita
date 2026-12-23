#pragma once
// The materials of the scene on screen, and what each of them shows now.

#include <algorithm>
#include <cstdint>
#include <string>
#include <vector>

#include "vita/scene_file.h"

namespace amr::vita {

// Both ways to put a scene on screen (a whole zone, or streamed levels) replace the materials with
// reset(). The table of looks has no other owner, so it cannot stay behind the materials.
class SceneMaterials {
public:
    void reset(const std::vector<SceneMaterial>& materials) {
        all_ = materials;
        look_.resize(all_.size());
        for (size_t i = 0; i < look_.size(); ++i) look_[i] = int(i);
    }
    size_t size() const { return all_.size(); }
    SceneMaterial& operator[](size_t i) { return all_[i]; }
    const SceneMaterial& operator[](size_t i) const { return all_[i]; }
    template<class Test> bool any(Test test) const { return std::any_of(all_.begin(), all_.end(), test); }

    // Draws with `material` show the material `look` instead.
    void show(size_t material, size_t look) {
        if (material < look_.size() && look < look_.size()) look_[material] = int(look);
    }
    // The material that a draw shows, -1 when the scene does not have it.
    int shown(int material) const {
        return material >= 0 && size_t(material) < look_.size() ? look_[size_t(material)] : -1;
    }

private:
    std::vector<SceneMaterial> all_;
    std::vector<int> look_;
};

// Counts the visible draws that cannot look as cooked. Both counts are zero in a right picture.
struct SceneMaterialAudit {
    uint64_t frames = 0, draws = 0, no_material = 0, no_texture = 0;
    std::string first;  // the first draw that lacks something

    // `slot` is the base texture in memory, -1 when there is none. Returns true for the first lack.
    bool draw(const SceneMaterial* material, int slot, int index) {
        ++draws;
        if (material && (material->texture_index < 0 || slot >= 0)) return false;
        ++(material ? no_texture : no_material);
        if (!first.empty()) return false;
        first = material ? material->name : "material " + std::to_string(index);
        return true;
    }
    bool lacks() const { return no_material || no_texture; }
};

}  // namespace amr::vita
