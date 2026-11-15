// Real-data byte proof and benchmark against the 41d1664 drawing algorithms.
// All fixtures remain external; missing required data is a hard failure.
#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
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
    if (repeats > 0) {
        print_timing("old skin", before);
        for (int n = 0; n < 4; ++n) { const std::string name = "new skin " + std::to_string(workers[n]->participants()); print_timing(name.c_str(), after[n]); }
    }
}
