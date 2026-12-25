// The second view of a frame (vita/second_view.h): its matrix, what a mirror shows, and its list of triangles.
#include "test.h"
#include "vita/scene_lod_stream.h"
#include "vita/second_view.h"

#include <algorithm>
#include <random>
#include <set>

using namespace amr::vita;
namespace {

struct Seen { double x, y, z, w; };
Seen through(const float m[16], const float p[3]) {
    double out[4];
    for (int c = 0; c < 4; ++c) out[c] = double(p[0])*m[c] + double(p[1])*m[4+c] + double(p[2])*m[8+c] + m[12+c];
    return {out[0]/out[3], out[1]/out[3], out[2]/out[3], out[3]};
}

// A mirror that looks along -x at x = 600, and a camera in front of it that is turned, tilted and rolled.
const Plane kMirror{{-1, 0, 0}, -600};
Camera eye() {
    Camera c;
    c.x = 40, c.y = -30, c.z = 80, c.yaw = .2f, c.pitch = -.1f, c.roll = .15f, c.zfar = 50000;
    return c;
}

// 20 x 20 boxes in a level of 40 source draws with one material each two draws; every box has three levels.
struct Town {
    SceneLods lods;
    std::vector<SceneDraw> source;
    std::vector<float> centers;
    size_t indices = 0;
    Town(bool wide = false) {
        std::mt19937 dice(7);
        const auto random = [&](float lo, float hi) { return std::uniform_real_distribution<float>(lo, hi)(dice); };
        for (unsigned d = 0; d < 40; ++d) {
            SceneDraw draw;
            draw.material_index = int(d/2);
            draw.first_vertex = d*(wide ? 40000 : 200);
            draw.vertex_count = wide ? 40000 : 200;
            source.push_back(draw);
            centers.insert(centers.end(), {float(d), 0, 0});
            if (!(d & 1)) lods.groups.push_back(d), lods.exact_groups.push_back(0);
        }
        for (unsigned i = 0; i < 400; ++i) {
            SceneLodCluster c;
            c.draw = i/10;
            c.group = c.draw/2;
            const float at[3] = {random(-3000, 3000), random(-3000, 3000), random(-300, 300)};
            for (int k = 0; k < 3; ++k) c.bounds.lo[k] = at[k]-random(5, 60), c.bounds.hi[k] = at[k]+random(5, 60);
            for (unsigned l = 0; l < 3; ++l) {
                c.first[l] = unsigned(lods.relative.size());
                c.count[l] = 900-300*l;
                c.error[l] = float(l)*random(.1f, 3);
                for (unsigned j = 0; j < c.count[l]; ++j)
                    lods.relative.push_back(uint16_t((i%10)*(wide ? 3000 : 18) + j%17));
            }
            indices += c.count[0];
            lods.clusters.push_back(c);
        }
    }
};

using Triangles = std::multiset<std::vector<unsigned>>;
Triangles triangles(const std::vector<SceneDraw>& draws, const uint16_t* indices) {
    Triangles all;
    for (const auto& d : draws) for (unsigned j = 0; j < d.index_count; j += 3)
        all.insert({unsigned(d.material_index), d.first_vertex + indices[d.first_index+j], d.first_vertex + indices[d.first_index+j+1],
                    d.first_vertex + indices[d.first_index+j+2]});
    return all;
}

}  // namespace

TEST(second_view_mirror_keeps_its_own_points_in_place) {
    const auto camera = eye();
    const float aspect = 960.f/544;
    float straight[16];
    camera_view_projection(camera, aspect, straight);
    const auto view = mirrored_view(camera, aspect, 272, kMirror);
    CHECK_NEAR(view.eye[0], 1160.f, 1e-3f);
    CHECK_NEAR(view.eye[1], -30.f, 1e-4f);
    CHECK_NEAR(view.eye[2], 80.f, 1e-4f);
    CHECK(view.turned);
    for (float y = -300; y <= 300; y += 50) for (float z = -200; z <= 300; z += 50) {
        const float p[3] = {600, y, z};
        const auto a = through(straight, p), b = through(view.matrix, p);
        CHECK(std::fabs(a.x-b.x) < 1e-4 && std::fabs(a.y-b.y) < 1e-4);
        CHECK(std::fabs(b.z+1) < 1e-3);  // the near side of the picture
    }
}

