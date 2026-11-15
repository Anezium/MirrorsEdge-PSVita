// Host cost of the character skin, positions only (the d7e5cd2 loop) against
// positions plus skinned normals, per real vertex, on the real character and
// NPC meshes. Also times the pose-derived normal rebuild the renderer used to
// run every 8th frame, which is what moved into the skin.
//
// Usage: amr_skin_cost [repeats]
//   AMR_ALICE_DIR  (default ../amr-data/vita-skel)
//   AMR_NPC_DIR    (default $AMR_PACKAGE_DIR/../vita-npc)
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "core/detmath.h"
#include "vita/alice_file.h"
#include "vita/npc_file.h"
#include "vita/npc_light.h"

using namespace amr;
using namespace amr::vita;

namespace {

std::string env(const char* name, const char* fallback) {
    const char* s = std::getenv(name);
    return s ? s : fallback;
}

// The d7e5cd2 loop, verbatim: positions and UVs, the normal word untouched.
void skin_positions_only(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         AliceDrawVertex* out, size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = out[i];
        d.u = v.u;
        d.v = v.v;
        int total = 0;
        for (int k = 0; k < 4; ++k) total += v.weight[k];
        if (total <= 0) {
            d.x = v.pos.x;
            d.y = v.pos.y;
            d.z = v.pos.z;
            continue;
        }
        const float scale = total == 255 ? 1.0f : 255.0f / float(total);
        float x = 0, y = 0, z = 0;
        for (int k = 0; k < 4; ++k) {
            const int w = v.weight[k];
            if (!w || v.bone[k] >= palette.size()) continue;
            const Mat4& m = palette[v.bone[k]];
            const float f = float(w) * scale / 255.0f;
            x += (m.m[0] * v.pos.x + m.m[4] * v.pos.y + m.m[8] * v.pos.z + m.m[12]) * f;
            y += (m.m[1] * v.pos.x + m.m[5] * v.pos.y + m.m[9] * v.pos.z + m.m[13]) * f;
            z += (m.m[2] * v.pos.x + m.m[6] * v.pos.y + m.m[10] * v.pos.z + m.m[14]) * f;
        }
        d.x = x;
        d.y = y;
        d.z = z;
    }
}

double median(std::vector<double> v) {
    std::sort(v.begin(), v.end());
    return v.empty() ? 0.0 : v[v.size() / 2];
}

// The best sample is the one least disturbed by other work on the host.
double best(const std::vector<double>& v) {
    return v.empty() ? 0.0 : *std::min_element(v.begin(), v.end());
}

// Builds a bent palette so the timed loop cannot be hoisted out of the repeat.
std::vector<Mat4> bent_palette(const AliceMesh& mesh, float phase) {
    std::vector<BoneXform> pose(mesh.bones.size());
    for (size_t i = 0; i < pose.size(); ++i) {
        pose[i] = mesh.bones[i].ref;
        const float a = phase * 0.4f + float(i) * 0.07f;
        const float c = std::cos(a * 0.5f), s = std::sin(a * 0.5f);
        pose[i].rot = Quat{0.0f, 0.0f, s, c};
    }
    std::vector<Mat4> palette;
    alice_skin_palette(mesh, pose, alice_actor_matrix(Vec3{1000, 200, 500}, 4096), &palette);
    return palette;
}

// File name without its directory or extension, for the table.
std::string short_name(const std::string& path) {
    const size_t slash = path.find_last_of('/');
    const std::string base = slash == std::string::npos ? path : path.substr(slash + 1);
    const size_t dot = base.find_last_of('.');
    return dot == std::string::npos ? base : base.substr(0, dot);
}

float mean_influences(const AliceMesh& mesh) {
    size_t sum = 0;
    for (const AliceVertex& v : mesh.vertices)
        for (int k = 0; k < 4; ++k)
            if (v.weight[k]) ++sum;
    return mesh.vertices.empty() ? 0.0f : float(sum) / float(mesh.vertices.size());
}

struct Row {
    std::string name;
    size_t vertices = 0;
    double positions_ns = 0, normals_ns = 0, rebuild_ns = 0;
    float influences = 0;
};

}  // namespace

