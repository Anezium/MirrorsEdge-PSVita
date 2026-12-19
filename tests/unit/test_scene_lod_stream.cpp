#include "test.h"
#include "vita/scene_lod_stream.h"

#include <random>

using namespace amr::vita;
namespace {

struct Fixture {
    SceneLods lods;
    std::vector<SceneDraw> source;
    std::vector<float> centers;
    unsigned capacity = 0;
    Fixture() {
        for (unsigned g = 0; g < 9; ++g) {
            SceneDraw draw;
            draw.binding_index = g == 8 ? 0 : -1;
            draw.material_index = int(g); // use as the slice identifier
            draw.lightmap_index = int(g)+5;
            draw.vertex_count = 11;
            draw.flags = g%2;
            lods.groups.push_back(g);
            lods.exact_groups.push_back(g >= 7);
            source.push_back(draw);
            for (int k = 0; k < 3; ++k) centers.push_back(float(g)+k*.25f);
        }
        // Interleave groups in source order; greedy windows also need to
        // reunite non-consecutive triangles and handle overlapping intervals.
        const unsigned offsets[] = {0, 65000, 13, 70000, 140000};
        for (unsigned j = 0; j < 5; ++j) for (unsigned g = 0; g < 9; ++g) {
            SceneLodCluster c;
            c.draw = c.group = g;
            float x = 70.f+float(g)*55, y = float(int(j)-2)*50;
            c.bounds = {{x,y,-3},{x+10,y+10,3}};
            unsigned v = g*200000 + offsets[j];
            for (unsigned l = 0; l < 3; ++l) {
                c.first[l] = unsigned(lods.indices.size());
                c.count[l] = g >= 7 ? 9 : 9-l*3;
                c.error[l] = g >= 7 ? 0 : float(l)*.2f;
                const uint32_t t[] = {v,v+2,v+1,v+2,v+3,v+4,
                                      v+1,v+5,v+(j==1 ? 6000 : 6)};
                lods.indices.insert(lods.indices.end(), t, t+c.count[l]);
            }
            capacity += c.count[0];
            lods.clusters.push_back(c);
        }
    }
};

struct Image {
    std::vector<SceneDraw> draws;
    std::vector<uint32_t> indices;
    std::vector<float> centers;
};

bool same_draw(const SceneDraw& a, const SceneDraw& b) {
    return a.first_index == b.first_index && a.index_count == b.index_count &&
           a.first_vertex == b.first_vertex && a.vertex_count == b.vertex_count &&
           a.material_index == b.material_index && a.lightmap_index == b.lightmap_index &&
           a.binding_index == b.binding_index && a.flags == b.flags;
}

template<class T>
Image read_image(const SceneLodStream& stream, const std::vector<T>& gpu, const Fixture& f,
                 std::vector<std::vector<uint32_t>>* payloads) {
    Image image;
    image.centers = stream.centers();
    CHECK_EQ(image.centers.size(), 3*stream.draws().size());
    if (payloads) payloads->resize(f.lods.groups.size());
    size_t end = 0;
    for (auto draw : stream.draws()) {
        CHECK(draw.index_count > 0);
        CHECK_EQ(draw.index_count%3, 0u);
        CHECK(draw.first_index >= end);
        end = size_t(draw.first_index)+draw.index_count;
        CHECK(end <= f.capacity);
        if (end > f.capacity) break;
        // Every slice has exactly 45 entries in this fixture.
        CHECK(draw.first_index >= unsigned(draw.material_index)*45);
        CHECK(end <= unsigned(draw.material_index+1)*45);
        if (payloads) {
            auto& out = (*payloads)[size_t(draw.material_index)];
            out.push_back(draw.first_vertex);
            out.push_back(draw.index_count);
            out.insert(out.end(), gpu.begin()+draw.first_index+1, gpu.begin()+end+1);
        }
        const unsigned start = draw.first_index;
        draw.first_index = uint32_t(image.indices.size());
        for (unsigned j = 0; j < draw.index_count; ++j) {
            auto v = gpu[start+j+1];
            CHECK(uint64_t(v)+draw.first_vertex < 1800000u);
            image.indices.push_back(v);
        }
        image.draws.push_back(draw);
    }
    CHECK_EQ(gpu.front(), T(555));
    CHECK_EQ(gpu.back(), T(555));
    return image;
}

void equal_image(const Image& actual, const Image& expected) {
    CHECK(actual.indices == expected.indices);
    CHECK(actual.centers == expected.centers);
    CHECK_EQ(actual.draws.size(), expected.draws.size());
    for (size_t j = 0; j < std::min(actual.draws.size(), expected.draws.size()); ++j)
        CHECK(same_draw(actual.draws[j], expected.draws[j]));
}

template<class T>
void exercise(bool merge, float extent, bool supplied_centers) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = sizeof(T)==2;
    opt.merge = merge;
    opt.merge_extent = extent;
    const auto* centers = supplied_centers ? &f.centers : nullptr;
    std::vector<T> gpu(f.capacity+2, T(555)), exact_gpu = gpu;
    SceneLodStream stream, exact;
    CHECK(!exact.reset(f.lods, f.source, centers, opt, exact_gpu.data()+1, f.capacity*sizeof(T)-1));
    CHECK(exact.reset(f.lods, f.source, centers, opt, exact_gpu.data()+1, f.capacity*sizeof(T)));
    CHECK(stream.reset(f.lods, f.source, centers, opt, gpu.data()+1, f.capacity*sizeof(T)));
    CHECK_EQ(stream.capacity_bytes(), f.capacity*sizeof(T));
    constexpr float aspect = 960.f/544.f;
    Camera cam;
    std::vector<int> oracle_selection;
    Image oracle;
    for (int step = 0; step < 32; ++step) {
        cam.yaw = step<4 ? float(step)*1.1f : float(step-8)*.21f;
        cam.x = step < 8 ? 0 : float(step-8)*11;
        cam.y = step < 8 ? 0 : float(step-8)*-6;
        float bias = step%8 < 4 ? 0.f : 2.f;
        const bool force = step%4 == 2;
        scene_lod_plan(f.lods, f.source, cam, 960, aspect, bias,
                       &oracle_selection, &oracle.draws, &oracle.indices, &oracle.centers,
                       centers, force, &opt);
        exact.select(cam, 960, aspect, bias, force);
        exact.upload(SIZE_MAX);
        equal_image(read_image(exact, exact_gpu, f, nullptr), oracle);

        stream.select(cam, 960, aspect, bias, force);
        CHECK(std::equal(oracle_selection.begin(), oracle_selection.end(), stream.selection().begin()));
        // Budget below a large group: ensure it progresses alone and each
        // displayed slice is entirely its previous or its final payload.
        const size_t budget = size_t(step%2 ? 12 : 48)*sizeof(T);
        std::vector<std::vector<uint32_t>> previous, target;
        read_image(stream, gpu, f, &previous);
        read_image(exact, exact_gpu, f, &target);
        for (unsigned i = 0; stream.pending() && i < 10; ++i) {
            const auto update = stream.upload(budget);
            CHECK(update.groups > 0);
            CHECK(update.bytes <= std::max(budget, stream.max_group_bytes()));
            std::vector<std::vector<uint32_t>> active;
            read_image(stream, gpu, f, &active);
            for (size_t g = 0; g < active.size(); ++g)
                CHECK(active[g] == previous[g] || active[g] == target[g]);
            // Same camera skips selection but must not stop prior uploads.
            stream.select(cam, 960, aspect, bias);
        }
        CHECK_EQ(stream.pending(), 0u);
        equal_image(read_image(stream, gpu, f, nullptr), oracle);
        CHECK_EQ(stream.upload().bytes, 0u);
    }
}

} // namespace

