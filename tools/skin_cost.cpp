// Host cost of the character skin: positions only (the d7e5cd2 loop), the
// shipped normal path, and the alternatives the BY brief asked to measure and
// pick from, per real vertex, on the real character and NPC meshes.
//
// Variants, all over the same mesh data and palette:
//   pos    positions and UVs only (no normal word at all)
//   old    d7e5cd2..73707eb: 4-influence float blend, normalize, clamp, pack
//   raw    old without the per-vertex normalize (packing the bounded blend)
//   byte   shipped: byte-space palette, reciprocal weight table, no normalize,
//          one truncating conversion per component, single-influence fast path
//   dom    byte with the dominant influence only (one rotation per vertex)
//
// `byte` is what the tree ships; `half` is the alternate-frame schedule the
// app uses, (byte + pos) / 2, since the positions are written every frame.
// Also times the pose-derived normal rebuild the renderer used to run every 8th
// frame, prints the weight histogram and the angle error of each variant
// against the exact float reference.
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

// Writes the position and UV the way every path does, so the variants differ
// in the normal work only.
inline void write_position(const AliceVertex& v, const std::vector<Mat4>& palette, int total,
                           AliceDrawVertex& d) {
    d.u = v.u;
    d.v = v.v;
    if (total <= 0) {
        d.x = v.pos.x; d.y = v.pos.y; d.z = v.pos.z;
        return;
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

// Positions and UVs only: the d7e5cd2 loop, verbatim.
void skin_positions_only(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         AliceDrawVertex* out, size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
        const AliceVertex& v = mesh.vertices[i];
        int total = v.weight[0] + v.weight[1] + v.weight[2] + v.weight[3];
        write_position(v, palette, total, out[i]);
    }
}

// old: the 73707eb path, verbatim.
void skin_old(const AliceMesh& mesh, const std::vector<Mat4>& palette, AliceDrawVertex* out,
              size_t begin, size_t end, bool normalize) {
    for (size_t i = begin; i < end; ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = out[i];
        int total = v.weight[0] + v.weight[1] + v.weight[2] + v.weight[3];
        write_position(v, palette, total, d);
        float bx, by, bz;
        alice_bind_normal(mesh, i, &bx, &by, &bz);
        const float scale = total == 255 || total <= 0 ? 1.0f : 255.0f / float(total);
        float nx, ny, nz;
        alice_blend_normal(v, palette, bx, by, bz, total, scale, &nx, &ny, &nz);
        if (normalize) alice_pack_normal(nx, ny, nz, &d.nx, &d.ny, &d.nz);
        else {
            d.nx = pack_normal_unorm8(nx);
            d.ny = pack_normal_unorm8(ny);
            d.nz = pack_normal_unorm8(nz);
        }
    }
}

// dom: the dominant influence only, in byte space.
void skin_dominant(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                   const std::vector<float>& rot, AliceDrawVertex* out, size_t begin, size_t end) {
    for (size_t i = begin; i < end; ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = out[i];
        const uint8_t* b = mesh.bind_normals.data() + i * 4;
        int total = v.weight[0] + v.weight[1] + v.weight[2] + v.weight[3];
        write_position(v, palette, total, d);
        const float bx = float(b[0]) * (1.0f / 127.5f) - 1.0f;
        const float by = float(b[1]) * (1.0f / 127.5f) - 1.0f;
        const float bz = float(b[2]) * (1.0f / 127.5f) - 1.0f;
        if (total <= 0) {
            d.nx = b[0]; d.ny = b[1]; d.nz = b[2];
            continue;
        }
        int best = 0;
        for (int k = 1; k < 4; ++k)
            if (v.weight[k] > v.weight[best]) best = k;
        const float* m = rot.data() + size_t(v.bone[best]) * 9;
        d.nx = uint8_t(128.0f + (m[0] * bx + m[3] * by + m[6] * bz));
        d.ny = uint8_t(128.0f + (m[1] * bx + m[4] * by + m[7] * bz));
        d.nz = uint8_t(128.0f + (m[2] * bx + m[5] * by + m[8] * bz));
    }
}

// The exact reference: the full float blend, normalized, as floats.
void reference_normal(const AliceMesh& mesh, const std::vector<Mat4>& palette, size_t i, float* nx,
                      float* ny, float* nz) {
    const AliceVertex& v = mesh.vertices[i];
    float bx = 0, by = 0, bz = 0;
    alice_bind_normal(mesh, i, &bx, &by, &bz);
    int total = 0;
    for (int k = 0; k < 4; ++k) total += v.weight[k];
    if (total <= 0) { *nx = bx; *ny = by; *nz = bz; return; }
    const float scale = total == 255 ? 1.0f : 255.0f / float(total);
    alice_blend_normal(v, palette, bx, by, bz, total, scale, nx, ny, nz);
    const float len2 = *nx * *nx + *ny * *ny + *nz * *nz;
    if (len2 > 1e-12f) {
        const float inv = 1.0f / std::sqrt(len2);
        *nx *= inv; *ny *= inv; *nz *= inv;
    }
}

double angle_deg(float ax, float ay, float az, float bx, float by, float bz) {
    const float d = ax * bx + ay * by + az * bz;
    const float la = std::sqrt(ax * ax + ay * ay + az * az);
    const float lb = std::sqrt(bx * bx + by * by + bz * bz);
    if (la < 1e-12f || lb < 1e-12f) return 0.0;
    float c = d / (la * lb);
    if (c > 1.0f) c = 1.0f;
    if (c < -1.0f) c = -1.0f;
    return double(std::acos(c) * (180.0 / 3.14159265358979323846));
}

struct Angles {
    double mean = 0, p999 = 0, max = 0;
    size_t over5 = 0, over15 = 0;
};

void angle_stats(const std::vector<float>& ref, const std::vector<AliceDrawVertex>& got,
                 size_t from, Angles* out) {
    std::vector<double> errors;
    errors.reserve(got.size());
    for (size_t i = from; i < got.size(); ++i) {
        const AliceDrawVertex& d = got[i];
        const float gx = float(d.nx) / 127.5f - 1.0f;
        const float gy = float(d.ny) / 127.5f - 1.0f;
        const float gz = float(d.nz) / 127.5f - 1.0f;
        const double e = angle_deg(ref[i * 3], ref[i * 3 + 1], ref[i * 3 + 2], gx, gy, gz);
        errors.push_back(e);
        if (e > 5.0) ++out->over5;
        if (e > 15.0) ++out->over15;
    }
    if (errors.empty()) return;
    std::sort(errors.begin(), errors.end());
    double sum = 0;
    for (double e : errors) sum += e;
    out->mean = sum / double(errors.size());
    out->p999 = errors[size_t(double(errors.size() - 1) * 0.999)];
    out->max = errors.back();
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

// One mesh's timings, in microseconds per pass.
struct Sample {
    double pos = 0, old = 0, raw = 0, byte = 0, dom = 0, rebuild = 0;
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
    std::printf("%-16s %7s %5s %6s %8s %8s %8s %8s %8s %8s\n", "mesh", "verts", "infl", "1infl",
                "pos", "old", "raw", "byte", "dom", "rebuild");
    // Per-sample totals across meshes, so one quiet sample gives the row.
    std::vector<Sample> sums;
    size_t tv = 0, tsingle = 0, tzero = 0;
    for (auto& entry : meshes) {
        const AliceMesh& mesh = entry.second;
        std::vector<AliceDrawVertex> out(mesh.vertices.size());
        std::vector<float> normals(mesh.vertices.size() * 3, 0.0f);
        size_t single = 0, zero = 0;
        for (const AliceVertex& v : mesh.vertices) {
            int total = v.weight[0] + v.weight[1] + v.weight[2] + v.weight[3];
            if (total <= 0) ++zero;
            else if (v.weight[0] == total || v.weight[1] == total || v.weight[2] == total ||
                     v.weight[3] == total)
                ++single;
        }
        tsingle += single;
        tzero += zero;
        tv += mesh.vertices.size();
        std::vector<double> pos_us, old_us, raw_us, byte_us, dom_us, rebuild_us;
        // Warm up the caches and the branch predictor.
        {
            const std::vector<Mat4> warm = bent_palette(mesh, 0.3f);
            skin_positions_only(mesh, warm, out.data(), 0, out.size());
            std::vector<float> warm_rot;
            alice_normal_palette(warm, &warm_rot);
            alice_skin_vertices_range(mesh, warm, warm_rot, out.data(), 0, out.size(), true);
            skin_old(mesh, warm, out.data(), 0, out.size(), true);
            character_world_normals(out.data(), out.size(), mesh.indices.data(), mesh.sections,
                                    normals.data());
        }
        if (sums.empty()) sums.resize(21);
        for (int r = 0; r < 21; ++r) {
            const std::vector<Mat4> p = bent_palette(mesh, 0.3f + 0.01f * float(r));
            std::vector<float> rot;
            alice_normal_palette(p, &rot);
            auto t0 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                skin_positions_only(mesh, p, out.data(), 0, out.size());
            auto t1 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                skin_old(mesh, p, out.data(), 0, out.size(), true);
            auto t2 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                skin_old(mesh, p, out.data(), 0, out.size(), false);
            auto t3 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                alice_skin_vertices_range(mesh, p, rot, out.data(), 0, out.size(), true);
            auto t4 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                skin_dominant(mesh, p, rot, out.data(), 0, out.size());
            auto t5 = std::chrono::steady_clock::now();
            for (int n = 0; n < repeats; ++n)
                character_world_normals(out.data(), out.size(), mesh.indices.data(),
                                        mesh.sections, normals.data());
            auto t6 = std::chrono::steady_clock::now();
            const double per = 1e6 / double(repeats);
            pos_us.push_back(std::chrono::duration<double>(t1 - t0).count() * per);
            old_us.push_back(std::chrono::duration<double>(t2 - t1).count() * per);
            raw_us.push_back(std::chrono::duration<double>(t3 - t2).count() * per);
            byte_us.push_back(std::chrono::duration<double>(t4 - t3).count() * per);
            dom_us.push_back(std::chrono::duration<double>(t5 - t4).count() * per);
            rebuild_us.push_back(std::chrono::duration<double>(t6 - t5).count() * per);
        }
        const size_t b = size_t(std::min_element(byte_us.begin(), byte_us.end()) - byte_us.begin());
        Sample s;
        s.pos = pos_us[b]; s.old = old_us[b]; s.raw = raw_us[b]; s.byte = byte_us[b];
        s.dom = dom_us[b]; s.rebuild = rebuild_us[b];
        for (size_t k = 0; k < sums.size() && k < byte_us.size(); ++k) {
            sums[k].pos += pos_us[k]; sums[k].old += old_us[k]; sums[k].raw += raw_us[k];
            sums[k].byte += byte_us[k]; sums[k].dom += dom_us[k]; sums[k].rebuild += rebuild_us[k];
        }
        const double v = double(mesh.vertices.size());
        std::printf("%-16s %7zu %5.2f %5.0f%% %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f\n",
                    short_name(entry.first).c_str(), mesh.vertices.size(),
                    double(mean_influences(mesh)),
                    100.0 * double(single) / double(mesh.vertices.size() ? mesh.vertices.size() : 1),
                    s.pos * 1000.0 / v, s.old * 1000.0 / v, s.raw * 1000.0 / v,
                    s.byte * 1000.0 / v, s.dom * 1000.0 / v, s.rebuild * 1000.0 / v);
        // Angle error of each variant against the exact reference, same palette.
        const std::vector<Mat4> palette = bent_palette(mesh, 0.3f);
        std::vector<float> rot;
        alice_normal_palette(palette, &rot);
        std::vector<float> ref(mesh.vertices.size() * 3, 0.0f);
        for (size_t i = 0; i < mesh.vertices.size(); ++i)
            reference_normal(mesh, palette, i, &ref[i * 3], &ref[i * 3 + 1], &ref[i * 3 + 2]);
        std::vector<AliceDrawVertex> got(mesh.vertices.size());
        Angles angles[4];
        skin_old(mesh, palette, got.data(), 0, got.size(), true);
        angle_stats(ref, got, zero, &angles[0]);
        skin_old(mesh, palette, got.data(), 0, got.size(), false);
        angle_stats(ref, got, zero, &angles[1]);
        alice_skin_vertices_range(mesh, palette, rot, got.data(), 0, got.size(), true);
        angle_stats(ref, got, zero, &angles[2]);
        skin_dominant(mesh, palette, rot, got.data(), 0, got.size());
        angle_stats(ref, got, zero, &angles[3]);
        const char* names[4] = {"old", "raw", "byte", "dom"};
        for (int k = 0; k < 4; ++k)
            std::printf("    angle %-5s mean %6.3f  p99.9 %6.2f  max %6.2f  >5deg %5zu  >15deg %5zu\n",
                        names[k], angles[k].mean, angles[k].p999, angles[k].max,
                        angles[k].over5, angles[k].over15);
    }
    // The row: the sample whose `byte` total across the meshes was fastest.
    size_t b = 0;
    for (size_t k = 1; k < sums.size(); ++k)
        if (sums[k].byte < sums[b].byte) b = k;
    const double n = double(tv ? tv : 1);
    const Sample& s = sums[b];
    std::printf("%-16s %7zu %5s %5.0f%% %8.2f %8.2f %8.2f %8.2f %8.2f %8.2f\n", "per vertex", tv,
                "", 100.0 * double(tsingle) / n, s.pos * 1000.0 / n, s.old * 1000.0 / n,
                s.raw * 1000.0 / n, s.byte * 1000.0 / n, s.dom * 1000.0 / n,
                s.rebuild * 1000.0 / n);
    std::printf(
        "skin pass: positions %.1f us, old %.1f us, raw %.1f us, byte %.1f us, dom %.1f us; "
        "rebuild %.1f us; %zu vertices\n", s.pos, s.old, s.raw, s.byte, s.dom, s.rebuild, tv);
    std::printf("normal work per pass: old %.1f us, raw %.1f us, byte %.1f us, dom %.1f us\n",
                s.old - s.pos, s.raw - s.pos, s.byte - s.pos, s.dom - s.pos);
    std::printf("alternate-frame schedule (byte + positions) / 2: %.1f us; %.2f ns/vertex\n",
                (s.byte + s.pos) * 0.5, (s.byte + s.pos) * 500.0 / n);
    std::printf("against 73707eb: normal work %.2fx cheaper, whole pass %.2fx cheaper\n",
                (s.old - s.pos) / std::max(1e-9, s.byte - s.pos),
                s.old / std::max(1e-9, (s.byte + s.pos) * 0.5));
    return 0;
}
