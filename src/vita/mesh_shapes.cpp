#include "vita/mesh_shapes.h"

#include <algorithm>

namespace amr::vita {
namespace {
float component(uint8_t b) { return float(b) * (1.f / 127.5f) - 1.f; }
}  // namespace

bool MeshShapes::add(const AliceMesh& mesh, const MorphShape& shape, std::string* error) {
    const bool lines = !mesh.lines.empty();
    if (shape.base_vertices != mesh.vertices.size() ||
        (lines ? mesh.lines.size() != mesh.vertices.size() : mesh.bind_normals.size() != 4 * mesh.vertices.size() ||
                                                              mesh.skin_stream.size() != mesh.vertices.size())) {
        if (error) *error = "a shape of another mesh: " + names().str(shape.name);
        return false;
    }
    auto& added = shapes_.emplace_back();
    added.name = shape.name;
    added.moves.reserve(shape.deltas.size());
    for (const auto& d : shape.deltas) {
        auto row = std::find_if(rows_.begin(), rows_.end(), [&](const Row& r) { return r.vertex == d.vertex; });
        if (row == rows_.end()) {
            Row bind{};
            bind.vertex = d.vertex;
            bind.position = mesh.vertices[d.vertex].pos;
            std::copy_n(lines ? mesh.lines[d.vertex].normal : &mesh.bind_normals[4 * size_t(d.vertex)], 3, bind.normal);
            row = rows_.insert(rows_.end(), bind);
        }
        // The PC packs "no change" as 128, which is 1/255 of a unit.
        added.moves.push_back({uint32_t(row - rows_.begin()), d.position,
                               {component(d.normal[0]), component(d.normal[1]), component(d.normal[2])}});
    }
    return true;
}

void MeshShapes::apply(AliceMesh& mesh, const std::vector<ActiveMorph>& active) {
    bool changed = false;
    for (auto& s : shapes_) {
        s.next = 0.f;
        for (const auto& a : active)
            if (a.name == s.name) s.next += a.weight;
        changed = changed || s.next != s.weight;
    }
    if (!changed) return;
    ++counts_.applied;
    const auto touched = [](const Shape& s) { return s.weight != 0.f || s.next != 0.f; };
    for (const auto& s : shapes_) {
        if (!touched(s)) continue;
        for (const auto& m : s.moves) {
            auto& r = rows_[m.row];
            r.at = r.position;
            r.to = {component(r.normal[0]), component(r.normal[1]), component(r.normal[2])};
        }
    }
    for (const auto& s : shapes_) {
        if (s.next == 0.f) continue;
        for (const auto& m : s.moves) {
            auto& r = rows_[m.row];
            const float w = s.next;
            r.at = {r.at.x + m.position.x * w, r.at.y + m.position.y * w, r.at.z + m.position.z * w};
            r.to = {r.to.x + m.normal.x * w, r.to.y + m.normal.y * w, r.to.z + m.normal.z * w};
        }
    }
    for (auto& s : shapes_) {
        const bool write = touched(s), bind = s.next == 0.f;
        s.weight = s.next;
        if (!write) continue;
        counts_.most = std::max(counts_.most, s.weight);
        counts_.vertices += s.moves.size();
        for (const auto& m : s.moves) {
            const auto& r = rows_[m.row];
            uint8_t n[3] = {r.normal[0], r.normal[1], r.normal[2]};
            // A vertex that only a shape that went off has moved gets its own bytes back.
            const Vec3 b{component(n[0]), component(n[1]), component(n[2])};
            if (!bind || r.to.x != b.x || r.to.y != b.y || r.to.z != b.z) alice_pack_normal(r.to.x, r.to.y, r.to.z, n, n + 1, n + 2);
            if (!mesh.lines.empty()) {
                auto& v = mesh.lines[r.vertex];
                v.x = r.at.x, v.y = r.at.y, v.z = r.at.z;
                std::copy_n(n, 3, v.normal);
            } else {
                mesh.skin_stream[r.vertex].pos = r.at;
                std::copy_n(n, 3, &mesh.bind_normals[4 * size_t(r.vertex)]);
            }
        }
    }
}

}  // namespace amr::vita