TEST(lod_stream_budget_and_fidelity_all_modes) {
    for (bool merge : {false,true}) for (bool centers : {false,true})
        for (float extent : {0.f,75.f}) {
            exercise<uint16_t>(merge,extent,centers);
            exercise<uint32_t>(merge,extent,centers);
        }
}

TEST(lod_stream_moving_frustum_matches_flat_plan) {
    // The flat planner tests every cluster against all six planes. Exercise
    // deep, partially visible branches and revisit them after camera cuts.
    Fixture f;
    std::mt19937 rng(0x71ac013u);
    auto jitter = [&](float radius) { return (float(rng() >> 8) / 8388608.f - 1.f) * radius; };
    const auto original = f.lods.clusters;
    for (int i = 1; i < 16; ++i)
        f.lods.clusters.insert(f.lods.clusters.end(), original.begin(), original.end());
    f.capacity *= 16;
    const float center[] = {31000.f, -4900.f, 15300.f};
    for (auto& c : f.lods.clusters) {
        for (int k = 0; k < 3; ++k) {
            const float p = center[k] + jitter(4800.f);
            const float half = 125.f + jitter(125.f);
            c.bounds.lo[k] = p - half;
            c.bounds.hi[k] = p + half;
        }
        for (float& e : c.error) e *= 20.f;
    }

    SceneLodOptions options;
    std::vector<uint32_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, nullptr, options, gpu.data(), gpu.size() * sizeof(gpu[0])));
    Camera cam;
    std::vector<int> expected;
    Image image;
    constexpr float aspect = 960.f / 544.f;
    for (int i = 0; i < 256; ++i) {
        if (i % 32 == 0) {
            cam.x = center[0] + jitter(2400.f);
            cam.y = center[1] + jitter(2400.f);
            cam.z = center[2] + jitter(2400.f);
            cam.yaw = jitter(3.14f);
            cam.pitch = jitter(1.3f);
            cam.roll = jitter(3.14f);
            cam.fov_y = 1.1f + jitter(.5f);
        } else {
            camera_move(&cam, 1.f, jitter(.8f), jitter(.5f), 1.f / 30.f, 650.f);
            camera_look(&cam, jitter(.09f), jitter(.06f));
            cam.roll += jitter(.13f);
        }
        Camera view = cam;
        if (i % 32 == 12) view.z += 50000.f;
        const float bias = i % 64 < 32 ? 0.f : 1.45f;
        scene_lod_plan(f.lods, f.source, view, 960, aspect, bias,
                       &expected, &image.draws, &image.indices, &image.centers);
        stream.select(view, 960, aspect, bias);
        CHECK(std::equal(expected.begin(), expected.end(), stream.selection().begin(), stream.selection().end()));
    }
}