TEST(second_view_mirror_shows_the_turned_world) {
    const auto camera = eye();
    float straight[16];
    camera_view_projection(camera, 1.5f, straight);
    const auto view = mirrored_view(camera, 1.5f, 272, kMirror);
    std::mt19937 dice(3);
    std::uniform_real_distribution<float> far(-9000, 9000);
    double before = -1;
    int in = 0;
    for (int i = 0; i < 4000; ++i) {
        const float p[3] = {far(dice), far(dice), far(dice)}, image[3] = {1200-p[0], p[1], p[2]};
        const auto a = through(straight, image), b = through(view.matrix, p);
        CHECK(std::fabs(a.w-b.w) < .02);
        if (a.w < 16 || std::fabs(a.x) > 1 || std::fabs(a.y) > 1) continue;
        CHECK(std::fabs(a.x-b.x) < 2e-3 && std::fabs(a.y-b.y) < 2e-3);
        // Behind the mirror nothing is seen, and what is in front of it stays in the depth range.
        CHECK((p[0] < 600) == (b.z > -1));
        if (p[0] >= 600) continue;
        CHECK(b.z < 1.0001);
        ++in;
    }
    CHECK(in > 100);
    // Along one ray of the eye the depth grows.
    for (float t = 1.1f; t < 40; t *= 1.3f) {
        const float at[3] = {view.eye[0]-560*t, view.eye[1]-40*t, view.eye[2]-20*t};
        const auto b = through(view.matrix, at);
        CHECK(b.z > before);
        before = b.z;
    }
}

TEST(second_view_eye_behind_the_mirror_keeps_the_usual_depth) {
    auto camera = eye();
    camera.x = 640;
    float straight[16], same[16];
    camera_view_projection(camera, 1.5f, straight);
    std::copy_n(straight, 16, same);
    const float at[3] = {camera.x, camera.y, camera.z};
    const Plane ahead{{1, 0, 0}, 600};
    CHECK(!clip_at(same, at, ahead));
    CHECK(std::equal(straight, straight+16, same));
}

TEST(second_view_list_is_what_a_main_view_would_draw) {
    for (const bool wide : {false, true}) {
        Town town(wide);
        SceneLodOptions options;
        options.enabled = options.index16 = true;
        options.cull_pixels = 4;
        options.cull_min_distance = 500;
        std::vector<uint16_t> main(town.indices), before, own(town.indices);
        SceneLodStream stream;
        CHECK(stream.reset(town.lods, town.source, &town.centers, options, main.data(), main.size()*2));
        Camera first = eye();
        stream.select(first, 960, 1.5f, 0);
        while (stream.pending()) stream.upload();
        before = main;
        const auto chosen = stream.selection();
        size_t most = 0;
        for (int turn = 0; turn < 24; ++turn) {
            Camera camera = eye();
            camera.yaw = float(turn)*.27f;
            camera.x += float(turn)*30;
            const auto view = second_view(camera, 480, 320);
            SecondList list;
            list.begin(own.data(), own.size());
            stream.look(view, 0, list);
            CHECK(list.used == list.wanted);
            // A fresh stream has no history: its first choice is the one that a view without history makes.
            std::vector<uint16_t> other(town.indices);
            SceneLodStream alone;
            CHECK(alone.reset(town.lods, town.source, &town.centers, options, other.data(), other.size()*2));
            alone.select(camera, 480, 1.5f, 0);
            while (alone.pending()) alone.upload();
            const auto ours = triangles(list.draws, own.data());
            CHECK(ours == triangles(alone.draws(), other.data()));
            CHECK(list.centers.size() == list.draws.size()*3);
            most = std::max(most, ours.size());
        }
        CHECK(most > 5000);
        CHECK(before == main && chosen == stream.selection());
    }
}

TEST(second_view_list_leaves_out_what_is_far_or_has_no_room) {
    Town town;
    SceneLodOptions options;
    options.enabled = options.index16 = true;
    std::vector<uint16_t> main(town.indices), own(town.indices);
    SceneLodStream stream;
    CHECK(stream.reset(town.lods, town.source, &town.centers, options, main.data(), main.size()*2));
    auto view = second_view(eye(), 32, 32);
    SecondList all, near, small;
    all.begin(own.data(), own.size());
    stream.look(view, 0, all);
    view.reach = 1000;
    near.begin(own.data(), own.size());
    stream.look(view, 0, near);
    CHECK(near.used && near.used < all.used);
    small.begin(own.data(), 1500);
    stream.look(view, 0, small);
    CHECK(small.used <= 1500 && small.used && small.wanted == near.wanted);
}

TEST(second_view_pace) {
    SecondPace pace;
    pace.seconds = 1;
    pace.moved = 245;
    const float a[3] = {0, 0, 0}, b[3] = {200, 0, 0}, c[3] = {200, 200, 0};
    CHECK(pace.due(5, a));
    pace.done(5, a);
    CHECK(!pace.due(5.5, c));
    CHECK(!pace.due(6.5, b));
    CHECK(pace.due(6.5, c));
}