int main(int argc, char** argv) {
    detmath::configure_fp();
    const int repeats = argc > 1 ? std::atoi(argv[1]) : 200;
    const std::string alice_dir = env("AMR_ALICE_DIR", "../amr-data/vita-skel");
    std::string npc_dir = env("AMR_NPC_DIR", "");
    if (npc_dir.empty())
        npc_dir = env("AMR_PACKAGE_DIR", "../amr-data/packages") + "/../vita-npc";

    std::vector<std::pair<std::string, AliceMesh>> meshes;
    std::string error;
    for (const char* file : {"alice.vsk", "alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk"}) {
        AliceMesh mesh;
        if (!load_alice_mesh(alice_dir + "/" + file, &mesh, &error)) {
            std::fprintf(stderr, "skip %s: %s\n", file, error.c_str());
            continue;
        }
        meshes.emplace_back(file, std::move(mesh));
    }
    std::vector<NpcEntry> rows;
    int skipped = 0;
    if (read_npc_manifest(npc_dir + "/npc.manifest", &rows, &error, &skipped)) {
        std::vector<std::string> seen;
        for (const NpcEntry& e : rows) {
            if (std::find(seen.begin(), seen.end(), e.mesh_file) != seen.end()) continue;
            seen.push_back(e.mesh_file);
            AliceMesh mesh;
            if (!load_alice_mesh(npc_dir + "/" + e.mesh_file, &mesh, &error))
                continue;
            meshes.emplace_back(e.mesh_file, std::move(mesh));
        }
    }

    std::printf("skin cost: %zu meshes, %d repeats\n", meshes.size(), repeats);
    std::printf("%-22s %8s %6s %10s %10s %10s %10s\n", "mesh", "vertices", "infl",
                "pos ns/v", "norm ns/v", "delta ns/v", "rebuild ns/v");
    double total_pos = 0, total_norm = 0, total_rebuild = 0;
    size_t total_vertices = 0;
    for (auto& entry : meshes) {
        const AliceMesh& mesh = entry.second;
        const std::vector<Mat4> palette = bent_palette(mesh, 0.3f);
        std::vector<AliceDrawVertex> out(mesh.vertices.size());
        std::vector<float> normals(mesh.vertices.size() * 3, 0.0f);
        std::vector<double> pos_us, norm_us, rebuild_us;
        // Warm up the caches and the branch predictor.
        skin_positions_only(mesh, palette, out.data(), 0, out.size());
        alice_skin_vertices_range(mesh, palette, out.data(), 0, out.size());
        character_world_normals(out.data(), out.size(), mesh.indices.data(), mesh.sections,
                                normals.data());
        // One timing sample = one full pass; the palette changes between
        // samples so the work stays live.
        int phase = 0;
        for (int r = 0; r < 21; ++r) {
            const std::vector<Mat4> p = bent_palette(mesh, 0.3f + 0.01f * float(phase++));
            auto t0 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                skin_positions_only(mesh, p, out.data(), 0, out.size());
            auto t1 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                alice_skin_vertices_range(mesh, p, out.data(), 0, out.size());
            auto t2 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                character_world_normals(out.data(), out.size(), mesh.indices.data(),
                                        mesh.sections, normals.data());
            auto t3 = std::chrono::steady_clock::now();
            const double per = 1e6 / double(repeats);  // µs per pass
            pos_us.push_back(std::chrono::duration<double>(t1 - t0).count() * per);
            norm_us.push_back(std::chrono::duration<double>(t2 - t1).count() * per);
            rebuild_us.push_back(std::chrono::duration<double>(t3 - t2).count() * per);
        }
        Row row;
        row.name = entry.first;
        row.vertices = mesh.vertices.size();
        row.influences = mean_influences(mesh);
        row.positions_ns = best(pos_us) * 1000.0 / double(mesh.vertices.size());
        row.normals_ns = best(norm_us) * 1000.0 / double(mesh.vertices.size());
        row.rebuild_ns = best(rebuild_us) * 1000.0 / double(mesh.vertices.size());
        std::printf("%-22s %8zu %6.2f %10.2f %10.2f %10.2f %10.2f\n",
                    short_name(row.name).c_str(), row.vertices,
                    double(row.influences), row.positions_ns, row.normals_ns,
                    row.normals_ns - row.positions_ns, row.rebuild_ns);
        total_pos += best(pos_us);
        total_norm += best(norm_us);
        total_rebuild += best(rebuild_us);
        total_vertices += mesh.vertices.size();
    }
    const double per = double(total_vertices ? total_vertices : 1);
    std::printf("%-22s %8zu %6s %10.2f %10.2f %10.2f %10.2f\n", "per vertex", total_vertices, "",
                total_pos * 1000.0 / per, total_norm * 1000.0 / per,
                (total_norm - total_pos) * 1000.0 / per, total_rebuild * 1000.0 / per);
    std::printf("skin pass total: positions %.1f us, with normals %.1f us (+%.0f%%), "
                "rebuild %.1f us; %zu vertices\n",
                total_pos, total_norm, total_pos > 0 ? 100.0 * (total_norm / total_pos - 1.0) : 0.0,
                total_rebuild, total_vertices);
    std::printf("amortized per frame at d7e5cd2 (Alice+outfits rebuilt every 8th frame): "
                "skin %.1f us + rebuild/8 %.1f us = %.1f us\n",
                total_pos, total_rebuild / 8.0, total_pos + total_rebuild / 8.0);
    return 0;
}