TEST(lod_stream_keeps_plane_contacts_and_rejects_points_one_ulp_outside) {
    Camera cam;
    cam.znear = 16.f;
    cam.zfar = 48.f; // Exact depth coefficients of -2 and -48.
    cam.fov_y = ue_rotator_to_radians(16384);
    float m[16];
    camera_view_projection(cam, 1.f, m);
    // At zero rotation X is depth. Use the actual projection scale so
    // the side-plane terms cancel exactly even across math libraries.
    const float edges[][3] = {
        {cam.znear, 0, 0}, {cam.zfar, 0, 0},
        {32 * m[4], -32, 0}, {32 * m[4], 32, 0},
        {32 * m[9], 0, -32}, {32 * m[9], 0, 32},
    };
    SceneLods lods;
    lods.groups = {0};
    lods.indices = {0, 1, 2};
    for (const auto& edge : edges) {
        const float out = edge[0] == cam.zfar ? 1.f : -1.f;
        for (float dx : {0.f, -out, out}) {
            const float x = std::nextafter(edge[0], edge[0] + dx);
            SceneLodCluster c;
            c.bounds = {{x, edge[1], edge[2]}, {x, edge[1], edge[2]}};
            for (auto& n : c.count) n = 3;
            lods.clusters.push_back(c);
        }
    }
    SceneLodStream stream;
    std::vector<uint32_t> gpu(3 * lods.clusters.size());
    CHECK(stream.reset(lods, {SceneDraw{}}, nullptr, {}, gpu.data(), gpu.size() * sizeof(gpu[0])));
    stream.select(cam, 960, 1.f, 0.f);
    for (size_t i = 0; i < lods.clusters.size(); ++i)
        CHECK_EQ(stream.selection()[i] >= 0, i % 3 != 2);
}

TEST(lod_stream_failed_reset_discards_state) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    const size_t bytes = gpu.size() * sizeof(gpu[0]);
    const auto empty = [&] {
        CHECK(stream.draws().empty());
        CHECK(stream.centers().empty());
        CHECK(stream.selection().empty());
        CHECK_EQ(stream.capacity_bytes(), 0u);
        CHECK_EQ(stream.max_group_bytes(), 0u);
        CHECK_EQ(stream.pending(), 0u);
        CHECK_EQ(stream.upload().groups, 0u);
    };
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes));
    CHECK(!stream.draws().empty());
    const auto seed = gpu;
    CHECK(!stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes - 1));
    empty();
    CHECK(!stream.reset(f.lods, f.source, &f.centers, opt, nullptr, bytes));
    empty();
    auto invalid = f.lods;
    invalid.indices[invalid.clusters.back().first[0]] = UINT32_MAX;
    CHECK(!stream.reset(invalid, f.source, &f.centers, opt, gpu.data(), bytes));
    empty();
    CHECK(gpu == seed);
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), bytes));
    CHECK(!stream.draws().empty());
}

