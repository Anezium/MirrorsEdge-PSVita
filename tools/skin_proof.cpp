// Real-data byte proof and benchmark against the 41d1664 drawing algorithms.
// All fixtures remain external; missing required data is a hard failure.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <string>
#include <vector>
#include "core/animtree.h"
#include "core/detmath.h"
#include "core/game.h"
#include "core/package.h"
#include "core/props.h"
#include "core/scenario.h"
#include "core/world.h"
#include "vita/camera.h"
#include "vita/npc_cull.h"
#include "vita/npc_file.h"
#include "vita/skin_workers.h"
using namespace amr;
using namespace amr::vita;
namespace {
uint16_t half_bits(float f) {
    uint32_t x = 0;
    std::memcpy(&x, &f, sizeof x);
    const uint32_t sign = (x >> 16) & 0x8000u;
    int32_t exp = int32_t((x >> 23) & 0xff) - 127;
    uint32_t mant = x & 0x7fffffu;
    if (exp > 15) return uint16_t(sign | 0x7c00u);
    if (exp < -24) return uint16_t(sign);
    if (exp < -14) {
        mant |= 0x800000u;
        const int shift = -14 - exp;
        uint32_t h = mant >> (13 + shift);
        if ((mant >> (12 + shift)) & 1u) ++h;
        return uint16_t(sign | h);
    }
    uint32_t h = (uint32_t(exp + 15) << 10) | (mant >> 13);
    if ((mant >> 12) & 1u) ++h;
    return uint16_t(sign | h);
}

void reference_alice_skin(const AliceMesh& mesh, const std::vector<Mat4>& palette,
                         std::vector<AliceDrawVertex>* out) {
    out->resize(mesh.vertices.size());
    for (size_t i = 0; i < mesh.vertices.size(); ++i) {
        const AliceVertex& v = mesh.vertices[i];
        AliceDrawVertex& d = (*out)[i];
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

void reference_outfit(const AliceMesh& body, const std::vector<BoneXform>& body_pose,
                 const Mat4& world, OutfitState* outfit) {
    if (!outfit->ok) return;
    outfit->vertices.resize(outfit->mesh.vertices.size());
    if (body_pose.size() != body.bind_world.size()) {
        // No live pose: draw the outfit's bind pose at the actor transform.
        std::vector<Mat4> bind_palette(outfit->mesh.bones.size(), world);
        reference_alice_skin(outfit->mesh, bind_palette, &outfit->vertices);
        return;
    }
    std::vector<Mat4> palette(outfit->mesh.bones.size());
    for (size_t i = 0; i < outfit->mesh.bones.size(); ++i) {
        const int j = outfit->attach[i];
        if (j < 0 || size_t(j) >= body_pose.size()) {
            palette[i] = world;
            continue;
        }
        const Mat4 delta = mat4_mul(mat4_from_xform(body_pose[size_t(j)]),
                                    mat4_rigid_inverse(mat4_from_xform(body.bind_world[size_t(j)])));
        palette[i] = mat4_mul(world, delta);
    }
    reference_alice_skin(outfit->mesh, palette, &outfit->vertices);
}
class Host : public ScenarioHost {
public:
    double now_ms() override {
        return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now().time_since_epoch()).count();
    }
    bool file_exists(const std::string& path) override {
        FILE* f = std::fopen(path.c_str(), "rb"); if (!f) return false; std::fclose(f); return true;
    }
    std::unique_ptr<Package> load_package(const std::string& path, bool stream, std::string* e) override {
        return Package::load_file(path, stream ? Package::Mode::kStream : Package::default_mode(), e);
    }
    void log(const std::string& s) override { std::printf("%s\n", s.c_str()); }
    void error(const std::string& s) override { std::fprintf(stderr, "%s\n", s.c_str()); }
};
std::string env(const char* name, const char* fallback) {
    const char* s = std::getenv(name); return s ? s : fallback;
}
void require(bool ok, const char* reason) {
    if (!ok) { std::fprintf(stderr, "skin proof failed: %s\n", reason); std::exit(1); }
}
void equal(const std::vector<AliceDrawVertex>& a, const std::vector<AliceDrawVertex>& b) {
    require(a.size() == b.size(), "vertex count");
    require(std::memcmp(a.data(), b.data(), a.size() * sizeof(a[0])) == 0, "vertex bytes");
}
struct Timing { std::vector<double> values; };
template<class F> double time_ms(F&& f, int repeats) {
    const auto t = std::chrono::steady_clock::now();
    for (int i = 0; i < repeats; ++i) f();
    return std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count() / repeats;
}
void print_timing(const char* label, Timing t) {
    std::sort(t.values.begin(), t.values.end());
    std::printf("%s median %.6f ms (min %.6f, max %.6f), %zu samples\n", label,
        t.values[t.values.size()/2], t.values.front(), t.values.back(), t.values.size());
}
} // namespace

int main(int argc, char** argv) {
    detmath::configure_fp();
    const int repeats = argc > 1 ? std::atoi(argv[1]) : 0;
    Host host;
    AliceMesh body; std::string error;
    // The Chapter1_L1 checkpoint is AType_London: the live AnimTree runs on
    // SK_AliceL, so compare against the London set when it is present.
    const std::string base_dir = env("AMR_ALICE_DIR", "../amr-data/vita-skel");
    std::string dir = env("AMR_ALICE_LONDON_DIR", "");
    if (dir.empty()) {
        const std::string sibling = base_dir + "-london";
        AliceMesh probe; std::string probe_error;
        dir = load_alice_mesh(sibling + "/alice.vsk", &probe, &probe_error) ? sibling : base_dir;
    }
    std::printf("skin proof: body set %s\n", dir.c_str());
    require(load_alice_mesh(dir + "/alice.vsk", &body, &error), error.c_str());
    std::vector<OutfitState> reference;
    for (const char* file : {"alice_skirt.vsk", "alice_bow.vsk", "alice_ribbon.vsk"}) {
        OutfitState o; require(load_alice_mesh(dir + "/" + file, &o.mesh, &error), error.c_str());
        o.ok = true; outfit_attach(body, &o); reference.push_back(std::move(o));
    }
    std::vector<OutfitState> candidates[4] = {reference, reference, reference, reference};
    SkinWorkers one(1), two(2), three(3), build_default;
    SkinWorkers* workers[] = {&one, &two, &three, &build_default};
    require(one.participants() == 1 && two.participants() == 2 && three.participants() == 3,
            "requested workers did not start");
    std::vector<AliceDrawVertex> expected(body.vertices.size()), actual[4];
    for (auto& v : actual) v = expected;
    std::vector<BoneXform> pose;
    std::vector<SkelVertex> old_vertices;
    Timing before, after[4]; int poses = 0;
    ScenarioOptions opt;
    opt.package_dir = env("AMR_PACKAGE_DIR", "../amr-data/packages");
    opt.ticks = 900; opt.route = "chapter1_progress";
    opt.bit_dump = std::getenv("AMR_BITDUMP") != nullptr;
    opt.frames.end = [&](const ScenarioFrame& f, double) {
        World& w = *f.world; auto* pawn = f.game->pawn;
        Object* component = nullptr;
        auto* prop = w.prop_of(pawn, "Mesh");
        if (prop && pawn->props) std::memcpy(&component, pawn->props + prop->offset, sizeof component);
        auto* tree = component ? animtree_runtime(w, component) : nullptr;
        if (!tree || !tree->valid()) std::fprintf(stderr, "frame %d pawn %s component %s\n",
            f.frame, pawn ? pawn->path().c_str() : "None", component ? component->path().c_str() : "None");
        require(tree && tree->valid(), "live AnimTree");
        const Vec3 loc = w.get_vec(pawn, "Location");
        const Mat4 world = alice_actor_matrix(Vec3{loc.x, loc.y, loc.z - 78.0f}, w.get_rot(pawn, "Rotation").yaw);
        auto baseline = [&] {
            require(tree->skinned_vertices(&old_vertices, nullptr, nullptr), "old skin query");
            require(old_vertices.size() == expected.size(), "real mesh count");
            for (size_t i = 0; i < expected.size(); ++i) {
                const auto& v = old_vertices[i]; const Vec3 p = mat4_point(world, v.pos);
                auto& d = expected[i]; d.x = p.x; d.y = p.y; d.z = p.z;
                d.u = half_bits(v.u); d.v = half_bits(v.v);
            }
            std::vector<BoneXform> old_pose;
            require(tree->component_bones(&old_pose), "old outfit query");
            for (auto& o : reference) reference_outfit(body, old_pose, world, &o);
        };
        baseline();
        for (int n = 0; n < 4; ++n) {
            require(tree->render_bones(&pose), "render snapshot");
            workers[n]->draw(tree->mesh(), pose, body, world, actual[n].data(), actual[n].size(), &candidates[n]);
            equal(expected, actual[n]);
            if (f.frame == 0) {
                auto clipped = actual[n];
                for (auto& v : clipped) { v.x = -123.f; v.nx = 17; v.reserved = 91; v.u2 = 777; }
                const auto untouched = clipped;
                const size_t capacity = clipped.size() / 2;
                workers[n]->draw(tree->mesh(), pose, body, world, clipped.data(), capacity, &candidates[n]);
                for (size_t i = 0; i < clipped.size(); ++i) {
                    auto want = i < capacity ? expected[i] : untouched[i];
                    if (i < capacity) { want.nx = 17; want.reserved = 91; want.u2 = 777; }
                    require(std::memcmp(&want, &clipped[i], sizeof want) == 0, "clipped output/preserved attributes");
                }
            }
            for (size_t j = 0; j < reference.size(); ++j) equal(reference[j].vertices, candidates[n][j].vertices);
        }
        ++poses;
        if (repeats > 0 && f.frame % 100 == 0) {
            // Includes the main-thread pose/palette preparation and join; excludes tick/load.
            before.values.push_back(time_ms(baseline, repeats));
            for (int n = 0; n < 4; ++n) after[n].values.push_back(time_ms([&] {
                require(tree->render_bones(&pose), "timed snapshot");
                workers[n]->draw(tree->mesh(), pose, body, world, actual[n].data(), actual[n].size(), &candidates[n]);
            }, repeats));
        }
        return true;
    };
    ScenarioStats stats;
    require(run_scenario(host, opt, &stats) == 0 && stats.ticks_done == 900 && stats.script_error_groups == 0,
            "900-frame scenario");
    // Exercise the outfit bind fallback.
    const Mat4 world = alice_actor_matrix(Vec3{35915,1736,116705}, -32768);
    pose.clear();
    for (auto& o : reference) reference_outfit(body, pose, world, &o);
    for (int n = 0; n < 4; ++n) {
        workers[n]->draw(nullptr, pose, body, world, nullptr, 0, &candidates[n]);
        for (size_t j = 0; j < reference.size(); ++j) equal(reference[j].vertices, candidates[n][j].vertices);
    }
    std::printf("byte identity PASS: %d real AnimTree poses, body %zu vertices, outfits %zu/%zu/%zu; participants 1/2/3/default=%u; bind fallback PASS\n",
        poses, body.vertices.size(), reference[0].vertices.size(), reference[1].vertices.size(),
        reference[2].vertices.size(), build_default.participants());

    // The level's skeletal actors (docs/NPC.md): the parallel pose/skin path
    // must be byte-identical to the serial per-instance loop, and the cull
    // sphere must contain every animated vertex.
    std::string npc_dir = env("AMR_NPC_DIR", "");
    if (npc_dir.empty())
        npc_dir = std::string(env("AMR_PACKAGE_DIR", "../amr-data/packages")) + "/../vita-npc";
    std::vector<NpcEntry> rows;
    int skipped = 0;
    if (!read_npc_manifest(npc_dir + "/npc.manifest", &rows, &error, &skipped)) {
        // The NPC files are optional fixtures for this suite; the game always
        // stages them, other checkouts may not.
        std::printf("npc proof skipped: %s\n", error.c_str());
    } else {
    std::vector<AliceMesh> npc_meshes;
    std::vector<AliceAnim> npc_anims;
    std::map<std::string, int> mesh_index, anim_index;
    std::vector<int> row_mesh(rows.size(), -1), row_anim(rows.size(), -1);
    for (size_t i = 0; i < rows.size(); ++i) {
        const NpcEntry& entry = rows[i];
        auto mit = mesh_index.find(entry.mesh_file);
        if (mit == mesh_index.end()) {
            AliceMesh mesh;
            require(load_alice_mesh(npc_dir + "/" + entry.mesh_file, &mesh, &error), error.c_str());
            mit = mesh_index.emplace(entry.mesh_file, int(npc_meshes.size())).first;
            npc_meshes.push_back(std::move(mesh));
        }
        row_mesh[i] = mit->second;
        if (entry.anim_file.empty()) continue;
        auto ait = anim_index.find(entry.anim_file);
        if (ait == anim_index.end()) {
            AliceAnim anim;
            require(load_alice_anim(npc_dir + "/" + entry.anim_file, &anim, &error), error.c_str());
            ait = anim_index.emplace(entry.anim_file, int(npc_anims.size())).first;
            npc_anims.push_back(std::move(anim));
        }
        row_anim[i] = ait->second;
    }
    require(npc_meshes.size() == 5 && npc_anims.size() == 8 && rows.size() == 8,
            "bedroom NPC set (5 meshes, 8 clips, 8 rows)");
    std::vector<BoneXform> npc_bind(npc_meshes.front().bones.size());
    for (size_t i = 0; i < npc_bind.size(); ++i) npc_bind[i] = npc_meshes.front().bones[i].ref;
    std::vector<NpcSphere> spheres;
    for (const AliceMesh& mesh : npc_meshes)
        spheres.push_back(npc_bind_sphere(mesh, kNpcCullMargin, kNpcCullPad));

    // Three clip times per actor: the manifest's phase, plus a third and two
    // thirds of the clip, which is what the world clock walks through.
    struct RowJob { NpcSkinJob job; float phase; float duration; Mat4 world; NpcSphere sphere; };
    std::vector<RowJob> frame_jobs;
    for (size_t i = 0; i < rows.size(); ++i) {
        const AliceMesh& mesh = npc_meshes[size_t(row_mesh[i])];
        const float scale = 1.25f;
        const Mat4 actor = alice_actor_matrix_scaled(
            Vec3{float(33800 + 100 * int(i)), float(1500 + 100 * int(i)), 116704.0f},
            int(i) * 2500, scale);
        const float duration = row_anim[i] >= 0 ? npc_anims[size_t(row_anim[i])].duration : 1.0f;
        RowJob rj;
        rj.phase = rows[i].phase;
        rj.duration = duration;
        rj.world = actor;
        rj.sphere = npc_world_sphere(spheres[size_t(row_mesh[i])], actor);
        frame_jobs.push_back(rj);
    }
    std::vector<double> max_ratio_per_instance(rows.size(), 0.0);
    for (int slice = 0; slice < 3; ++slice) {
        std::vector<std::vector<AliceDrawVertex>> serial(rows.size());
        std::vector<std::vector<AliceDrawVertex>> lane(rows.size());
        std::vector<NpcSkinJob> jobs;
        for (size_t i = 0; i < rows.size(); ++i) {
            RowJob& rj = frame_jobs[i];
            const AliceMesh& mesh = npc_meshes[size_t(row_mesh[i])];
            serial[i].assign(mesh.vertices.size(), AliceDrawVertex{});
            lane[i].assign(mesh.vertices.size(), AliceDrawVertex{});
            NpcSkinJob job = rj.job;
            job.mesh = &mesh;
            job.bind = &npc_bind;
            job.world = rj.world;
            if (row_anim[i] >= 0) {
                job.clip = &npc_anims[size_t(row_anim[i])];
                job.time = rj.phase * rj.duration + float(slice) * rj.duration / 3.0f;
            }
            job.dst = nullptr;
            jobs.push_back(job);
            // Serial reference: exactly the loop game_app.cpp used before.
            std::vector<BoneXform> pose;
            const std::vector<BoneXform>* src = &npc_bind;
            if (job.clip) { alice_pose(mesh, *job.clip, job.time, true, false, &pose); src = &pose; }
            std::vector<Mat4> pal;
            alice_skin_palette(mesh, *src, job.world, &pal);
            alice_skin_vertices_range(mesh, pal, serial[i].data(), 0, mesh.vertices.size());
            // The cull sphere must contain every vertex of the animated pose.
            for (const AliceDrawVertex& d : serial[i]) {
                const Vec3 p{d.x, d.y, d.z};
                const Vec3 c = rj.sphere.center;
                const float dx = p.x - c.x, dy = p.y - c.y, dz = p.z - c.z;
                const float ratio = std::sqrt(dx * dx + dy * dy + dz * dz) / rj.sphere.radius;
                if (ratio > max_ratio_per_instance[i]) max_ratio_per_instance[i] = double(ratio);
            }
        }
        for (unsigned lanes = 1; lanes <= 3; ++lanes) {
            SkinWorkers npc_workers(lanes);
            std::vector<NpcSkinJob> dispatched = jobs;
            size_t offset = 0;
            for (size_t i = 0; i < dispatched.size(); ++i) {
                dispatched[i].dst = lane[i].data();
                offset += lane[i].size();
            }
            npc_workers.skin_npcs(dispatched);
            for (size_t i = 0; i < rows.size(); ++i) equal(serial[i], lane[i]);
        }
    }
    double max_ratio = 0.0;
    for (double r : max_ratio_per_instance) max_ratio = std::max(max_ratio, r);
    require(max_ratio <= 1.0, "cull sphere contains every animated vertex");
    // Culling: an actor ahead of the camera is kept, one behind it is dropped,
    // and a sphere half past the side plane is still kept.
    const RowJob& probe = frame_jobs[0];
    Camera camera;
    camera.fov_y = 60.0f * 3.14159265358979323846f / 180.0f;
    camera.znear = 16.0f; camera.zfar = 20000.0f;
    const Vec3 centre = probe.sphere.center;
    camera.x = centre.x - 1000.0f; camera.y = centre.y; camera.z = centre.z;
    camera.yaw = 0.0f; camera.pitch = 0.0f;
    Frustum frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    require(sphere_in_frustum(frustum, centre, probe.sphere.radius), "in-view actor kept");
    camera.yaw = 3.14159265358979323846f;
    frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    require(!sphere_in_frustum(frustum, centre, probe.sphere.radius), "behind-camera actor culled");
    camera.yaw = 0.0f;
    frustum = frustum_from_camera(camera, 960.0f / 544.0f);
    const float* right = frustum.plane[3];
    Vec3 on_edge = centre;
    // Slide along Y until the point sits on the right plane, then step out by
    // half the sphere radius: the sphere still straddles the edge.
    const float along = -(right[0] * on_edge.x + right[1] * on_edge.y + right[2] * on_edge.z +
                          right[3]) / right[1];
    on_edge.y += along;
    const Vec3 straddle{on_edge.x - right[0] * probe.sphere.radius * 0.5f,
                        on_edge.y - right[1] * probe.sphere.radius * 0.5f,
                        on_edge.z - right[2] * probe.sphere.radius * 0.5f};
    require(sphere_in_frustum(frustum, straddle, probe.sphere.radius), "straddling actor kept");
    std::printf("npc proof PASS: %zu rows, %zu meshes, %zu clips, %d slices x lanes "
                "1/2/3 byte-identical; cull sphere max vertex/radius %.3f; "
                "in-view kept, behind culled, straddling kept; skipped %d\n",
                rows.size(), npc_meshes.size(), npc_anims.size(), 3, max_ratio, skipped);
    }

    if (repeats > 0) {
        print_timing("old skin", before);
        for (int n = 0; n < 4; ++n) { const std::string name = "new skin " + std::to_string(workers[n]->participants()); print_timing(name.c_str(), after[n]); }
    }
}