TEST(lod_stream_dirty_single_group_and_reverted_requests) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size()*2));
    Camera cam;
    constexpr float aspect = 960.f/544.f;
    stream.select(cam, 960, aspect, 0);
    stream.upload(SIZE_MAX);
    // Find a small camera step changing exactly one slice. Another camera
    // change before upload must compare against the resident generation.
    std::vector<int8_t> before = stream.selection();
    Camera last = cam;
    bool found = false;
    for (int step = 1; step <= 100; ++step) {
        cam.yaw = step*.002f;
        stream.select(cam, 960, aspect, 0);
        if (stream.pending() == 1) {
            const auto untouched = gpu;
            const auto final_selection = stream.selection();
            unsigned g = 0;
            uint32_t n = 0;
            for (size_t i = 0; i < before.size(); ++i)
                if (before[i] != final_selection[i]) g = f.lods.clusters[i].group;
            for (size_t i = 0; i < before.size(); ++i)
                if (f.lods.clusters[i].group == g && final_selection[i] >= 0)
                    n += f.lods.clusters[i].count[final_selection[i]];
            stream.select(last, 960, aspect, 0);
            CHECK_EQ(stream.pending(), 0u);
            CHECK(gpu == untouched);
            stream.select(cam, 960, aspect, 0);
            const auto update = stream.upload();
            CHECK_EQ(update.groups, 1u);
            CHECK_EQ(update.bytes, n*2u);
            for (size_t j = 0; j < gpu.size(); ++j)
                if (j/45 != g) CHECK_EQ(gpu[j], untouched[j]);
            found = true;
            break;
        }
        stream.upload(SIZE_MAX);
        before = stream.selection();
        last = cam;
    }
    CHECK(found);
}

TEST(lod_stream_cull_pixels_protects_near_and_culls_micro_clusters) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    opt.cull_pixels = 80.f;
    opt.cull_min_distance = 50.f;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));

    Camera near_cam;
    near_cam.x = 0; near_cam.y = 0; near_cam.z = 0;
    stream.select(near_cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    const size_t near_draws = stream.draws().size();
    CHECK(near_draws > 0u);

    Camera far_cam;
    far_cam.x = -50000.f; far_cam.y = 0; far_cam.z = 0;
    stream.select(far_cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    CHECK(stream.draws().size() < near_draws);
}

TEST(lod_stream_roll_alone_invalidates_visibility) {
    Fixture f;
    f.lods.clusters.front().bounds = {{100, 79, -1}, {102, 81, 1}};
    for (float epsilon : {0.f, .01f}) {
        SceneLodOptions opt;
        opt.index16 = true;
        opt.camera_ang_epsilon = epsilon;
        std::vector<uint16_t> gpu(f.capacity);
        SceneLodStream stream;
        CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));
        Camera cam;
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK(stream.selection().front() >= 0);
        cam.roll = ue_rotator_to_radians(16384);
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK_EQ(stream.selection().front(), -1);
        cam.roll = 0.f;
        stream.select(cam, 960, 960.f / 544.f, 0);
        CHECK(stream.selection().front() >= 0);
    }
}

TEST(lod_stream_camera_epsilon_skips_micro_jitter_and_triggers_on_motion) {
    Fixture f;
    SceneLodOptions opt;
    opt.index16 = true;
    opt.camera_pos_epsilon = 12.f;
    opt.camera_ang_epsilon = 0.01f;
    std::vector<uint16_t> gpu(f.capacity);
    SceneLodStream stream;
    CHECK(stream.reset(f.lods, f.source, &f.centers, opt, gpu.data(), gpu.size() * 2));

    Camera cam;
    stream.select(cam, 960, 960.f / 544.f, 0);
    stream.upload(SIZE_MAX);
    const auto base_sel = stream.selection();

    // Micro jitter inside epsilon must not trigger a re-select or dirty any group.
    Camera jitter = cam;
    jitter.x += 2.f;
    jitter.z -= 1.f;
    jitter.yaw += 0.004f;
    jitter.pitch -= 0.003f;
    stream.select(jitter, 960, 960.f / 544.f, 0);
    CHECK_EQ(stream.pending(), 0u);
    CHECK(stream.selection() == base_sel);

    // Turning away past epsilon triggers a full re-select.
    Camera turned = cam;
    turned.yaw += 3.14159f;
    stream.select(turned, 960, 960.f / 544.f, 0);
    CHECK(stream.pending() > 0u);
    CHECK(stream.selection() != base_sel);
}
